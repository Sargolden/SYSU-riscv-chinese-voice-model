# 系统架构

## 概述

目标：在 MilkV Jupiter M1 (Spacemit X60, 8核@1.6GHz, 16GB RAM, BianbuOS 2.0) 上部署中文语音助手。

流水线：`Silero VAD 触发 → 录音 → 离线 ASR → LLM → 流式 TTS → 播放 (AEC 打断) → 循环`

## 技术选型

| 模块 | 技术栈 | 配置 | 说明 |
|------|--------|------|------|
| 音频采集 | miniaudio + ALSA | 16kHz 单声道 f32, 环形缓冲 65536 帧 | x86: `default` 设备; RISC-V: 板子 CARD 名 |
| 音频播放 | miniaudio + ALSA | 8kHz 双声道, `--play-rate` 可配 | **采样率链路已上板实测验证无误**（详见下文"采样率说明"） |
| VAD | Silero VAD (sherpa-onnx) | silero_vad.onnx, threshold=0.5, 16kHz | 神经网络 VAD, 自动语音段分割, 预滚缓冲防吞字 |
| AEC | SpeexDSP (MDF) | 16kHz/30ms 帧, tail=128ms | 回声消除, 以 TTS 输出为远端参考, 消除麦克风中的扬声器回声 |
| ASR | sherpa-onnx SenseVoice int8 | 229MB, zh+itn | 离线批式, RTF 0.3-0.5 (RISC-V) |
| LLM | llama.cpp | Qwen3.5-0.8B-Q4_0 | KV 滑动窗口 + think 屏蔽, 1-1.4 tok/s (RISC-V) |
| TTS | sherpa-onnx icefall VITS | zh-aishell3 | 句式流水线并行合成 |
| 加速 | GGML_RVV + SpacemiT IME1 + SpacemiT ORT | RISC-V 专属 | 向量扩展 + 硬件矩阵单元 |

## 状态机

```
IDLE → RECORDING → GENERATING → PLAYBACK ──→ IDLE
  ↑       ↑                        │    │
  │       │                 打断触发┘    │
  └───────┴────────────────────────────┘
```

- **IDLE**: 录音设备持续运行, Silero VAD 检测语音段; 语音段就绪后直接转 ASR, 进入 GENERATING
- **RECORDING**: 仅手动模式使用, 空格按住录音/松开结束
- **GENERATING**: LLM 流式生成 + TTS 流水线并行合成; 初始化 AEC + FarEndRef, 为打断做准备
- **PLAYBACK**: 全双工 AEC+VAD 打断循环: 采集麦克风 → AEC 消回音 → SileroVAD 检测打断 → 6 帧确认后触发打断, 停止 TTS/播放, 返回 IDLE

## 构建系统

CMake 交叉编译, 双架构自适应:

- **x86**: AVX2/SSE4.2/FMA 加速
- **RISC-V**: GGML_RVV + SpacemiT IME1 + SpacemiT ORT

工具链: `/opt/spacemit/bin/riscv64-unknown-linux-gnu-*`, march: `rv64gcv_zvfh`

### RISC-V 加速选项

```
GGML_RVV=ON
GGML_RV_ZFH=ON
GGML_RV_ZICBOP=ON
GGML_RV_ZIHINTPAUSE=ON
GGML_CPU_RISCV64_SPACEMIT=ON
ggml-cpu: -march=rv64gc_zfh_v_zvfh_zicbop_zihintpause_xsmtvdotii
SHERPA_ONNX_ENABLE_SPACEMIT=ON
```

## 性能指标

| 环节 | x86 | RISC-V (预估) |
|------|-----|---------------|
| LLM 0.8B Q4_0 | ~8.5 tok/s | 1.0-1.4 tok/s |
| ASR SenseVoice | RTF 0.019 | RTF 0.3-0.5 |
| TTS 20字句子 | ~200ms | 1-2s |

## 运行模式

- **VAD 模式** (默认): 自动语音触发 + AEC 打断
- **MANUAL 模式**: 按住空格录音

```bash
./build/voice_bot --vad                    # VAD 模式
./build/voice_bot --manual                 # 手动模式
./build/voice_bot --test-llm "你好"        # LLM 自测
./build/voice_bot --test-asr audio.wav     # ASR 自测
```

## 模块详解

### VAD (`include/SileroVAD.hpp`, `src/SileroVAD.cpp`)

Silero VAD (sherpa-onnx) 封装, 唯一的语音活动检测引擎:

- **语音检测**: `acceptWaveform()` 持续喂 16kHz float32 音频, `isDetected()` 实时反馈, 语音段就绪后 `front()` 获取
- **预滚缓冲**: IDLE 期间维护最近 1s 音频, 语音段就绪后追加 0.5s 先导音频到段前, 防止吞字
- **打断复用**: 同一实例在 IDLE 做语音检测, PLAYBACK 前 `reset()` 切为打断检测
- 参数: `threshold=0.5`, `min_silence=0.3s`, `min_speech=0.1s`

### AEC 打断 (`include/AecProcessor.hpp`, `src/AecProcessor.cpp`, `include/FarEndRefBuffer.hpp`, `src/FarEndRefBuffer.cpp`)

全双工回声消除打断机制:

```
TTS 合成输出 (44.1kHz) ──→ FarEndRefBuffer (resample to 16kHz) ──┐
                                                                   ├──→ SpeexDSP AEC (MDF) ──→ SileroVAD → isDetected?
麦克风输入 (16kHz)     ───────────────────────────────────────────┘
```

- **FarEndRefBuffer**: 线程安全环形缓冲, 接收 TTS 输出的 44.1kHz 音频, 线性插值重采样到 16kHz
- **AecProcessor**: SpeexDSP MDF 封装, 30ms 帧 (480 样本), 128ms echo tail, float32↔int16 自动转换
- **打断决策**: 连续 6 帧 (≈180ms) 检测到语音即触发打断, 停止 TTS/播放, 返回 IDLE
- 单 `SileroVAD` 实例复用: IDLE 主检测 + PLAYBACK 打断检测, PLAYBACK 前 `reset()`

### ASR (`include/ASR.hpp`, `src/ASR.cpp`)

- **OfflineASR**: SenseVoice int8 离线批式, 带逆文本正则化 (ITN)
- **StreamingASR**: zipformer2 流式识别 (已废弃但代码保留)
- **ASRContext**: whisper.cpp 备用

### LLM (`include/LLM.hpp`, `src/LLM.cpp`)

llama.cpp 封装:
- System Prompt 钉在 KV 头部, 滑动窗口只裁剪对话
- logit bias 屏蔽 `<think>` 标签, 强制非思考模式
- abort 回调支持中途打断
- decode 失败自动重建 context (混合架构模型兼容)

### TTS (`include/TTS.hpp`, `src/TTS.cpp`)

生产者-消费者流水线:
```
LLM 回调 → [句子队列(max=8)] → TTS 线程 → audio_dev.queueAudio() → 播放
                                         → far_end_ref.push()        → AEC 参考
```
- LLM 按标点分句推入队列
- TTS 工作线程合成后双路分发: 播放环形缓冲 + AEC 远端参考缓冲
- 降低首句响应延迟

### 音频设备 (`include/AudioDevice_v2.1.hpp`, `src/AudioDevice_v2.1.cpp`)

miniaudio 封装:
- 环形缓冲区 (65536 帧 ≈ 4s)
- 非阻塞键盘输入 (termios)
- 跨架构设备名适配

### 采样率说明（已确认无误，勿再当作 bug 排查）

> **播放采样率 8kHz 是上板实测后的优化取值，不是 bug。**
> TTS 输出 → 播放 → AEC 远端参考（重采样到 16kHz）的整条采样率链路
> 均已在板上验证工作正常，音质与 AEC 打断时间轴均无问题。
> `src/TTS.cpp` 头部注释中的 44.1kHz 是 aishell3 模型的原始输出规格记录，
> 与实际播放配置不冲突。后续改动播放链路时保持
> `--play-rate` / TTS 模型输出 / FarEndRefBuffer 目标率三者一致即可。

## 资源监测 (性能数据采集)

> 目标: 采集板上 CPU/内存/频率/温度/线程级利用率, 判断是否还有优化空间。
> 组件: `scripts/monitor_res.sh` (板上采集) + `scripts/analyze_res.py` (开发机分析)。
> 部署位置: `/root/voice_bot/scripts/`, 输出目录: `/root/voice_bot/logs/`。

### 线程命名 (归因前提)

二进制已内置线程名 (`pthread_setname_np`), 采集时可按名归因:

| 线程名 | 职责 |
|--------|------|
| `voice_bot` | 主循环 (状态机 / VAD 检测 / AEC 处理) |
| `llm_worker` | LLM 推理 (GENERATING 阶段) |
| `tts_worker` | TTS 合成流水线 |
| `ma_capture` / `ma_play` | miniaudio 录音/播放设备线程 |

注意: 主线程保持 `voice_bot` 不改名 (改主线程名会破坏 `pgrep`/`killall`)。

### 采集 (板上)

```bash
cd /root/voice_bot

# 方式 1: 挂接已运行的 voice_bot (默认自动找 voice_bot 进程)
./scripts/monitor_res.sh -i 1 -o logs            # Ctrl+C 结束

# 方式 2: 自启动被监测进程 (后台启动需提供 stdin, 否则音频回调路径异常)
./scripts/monitor_res.sh -c "./voice_bot" -i 1 -o logs

# 方式 3: 注入 EP profile (同时导出 SPACEMIT_EP_DEBUG_PROFILE=monitor 的子图耗时 json)
./scripts/monitor_res.sh -c "./voice_bot" -e -i 1 -o logs

# 完整参数
#   -p PID   挂接进程 | -c "cmd" 自启动 | -i 秒 间隔(默认1) | -d 秒 时长(默认无限)
#   -o 目录  输出(默认 /root/voice_bot/logs) | -e 注入 EP profile | -h 帮助
```

后台手动启动 voice_bot 的正确姿势 (stdin 不能关闭):

```bash
mkfifo /tmp/vbin && (setsid sh -c 'while true; do sleep 60; done > /tmp/vbin' &)
(setsid sh -c './voice_bot < /tmp/vbin >logs/run.log 2>&1' &)
./scripts/monitor_res.sh -i 1 -o logs            # Ctrl+C 结束采集
```

### 输出与拉回

CSV: `logs/res_YYYYmmdd_HHMMSS.csv`, 每行一个采样点:
`ts, load1, mem_used/avail_kb, rss_kb, proc_cpu_pct, core0-7_pct, freq0-7_khz, temp_max_mC, threads`

`threads` 列为 `TID:线程名:CPU%;...`, 可直接定位抢核线程。

```bash
# 开发机: 拉回并分析
scp root@<板子IP>:/root/voice_bot/logs/res_*.csv .
python3 scripts/analyze_res.py res_*.csv [--top 10] [--threshold 80]
```

### 分析报告要点

- 每核 CPU avg/max/超 80% 时间占比 → 判断是否核打满
- 每核频率 min/max/降频(<90%峰值)占比 → 判断是否散热/功耗墙降频
- 线程 CPU Top-N (按线程名聚合) → 判断 llm_worker / tts_worker 抢核
- 饱和窗口 (≥6 核超阈值) → 提示是否值得做线程亲和 (P1)
- 结论区自动给出方向提示 (亲和 / 温度 / 串行 latency → 投机解码)

建议在完整语音对话期间采集, 重点关注 GENERATING 阶段的 llm_worker 与 tts_worker 并发行为。

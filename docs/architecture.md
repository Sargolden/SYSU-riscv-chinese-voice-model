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
| LLM | llama.cpp | Qwen3-1.7B-Q4_0 (8/30 A/B 定型，质量优先) | KV 滑动窗口 + 模板级非思考预填, 应用级 decode ~3.9 tok/s (RISC-V) |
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
- **RISC-V**: 通过 `BOARD` 变量选择板级配置, 不再把 "RISC-V" 等同于 "SpacemiT"

工具链: 由 `boards/<BOARD>.cmake` 指定, 默认 `spacemit_x60` 保持旧流程兼容。

### 板级配置 (Board Profile)

为支持多种 RISC-V 芯片/板卡, 工程引入 `boards/` 目录:

```
boards/
├── spacemit_x60.cmake      # SpacemiT X60: RVV + Zfh + IME + ORT
├── spacemit_x60.ini        # X60 运行时默认配置
├── generic_riscv.cmake     # 通用 rv64gc: 无 RVV, 无 SpacemiT 加速
├── generic_riscv.ini       # 通用 RISC-V 运行时默认配置
├── generic_rvv_riscv.cmake # 带 RVV 1.0 + Zfh 的通用 RISC-V
└── generic_rvv_riscv.ini   # 对应运行时默认配置
```

- `.cmake` 文件负责：工具链路径、`-march`/`-mabi`、各硬件加速开关。
- `.ini` 文件负责：ALSA 设备名、provider 选择、线程亲和等运行时默认值。

构建时通过 `BOARD` 变量选择板卡:

```bash
# SpacemiT X60 (默认, 兼容旧流程)
./scripts/build_riscv.sh
# 或显式指定
BOARD=spacemit_x60 ./scripts/build_riscv.sh

# 通用 RISC-V (无 RVV / 无 SpacemiT 加速)
BOARD=generic_riscv ./scripts/build_riscv.sh

# 带 RVV 1.0 的通用 RISC-V
BOARD=generic_rvv_riscv ./scripts/build_riscv.sh
```

运行时把对应模板复制为 `config/default.ini`:

```bash
# X60
cp boards/spacemit_x60.ini config/default.ini

# 通用 RISC-V
cp boards/generic_riscv.ini config/default.ini
```

### RISC-V 加速选项 (以 X60 为例)

在 `boards/spacemit_x60.cmake` 中开启:

```
BOARD_ENABLE_RVV=ON
BOARD_ENABLE_RV_ZFH=ON
BOARD_ENABLE_RV_ZICBOP=ON
BOARD_ENABLE_RV_ZIHINTPAUSE=ON
BOARD_ENABLE_SPACEMIT_IME=ON
BOARD_ENABLE_SPACEMIT_ORT=ON
BOARD_GGML_CPU_EXTRA_MARCH="_xsmtvdotii"
```

`CMakeLists.txt` 读取这些变量并映射到 llama.cpp / whisper.cpp / sherpa-onnx 的对应选项, 不会对所有 RISC-V 目标一刀切。

## 性能指标

| 环节 | x86 | RISC-V (实测) |
|------|-----|---------------|
| LLM Qwen3-1.7B Q4_0 | — | decode ~3.9 tok/s, prefill 2.9s/90 tok |
| 首响延迟 (说完→首字出声) | — | ~6s (2026-08-30 实测达标) |
| ASR SenseVoice | RTF 0.019 | RTF 0.25 |
| TTS 20字句子 | ~200ms | 1-2s |

## 运行模式

- **VAD 模式** (默认): 自动语音触发 + AEC 打断
- **MANUAL 模式**: 按住空格录音

```bash
./build/voice_bot --vad                    # VAD 模式
./build/voice_bot --manual                 # 手动模式
```

> 注：`--test-llm` / `--test-asr` / `--test-tts` 自测模式已于 2026-09-12
> 精简化中移除（原代码备份在 `backup_debug_version/`），详见 changelog 同日条目。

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

## 移植到新 RISC-V 板卡

新增板卡只需新增一对 `boards/<BOARD>.cmake` + `boards/<BOARD>.ini`, 无需修改 `CMakeLists.txt` 或 C++ 源码。

### 1. 确认芯片能力

| 项目 | 需要确认 | 影响 |
|---|---|---|
| 基础 ISA | rv64gc / rv64imafdc 等 | `BOARD_MARCH` |
| RVV 版本 | 无 / RVV 0.7.1 / RVV 1.0 | `BOARD_ENABLE_RVV` |
| Zfh | 有 / 无 | `BOARD_ENABLE_RV_ZFH` |
| 专有加速 | SpacemiT IME / Sophgo TPU / 其他 NPU | 后端抽象 |
| 工具链 | 厂商提供或通用 riscv64-unknown-linux-gnu | `TOOLCHAIN_ROOT` |

### 2. 新建 board profile (最小示例)

`boards/my_board.cmake`:

```cmake
set(BOARD_NAME "my_board" CACHE STRING "" FORCE)
set(BOARD_DISPLAY_NAME "My RISC-V Board" CACHE STRING "" FORCE)

if(NOT DEFINED TOOLCHAIN_ROOT)
    set(TOOLCHAIN_ROOT "/opt/riscv" CACHE PATH "RISC-V 工具链根目录")
endif()
set(BOARD_MARCH "rv64gc" CACHE STRING "" FORCE)
set(BOARD_MABI "lp64d" CACHE STRING "" FORCE)

set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR riscv64)
set(CMAKE_C_COMPILER "${TOOLCHAIN_ROOT}/bin/riscv64-unknown-linux-gnu-gcc" CACHE FILEPATH "" FORCE)
set(CMAKE_CXX_COMPILER "${TOOLCHAIN_ROOT}/bin/riscv64-unknown-linux-gnu-g++" CACHE FILEPATH "" FORCE)
set(CMAKE_SYSROOT "${TOOLCHAIN_ROOT}/sysroot" CACHE PATH "" FORCE)

set(CMAKE_C_FLAGS_INIT   "-march=${BOARD_MARCH} -mabi=${BOARD_MABI}" CACHE STRING "" FORCE)
set(CMAKE_CXX_FLAGS_INIT "-march=${BOARD_MARCH} -mabi=${BOARD_MABI}" CACHE STRING "" FORCE)

set(BOARD_ENABLE_SPACEMIT_IME OFF CACHE BOOL "" FORCE)
set(BOARD_ENABLE_SPACEMIT_ORT OFF CACHE BOOL "" FORCE)
set(BOARD_ENABLE_RVV OFF CACHE BOOL "" FORCE)
set(BOARD_ENABLE_RV_ZFH OFF CACHE BOOL "" FORCE)
set(BOARD_GGML_CPU_EXTRA_MARCH "" CACHE STRING "" FORCE)
```

`boards/my_board.ini`:

```ini
[audio]
play_rate = 8000
capture_device = default
playback_device = default

[asr]
threads = 2
provider = cpu

[vad]
provider = cpu

[tts]
threads = 2
provider = cpu
affinity =

[llm]
threads = 4
n_threads_batch = 4
n_predict = 200
affinity =
```

### 3. 构建并验证

```bash
BOARD=my_board ./scripts/build_riscv.sh build_my_board
cp boards/my_board.ini config/default.ini
./build_my_board/voice_bot --vad    # 端到端语音交互验证
```

> 注：原先用于移植验证的 `--test-llm` / `--test-asr` / `--test-tts` 自测模式
> 已于 2026-09-12 精简化中移除，见 changelog 同日条目。

### 4. 移植检查清单

- [ ] 工具链路径与 sysroot 正确
- [ ] `-march`/`-mabi` 与芯片匹配 (可先保守用 `rv64gc`)
- [ ] 所有 provider 先设为 `cpu`, 跑通后再尝试硬件加速
- [ ] ALSA 设备名正确 (`arecord -L` / `aplay -L`)
- [ ] 线程数/亲和性符合板卡核心数
- [ ] 端到端 VAD 模式语音交互验证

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

## 对比实验采集 (模型/加速 A/B)

> 目标: 批量对比不同模型 / provider(硬件加速) / 线程配置下的指标
> (首 token 延迟、tok/s、RTF、CPU 占用、RSS、温度), 自动产出聚合 CSV。
> 组件: `scripts/run_experiments.sh` + 矩阵文件 `scripts/experiment_matrix.example.tsv`。
> 原理: 复用 voice_bot 的 `--test-llm/--test-asr/--test-tts` 自测模式,
> 解析 stdout 计时行 + /proc 采样资源占用; 纯 bash 零依赖, 板上/开发机通用。
>
> ⚠️ 注: 上述自测模式已于 2026-09-12 精简化中移除，本套实验脚本对当前二进制
> 已失效（保留仅供参考），见 changelog 同日条目。

```bash
# 按矩阵批量跑（每组重复 3 次取均值更稳）
bash scripts/run_experiments.sh -m scripts/experiment_matrix.example.tsv -r 3

# 快速单测（无矩阵时跑内置默认 LLM/TTS/ASR 各一组）
bash scripts/run_experiments.sh -p "介绍一下中山大学" -t 300
```

矩阵每行: `标签 | 模式(llm|asr|tts) | 附加 voice_bot 参数`, 例:

```
llm-qwen3.5-0.8b-t4 | llm | --llm-model ../models/Qwen3.5-0.8B-Q4_0.gguf --threads 4
asr-spacemit        | asr | --asr-provider spacemit
tts-cpu-t2          | tts | --tts-provider cpu --tts-threads 2
```

输出 `experiment_logs/exp_<时间戳>.csv` (25 列, 一行 = 一轮 LLM/一句 TTS/一次 ASR;
顶部 # 行为环境元信息), 结束打印按标签聚合的汇总表。关键列:

- `ttft_ms_est` — 首 token 延迟估算 ≈ prefill + 1×decode + 1×sample (即"首字回答时间";
  完整链路的"话音落→出声"延迟需麦克风回路, 不在自测模式覆盖范围)
- `tok_per_s` / `prefill_ms` / `decode_ms_per_tok` / `sample_ms_per_tok` — LLM 分项
- `rtf` — ASR/TTS 实时率 (<1 即快于实时)
- `proc_cpu_avg/max_pct` (进程), `sys_cpu_avg/max_pct` (整机), `rss_peak_mb`, `temp_max_c`

与 `monitor_res.sh` 的分工: run_experiments.sh 出**每次实验一行**的对比指标;
monitor_res.sh 出**每秒一个采样点**的细粒度时序, 用于对单次运行做深入归因。

建议在完整语音对话期间采集, 重点关注 GENERATING 阶段的 llm_worker 与 tts_worker 并发行为。

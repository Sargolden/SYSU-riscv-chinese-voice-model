# VisionFive2 上 VAD 不触发问题排查记录

> 状态：**未定位根因，排查暂停**。本文档完整记录现象、排查过程与剩余嫌疑，
> 供后续继续分析。所有数据均为板上/本地实测。

## 1. 环境

| 项 | 值 |
|---|---|
| 板卡 | StarFive VisionFive2，JH7110（4× SiFive U74，rv64gc，**无 RVV**） |
| 音频设备 | Jieli Technology UACDemoV1.0 USB 声卡，**仅支持 48000 Hz**（录音单声道 / 播放双声道） |
| 部署路径 | 板上 `/root/deploy_vf2/`（二进制 + 自带 glibc 运行库 `run.sh` 启动） |
| 配置 | `hw:CARD=UACDemoV10,DEV=0`（miniaudio 内部 48k→16k 重采样）、Mic 增益 25%、AGC 已关 |
| VAD | sherpa-onnx Silero VAD，`silero_vad.onnx`（629 KB），threshold 由 ini 可调 |

## 2. 现象清单（按时间顺序）

1. **初始症状**：threshold=0.35 时，程序初始化完成后**安静状态下常亮 `[Listening]`**；
   threshold≥0.5 时**对着麦说话也永不触发**。
2. 系统层验证：`arecord` / `aplay` 直接录放均正常（48k 原生，走 `plughw`）。
3. 程序内电平实测（`[DBG] capture RMS`，即**送入 VAD 的前端数据**）：
   - 安静时：-50 ~ -92 dBFS
   - 正常说话时：-14 ~ -24 dBFS（理想区间）
4. 60 秒录制分析（与程序同链路的 miniaudio 探针）：环境底噪中位数 **-74.7 dBFS**，
   爆音（>-16dBFS 峰值帧）仅 2 簇，非持续性干扰。
5. 增益排查：Mic 100% 时说话 RMS **-6.5 dBFS（已削波）**；降至 25%（-21.5dB）后
   电平完美（见第 3 条），**仍然不触发**。
6. **关键反证**：同一个 `silero_vad.onnx` 在 MilkV Jupiter 上可用——
   **但** Jupiter 走 `boards/spacemit_x60.ini`，`[vad] provider = spacemit`
   （SpacemiT 定制 ORT），与 VF2 的 `provider = cpu`（通用静态 onnxruntime 1.18 rv64gc）
   是两条完全不同的推理路径；且 Jupiter 的 USB 声卡可能原生支持 16k，无重采样。

## 3. 已排除的方向（附证据）

| 方向 | 结论 | 关键证据 |
|---|---|---|
| 编译/工具链 | 已排除（且已修复） | ggml RVV 宏缺失（上游 bug，已打补丁）；预编译共享版 onnxruntime 为 T-Head 架构（RVV0.7+xtheadc）在 U74 上必炸（已改静态 rv64gc 版）；板端 glibc 过旧（已用自带运行库隔离） |
| 设备驱动/ALSA | 已排除 | arecord/aplay 正常；`plughw:`/`hw:` 均可打开；卡名匹配不受卡号变化影响 |
| 采样率协商 | 已排除（机制层面） | miniaudio 文档明确：`ma_device_config.sampleRate` 与设备原生速率不同时由 miniaudio 自动重采样（ma_data_converter）；板上实测 16k 实时流速正确 |
| 电平/增益/削波 | 已排除 | 第 2 条第 3、5 点：安静与说话的电平均在理想区间 |
| 环境噪声/爆音 | 已排除（作为主因） | 底噪 -74.7 dBFS；爆音 60s 仅 2 簇 |
| 音频管线取数 | 已排除（代码审查） | `AudioDevice::fetchRecordedData` → `acceptWaveform` 链路正确；RMS 在送入 VAD 的 chunk 上计算，证明数据到达 |
| 模型文件损坏 | 嫌疑大减但**未完全排除** | Jupiter 可用是反证；但该反证不覆盖 VF2 的 ORT 路径与重采样路径（见 §4-a/b） |

## 4. 剩余嫌疑（未定论，按可能性排序）

### a. 通用静态 onnxruntime 1.18 (rv64gc) 在 cpu provider 下输出异常（头号嫌疑）

症状"推理概率与输入内容无关地恒定在 ~0.4"（安静时 >0.35 常亮、任何情况 <0.5 不触发、
削波语音和干净语音一视同仁）最符合**推理结果本身是垃圾**的特征。
Jupiter 的 VAD 跑在 SpacemiT EP 上，**从未验证过通用静态 ORT 的 cpu 路径**；
该预编译包（csukuangfj/onnxruntime-libs，纯 rv64gc）也未在 VF2 这类 SiFive 核上
被广泛用于 Silero VAD 的先例可循。

### b. 实时音频流频谱内容被重采样破坏（次级嫌疑）

RMS 只反映能量，不反映频谱质量。miniaudio 默认**线性重采样**，48k→16k 三倍抽取
若滤波不足会产生混叠，神经网络对频谱畸变远比能量敏感。
注：此假设难以解释"安静时常亮 Listening"，需与 a 并存或另找机制。

### c. Silero VAD 与当前 sherpa-onnx 版本的兼容性细节

sherpa-onnx v1.12.23 的 Silero 实现要求 v4/v5 模型。本地模型仅 629 KB
（官方 v4≈1.7MiB、v5/sherpa 版≈1.8~1.9MB）。Jupiter 能用在一定程度上说明
该文件可用，但不能排除"文件可加载、输出在特定 ORT 上退化"。

## 5. 尚未执行的判别实验（后续继续时按此顺序做）

| # | 实验 | 判别逻辑 | 是否需改码 |
|---|---|---|---|
| 1 | x86 构建跑 VAD 探针（文件输入，同模型同 wrapper） | 检出 → 模型+wrapper 在标准 ORT 下正确 | 需先修完探针（2 个 API 名） |
| 2 | VF2 上跑同一探针（纯文件输入，**绕过音频设备**） | x86 检出而 VF2 不检出 → 锁定 §4-a | 否（用实验 1 的产物） |
| 3 | `./run.sh --manual` 按住空格说话 | ASR 出字 → 音频流内容完好，锁定 VAD 链；不出字 → 音频内容真坏了（§4-b） | **否，零改码强判别器** |
| 4 | 板上录音拉回本地做 FFT 频谱分析 | 看 4kHz 以上混叠、谐波结构 | 否（ma_rec60 已在板上） |

## 6. 当前工作区改动状态备注（与根因无关，待根因确认后决定去留）

均为排查辅助改动，**未提交**：

- `src/main.cpp`、`include/IniParser.hpp`：VAD 五参数（threshold/min_silence/
  min_speech/max_speech/window_size）可由 ini `[vad]` 段配置；新增
  `[debug] capture_rms = 1` 每秒打印送入 VAD 的电平。板上已部署，对后续调参有价值。
- `CMakeLists.txt` + `tools/vad_probe.cpp`：未完成的 VAD 文件回放探针
  （2 个 sherpa API 函数名错误待修：`IsEmpty`→`Empty`、`FreeSpeechSegment`→`DestroySpeechSegment`），
  EXCLUDE_FROM_ALL 不影响默认构建。
- 板上（非仓库）：`/root/models` 软链、`/root/deploy_vf2/` 运行包、
  ALSA 设置（Mic 25%、AGC off，已 `alsactl store`）。

## 7. 排查过程时间线（摘要）

1. 环境检查 → 2. 修复 ggml RVV 编译错 → 3. 修复 onnxruntime 架构错配（静态 rv64gc）
→ 4. 部署 + 修复板端 glibc（自带运行库）→ 5. 修复模型相对路径（`/root/models` 软链）
→ 6. USB 声卡识别与 ini 设备指向 → 7. 发现仅 48k 支持 → 8. 增益 100% 削波 → 降增益
→ 9. 电平确认正常但仍不触发 → 10. 怀疑模型文件（被 Jupiter 反证）→
11. 怀疑 ORT/重采样路径 → **暂停，本文档归档**。

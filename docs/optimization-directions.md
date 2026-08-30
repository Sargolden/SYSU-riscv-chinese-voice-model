# 优化方向分析（代码 / 模型 / 硬件加速）

> 基于 2026-08-14 代码快照（commit `2f04c27`）的全量走读。
> 与 `docs/changelog.md` 顶部"硬件优化路线图"互补：该文档跟踪**硬件/推理后端**的执行状态，
> 本文补充**应用代码、模型选型、系统链路**三个维度的剩余优化空间，并给出统一优先级矩阵。
>
> **2026-08-30 更新**：A1（TTS 调试 WAV）、B1 输出长度治理、prompt 冗余清理、
> P1-a 线程亲和、模型 A/B 定型（Qwen3-1.7B）、首响压缩已全部完成（详见 changelog
> 08-24/08-25/08-30 条目）。基线表已同步，其余章节中已完成项在优先级矩阵标注。

## 现状基线

| 环节 | 方案 | 实测（RISC-V） |
|------|------|----------------|
| VAD | Silero (spacemit EP) | 正常 |
| ASR | SenseVoice int8 (cpu, EP 因 u8 权重回退) | RTF 0.25 |
| LLM | **Qwen3-1.7B-Q4_0** (8/30 A/B 定型), KV Q8_0 + FlashAttn | decode ~3.9 t/s, prefill 2.9s/90 tok |
| TTS | vits-icefall-zh-aishell3 (cpu, EP 定性不兼容) | RTF 0.35-0.42 |
| 打断 | SpeexDSP AEC + Silero | 6 帧（≈180ms）确认 |
| 首响 | 分句压缩 + prompt 精简后 | **~6s（8/30 实测达标）** |

---

## 一、代码层优化

### A1. TTS 每句写调试 WAV（明确的性能损耗，建议立即处理）

`src/TTS.cpp:90-131`：`TTSContext::synthesize` 每合成一句都把整段音频逐样本
`fwrite` 到 `/tmp/tts_debug_stereo.wav`（每样本 2 次小 IO）。板上 eMMC/SD 写入慢，
直接拖慢 `tts_worker` 吞吐，且文件被每句反复覆盖毫无调试价值。

**改法**：删除，或用编译期宏 / ini 开关（`[tts] debug_wav = 0`）包住。零风险纯收益。

### A2. 音频热路径的堆分配与 O(n) 搬移

主循环 10ms 轮询一圈，以下每圈都在做不必要的内存操作：

| 位置 | 问题 | 改法 |
|------|------|------|
| `AudioDevice::fetchRecordedData` (`AudioDevice_v2.1.cpp:312`) | 每次返回新堆分配 vector，逐 256 帧insert | 传入复用的 buffer + span 式接口 |
| `main.cpp:480-484` pre_roll | `erase(begin, end-N)` 每次整体前移 | 环形缓冲或 deque |
| `FarEndRefBuffer::fetchFrames` (`FarEndRefBuffer.cpp:34`) | 每帧 `erase` 前移，锁内拷贝 | 环形缓冲（无锁或细粒度锁） |
| `AudioDevice::queueAudio` | 每次堆分配 stereo_data | 预分配，或播硬件单声道/在 ring buffer 层复制 |

x86 上无感，X60 上这些是 L2/L3 cache 污染源，与 LLM 推理抢内存带宽。

### A3. 状态机与 main.cpp 结构

- `src/main.cpp` 810 行：CLI 解析、INI、WAV 读取、状态机、分句逻辑全在一个函数。
  拆出 `Config` / `StateMachine` / `SentenceSplitter` 后才谈得上单测（README 写了
  `tests/` 目录，实际不存在）。
- PLAYBACK 用 5 个 `static` 局部变量 + `pb_first` 手工重置（`main.cpp:689-703`），
  RECORDING 的 `audio_buffer` 也是 static（`main.cpp:537`）。漏一次重置就是状态残留
  bug（changelog 里"PLAYBACK 永不退出 (static 变量 bug)"已发生过一次）。
  改为状态上下文结构体，进出状态时构造/析构。
- RECORDING 中 manual/VAD 两分支代码完全相同（`main.cpp:541-545`），可直接删并。

### A4. 音频健壮性

- `AudioDevice_v2.1.cpp:22/61`：`strcpy` 设备名到固定大小 `ma_device_id.alsa`，无长度
  检查，配置超长即溢出。
- `captureCallback` 中 ring buffer 写不下时静默丢帧（无计数、无告警）。溢出即吞字，
  至少累计计数并在日志周期性输出。

### A5. 轮询 → 事件驱动（长尾）

主循环、GENERATING 等待、`queueAudio` 满缓冲等待均为 10ms sleep 轮询。改条件变量
/ 写事件可降空闲 CPU 与唤醒延迟，但当前不是瓶颈，列为长尾。

### A6. 工程与构建

- `whisper.cpp` 整个子模块参与编译链接，但仅作"备用 ASRContext"（`include/ASR.hpp`），
  从未在主流程使用——裁剪可省一块交叉编译时间与二进制体积。
- `StreamingASR`（`src/ASR.cpp:1-234`）已废弃仍编译；`third_party/piper1-gpl` 子模块
  存在但构建未用。
- `CMAKE_BUILD_TYPE` 无默认值，裸 `cmake -B build` 会得到无优化构建，建议在
  CMakeLists 里默认 Release。
- debug 定义（`USE_SILERO_VAD` 已成唯一 VAD，宏可删）。

---

## 二、模型层优化

### B1. LLM

| 方向 | 说明 | 备注 |
|------|------|------|
| 投机解码 | 0.6B-Q8 drafter + 1.7B-Q4 verify（8/30 定型后的新组合），预期 3.9 → 5-6+ t/s | roadmap P2-a 已有 250 行细化方案，**剩余最高杠杆** |
| 量化格式约束 | IME1 仅加速 Q4_0/Q4_1 的 i8i4 GEMM；换 Q4_K_M/Q5 等会掉出 IME 内核，得不偿失 | 模型选型时必须停留在 Q4_0/Q4_1（1.7B 当前 Q4_0 ✅） |
| ~~输出长度治理~~ | ✅ 已完成（08-25：`n_predict` 硬上限 + `<\|im_start\|>` stop） | — |
| ~~prompt 冗余~~ | ✅ 已完成（08-24 删 user 后缀 + 08-25 system prompt 精简，prefill -43%） | — |
| 上下文参数配置化 | `max_context=2048` / `sliding_window_keep=1024` 硬编码在 `include/LLM.hpp:63-70` | 挪到 ini/CLI，待办 |
| 场景微调/蒸馏 | 对"短问答"风格 SFT 或蒸馏到 0.4B 级，可再提 decode 速度 | 长期项，2026-08-11 已列入议题 |

### B2. ASR

- **EP 恢复**（roadmap 待办）：SenseVoice int8 的 u8 权重不被 EP 支持。方向是用
  onnxruntime quantization 工具重导出为标准 int8（非 u8）/fp16 权重，重新尝试
  spacemit EP；EP profile 旋钮已就绪（`SPACEMIT_EP_DUMP_SUBGRAPHS` 等）。
- **流式化降首字延迟**：当前批式 RTF 0.25，说完后还要等整段转写。说话期间用
  zipformer 流式增量解码（代码已在 `StreamingASR` 保留），说完即得文本，
  首字延迟可省 `0.25 × 语音时长`。代价是准确率低于 SenseVoice，可只做"边说边解、
  结束后 SenseVoice 兜底"的混合。

### B3. TTS

- `config.max_num_sentences = 1`（`src/TTS.cpp`）已是最小延迟配置，保持。
- ~~分句粒度"首句更短"策略~~ ✅ 已完成（08-25：逗号切分 + 首句满 8 字即推，
  ini `[tts] first_sentence_len` / CLI `--tts-first-len`）。
- `models/` 已备 `kokoro-int8-multi-lang-v1_1`，与 aishell3 做 A/B：合成速度、中文韵律、
  采样率匹配度。**仍未做**（可选）。

### B4. VAD

- 参数（threshold 0.5 / min_silence 0.3s / min_speech 0.1s）来自桌面经验，
  建议结合板上真实误触发/漏触发率做一轮网格；`PLAYBACK` 打断态与 `IDLE` 态可
  用不同 threshold（打断态可调高防误打断）。

---

## 三、硬件加速

### 已落地（不再重复展开）

RVV + Zfh + Zicbop/Zihintpause、IME1（i8i4 GEMM，`vmadot` ×160）、SpacemiT ORT EP
（当前仅 VAD）、KV Q8_0、FlashAttn、`n_threads_batch=8`——LLM 1.0-1.4 → 1.88 tok/s。

### 待办（承接 roadmap，按杠杆排序）

1. **P1-a 线程亲和**：10 线程抢 8 核。建议分阶段绑核：
   GENERATING 期 `llm_worker`(4) + `tts_worker`(2) 分核，`ma_*` 钉低负载核；
   `monitor_res.sh` 的饱和窗口数据可直接验证效果。
2. **P1-b PMU 基线**：板上自编 perf + EP profile json，量化 IME 实际覆盖率
   （Q4_0 matmul 走 IME，但 attention/sample/embedding 仍是 RVV 标量路径，
   占比未知——决定后续优化该攻 GEMM 还是访存）。
3. **P2-a 投机解码**（同 B1）。
4. **P3 march/LTO**（roadmap 已评估：个位数收益，zba/zbb 追加半小时可顺手做）。

### 新增视角

- **大页 / THP**：KV cache + 0.8B 权重约 1GB+，X60 的 TLB miss 在大内存脚印下
  不可忽略；板上尝试 `madvise(MADV_HUGEPAGE)` 或系统级 THP，A/B `--test-llm` 即可验证。
- **上游跟踪**：当前 llama.cpp b8234 为 pin 版本；RISC-V 后端上游持续有 IME/RVV
  内核改进，定期 re-pin + 回归 `--test-llm` 是低成本获取加速的渠道。
- **TTS EP 恢复**：`SPACEMIT_EP_DISABLE_OP_TYPE_FILTER=Transpose` 绕过 invalid perm
  （roadmap 待办，仅需上板跑一次环境变量实验）。
- **散热/频率**：monitor 脚本已能输出降频占比；若确认温控降频，散热片/风扇是
  最廉价的"硬件加速"。

---

## 四、优先级矩阵

| # | 项目 | 维度 | 收益 | 成本 | 风险 |
|---|------|------|------|------|------|
| ~~1~~ | ~~删 TTS 调试 WAV（A1）~~ | 代码 | ✅ 已完成（08-24，ini 开关化） | — | — |
| 2 | 投机解码（B1/P2-a，drafter 0.6B + verifier 1.7B） | 模型+硬件 | 高（3.9 → 5-6+ t/s） | ~250 行 | tokenizer 兼容需首验 |
| ~~3~~ | ~~线程亲和（P1-a）~~ | 硬件 | ✅ 已完成（08-24，TTS 绑 4-7） | — | — |
| 4 | ASR EP 重量化（B2） | 模型+硬件 | 中（RTF 0.25 → 预期 <0.1，再压首响） | 1-2 天 | EP 算子覆盖不确定 |
| 5 | 音频热路径去堆分配（A2） | 代码 | 小-中 | 1-2 天 | 低 |
| 6 | PMU/IME 覆盖率实测（P1-b） | 硬件 | 间接（指路后续优化） | 1 天 | 无 |
| 7 | THP 大页 A/B | 硬件 | 小-中（若 TLB 受限） | 半天 | 内存碎片 |
| 8 | 状态机重构 + 测试骨架（A3） | 代码 | 长期（可维护性） | 2-3 天 | 回归风险，需手动验证 |
| 9 | 裁剪 whisper/StreamingASR/piper（A6） | 代码 | 小（编译时间/体积） | 1 小时 | 无 |
| 10 | 上下文参数配置化（B1） | 代码 | 小（可 A/B） | 半小时 | 无 |

建议执行顺序：2 → 6 → 4，其余按人力穿插（A3 状态机重构回归风险高，单独立项）。

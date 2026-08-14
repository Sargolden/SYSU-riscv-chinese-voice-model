# 变更日志

## 硬件优化路线图（持续更新，原 `docs/optimization-plan.md` 已并入本文档）

> 目标硬件：MilkV Jupiter M1 (Spacemit X60, 8 核 @ 1.6 GHz, 16 GB RAM, BianbuOS 2.0)
> 加速资源：RVV 1.0 (`rv64gcv_zvfh`) + SpacemiT IME1 (`xsmtvdotii`, i8i4 GEMM) + SpacemiT ORT 2.0.2 (`libonnxruntime.so` + `libspacemit_ep.so`)
> 流水线：`VAD → 录音 → ASR → LLM → TTS → 播放（AEC 打断）→ 循环`

### 执行状态

| 阶段 | 任务 | 状态 | 结果 |
|------|------|------|------|
| P0-a/b/c | sherpa-onnx 三处 provider 可配置（默认 spacemit，CLI/ini 回退） | ✅ 完成 | ASR/TTS EP 算子不兼容已回退 cpu（见 2026-08-14）；VAD spacemit 实测正常 |
| P0-d | KV `type_k=Q8_0` / `type_v=Q8_0` | ✅ 完成 | 板上 LLM **1.88 tok/s**（基线 1.0-1.4） |
| P0-e | `n_threads_batch=8` + FlashAttn | ✅ 完成 | 与 P0-d 一并实测，约 +40~90% |
| P0-f | EP 旋钮环境变量透传（sherpa-onnx session.cc） | ✅ 完成 | `SPACEMIT_EP_DUMP_SUBGRAPHS` 等 5 个旋钮可用，子图 dump 已验证 |
| P0-g | EP 异常防护（TTS/VAD try/catch） | ✅ 完成 | EP 抛 Ort::Exception 不再 terminate 进程 |
| P1-a | 线程亲和（`pthread_setaffinity_np` + ORT affinities） | ⏳ 待办 | 10 线程抢 8 核，抖动/首字延迟待优化 |
| P1-b | perf 基线 + IME 利用率实测 | ⏳ 待办 | 板上无 perf（需从 `/root/linux-6.6/tools/perf` 自编）；**该内核无 IME PMU 驱动，IME 计数器不可用**，以 EP profile json + CPU PMU 替代 |
| P2-a | 投机解码（0.5B drafter） | 🔒 已评估暂缓 | 方案已细化（draft-verify 手写路线，约 250 行，详见下方小节） |
| P2-b | `spine_llm_engine` A/B | 🔒 已否决 | 实为 ORT SDK 示例封装，后端与现状相同，换引擎无收益；仅参数 A/B 价值 |
| P3-a | `-march`/`-mtune` 调优 + LTO/PGO + RVV FFT for AEC | 🔒 已评估暂缓 | 子项拆解完成，长尾收益（详见下方小节） |

### 待办清单

```
- [x] P0-a/b/c ASR/VAD/TTS provider 可配置（--asr-provider/--vad-provider/--tts-provider + ini）
- [x] P0-d LLM KV Q8_0
- [x] P0-e LLM n_threads_batch=8 + FlashAttn
- [x] P0-f EP 旋钮环境变量透传（sherpa-onnx session.cc）
- [x] P0-g TTS/VAD EP 异常防护（try/catch）
- [ ] P1-a 线程亲和分核绑定
- [ ] P1-b 板上自编 perf + CPU PMU 基线 + EP profile 实测
- [ ] P2-a 投机解码接入 0.5B drafter（含采样器改造）
- [ ] P2-b spine_llm_engine A/B 评估
- [ ] P3-a toolchain-riscv.cmake 试 zba/zbb/zvl256b + -mtune + LTO
- [ ] ASR spacemit 恢复: SenseVoice 换非 u8 量化权重或等 EP 支持 u8
- [ ] TTS spacemit 恢复: 试 SPACEMIT_EP_DISABLE_OP_TYPE_FILTER=Transpose 绕过 invalid perm
- [ ] VAD spacemit 长时间 A/B 观察
```

### P2/P3 详细方案（已评估，暂缓执行）

#### P2-a 投机解码（剩余最高杠杆，预期 1.88 → 3+ tok/s）

**原理**：draft-verify。drafter 小模型每步快速猜 n_draft 个 token，
verifier 大模型单 batch 并行验证——批量 GEMM 摊薄 X60 上 per-token
串行 latency 瓶颈（IME 吞吐高、串行慢的场景最受益）。0.6B-Q8 当
drafter 配 0.8B-Q4 verifier，接受率预计 0.6-0.8，理论 1.8-2.5×。

**代码事实（已核实）**：
- 本仓库 llama.cpp b8234 无 C API 投机接口
  （llama.h 无 `llama_completion` / `llama_draft_model`）
- 投机支持仅存在于 common/（`common_speculative_*`），本项目未构建
  （`LLAMA_BUILD_COMMON` 未开）

**方案 A（推荐，约 250 行）**：
1. drafter: `models/Qwen3-0.6B-Q8_0.gguf`（本地已有）+ 独立 context
2. draft: drafter 每轮 prefill 完整历史 → greedy 猜最多 n_draft=8
3. verify: verifier 单 batch decode（吃满 `n_threads_batch=8`）→
   `llama_get_logits_ith` 逐位过现有 sampler chain：命中 accept
   （`llama_sampler_accept` 保持 penalty 状态），未命中以该位采样收尾
4. 兼容现有: KV 滑动窗 / abort 打断 / `<think>` 屏蔽
   （bias 需同时加进 drafter chain）
5. 入口: `--llm-draft-model` CLI + `[llm] draft_model` / `n_draft` ini，
   接受率日志打印，A/B 一键关

**方案 B（不推荐）**：开 `LLAMA_BUILD_COMMON` 接 `common_speculative_*`，
与 common_params/CLI 全家桶耦合深，改造量反而更大

**风险**：tokenizer 一致性需上板首验（Qwen3-0.6B 与 Qwen3.5-0.8B
同属 Qwen3 系 BPE，理论兼容）；输出分布无偏性由 verify 复用同一
sampler chain 保证；接受率低即关闭；内存 +~600MB（16GB 板无压力）

#### P2-b spine_llm_engine（已否决，仅参数 A/B 价值）

- 实为 SpacemiT ORT SDK 示例封装类（`spine_llm_engine.h/.cc`），
  内部仍调 llama.cpp，面向 LLaVA_Qwen2 多模态；
  `SpineArchitecture` 枚举无纯文本分支
- 视觉编码器走 ORT，LLM decode 仍走 llama.cpp IME 内核
  → 与现状后端完全相同，换引擎无收益
- 可迁移资产仅: `n_batch=2048`（我们 512）、`n_ctx=4096`、
  `min_p=0.05` + `temp=0.75` 采样链
- 结论: 不做引擎替换；如需可把 `n_batch` 做成 ini 项做 10 分钟 A/B
  （仅 prefill 长提示场景可能有感）

#### P3-a march/LTO/PGO/RVV-FFT（子项拆解完成，长尾收益）

| 子项 | 改动点 | 复杂度 | 收益/风险 |
|------|--------|--------|-----------|
| march 追加 zba/zbb/zbs + zvl256b + `-mtune=spacemit-x60` | `toolchain-riscv.cmake:20-21` 一行 + `CMakeLists.txt:92` ggml-cpu 一行 | 半小时（每改一轮全量重编 20-40min） | 个位数%，仅惠及标量密集代码；板上 ISA 已含 `zba_zbb_zbc_zbs`（cpuinfo 核实），SpacemiT 官方库 `.comment` 同组 flags，无非法指令风险 |
| LTO | voice_bot/llama/ggml 目标加 `INTERPROCEDURAL_OPTIMIZATION`（sherpa-onnx 已开，见其 `CMakeLists.txt:209`） | 半天 | 跨 .so 无效（`BUILD_SHARED_LIBS=ON`），收益局限于 voice_bot 自身 + sherpa-onnx-core 静态库；链接时间/内存翻倍 |
| PGO | `-fprofile-generate` 编 → 板上 `--test-llm`/`--test-asr` 跑训练负载 → `.gcda` 拷回 `-fprofile-use` 重编 | 1-2 天 | 热路径在 libggml-cpu.so/libllama.so，需逐 .so instrument；`GCOV_PREFIX` 适配板上路径；收益 5-10% 且依赖负载代表性 |
| AEC RVV FFT | `smallft.c`（1261 行，960 点混合基 2^6×3×5）→ `kiss_fft.c`（已随 speexdsp vendor 自带但为标量 C，需 `spx_fft_*` glue）或手写 RVV 混合基 FFT | kissfft 1-2 天 / RVV FFT 3-5 天 | ROI 最低：AEC 仅在 PLAYBACK 打断态跑 30ms 帧，非瓶颈 |

**决策**：硬件优化暂告段落。剩余杠杆排序：P2-a（投机解码）>
P1（线程亲和）> P3-a 前两项（march/LTO）>> P3-a PGO/RVV-FFT 与 P2-b。

### EP 调优旋钮速查

```bash
# 环境变量（经 sherpa-onnx session.cc 透传，仅 provider=spacemit 时生效）
SPACEMIT_EP_DUMP_SUBGRAPHS=1             # 导出 EP 编译子图 ONNX（运行目录）
SPACEMIT_EP_DEBUG_PROFILE=demo          # 导出逐子图/算子耗时 profile json
SPACEMIT_EP_DISABLE_OP_TYPE_FILTER="OPA;OPB"   # 禁止 EP 推理某些 OP 类型
SPACEMIT_EP_DISABLE_OP_NAME_FILTER="n1;n2"     # 禁止 EP 推理某些命名 OP
SPACEMIT_EP_DISABLE_FLOAT16_EPILOGUE=1  # 禁止近似后处理

# CLI / ini（A/B 回退）
./voice_bot --asr-provider cpu --vad-provider cpu --tts-provider cpu
[asr]/[vad]/[tts] provider = spacemit|cpu, [llm] n_threads_batch = 8
```

### 风险与回滚

| 风险 | 缓解 |
|------|------|
| EP 算子覆盖度差（已实测: u8 权重、Transpose invalid perm 不兼容） | provider 经 CLI/ini 暴露，一键回 `cpu`；EP 异常已被 try/catch 兜住 |
| KV Q4_0 精度损失 | 当前用 Q8_0，未启用 Q4_0 |
| 线程亲和配置错误反而抖动 | 每 stage 单独改，记录 `/proc/sched` 前后对比 |
| spine_llm_engine 兼容性未知 | 仅 A/B，不替换主干 |
| 投机解码 drafter 接受率低 | 先 dry-run 测接受长度，不达标则撤销 |

---

## 2026-08-14

### P0 硬件加速优化落地（交叉编译 + 上板实测）

按《硬件优化路线图》（见本文档顶部）P0 批次完成全部代码改动并通过 RISC-V 交叉编译。

**改动:**
- SpacemiT EP 运行期启用: ASR/VAD/TTS 三处 provider 硬编码 `"cpu"` → 可配置，RISC-V 默认 `"spacemit"`（x86 默认 `"cpu"`），经 CLI (`--asr-provider` / `--vad-provider` / `--tts-provider`) 与 ini (`[asr]` / `[vad]` / `[tts]` 的 `provider` 键) 暴露，可即时回退 A/B
- LLM KV Cache 量化: `type_k=Q8_0` / `type_v=Q8_0`（`src/LLM.cpp` load_model + rebuild_context 同步覆盖）
- LLM prefill 线程解耦: `n_threads_batch=8`（CLI `--llm-n-batch`，ini `[llm] n_threads_batch`），decode 保持 4 线程
- LLM Flash Attention: `flash_attn_type=ENABLED`
- 各模块加载日志新增 provider 输出，便于上板确认 EP 生效

**编译期验证:**
- `file`: ELF 64-bit RISC-V LP64D ✓
- `readelf -d`: NEEDED 含 `libspacemit_ep.so.2` + `libonnxruntime.so.1`，RPATH `$ORIGIN/lib` ✓
- `objdump -d libggml-cpu.so | grep vmadot` = 160 条 → IME1 i8i4 GEMM 内核已生成 ✓
- `strings voice_bot`: 含 `spacemit` provider 与 4 个新 CLI 开关 ✓
- 增量编译通过，无警告级错误

**上板实测 (2026-08-14, milkv-jupiter 100.87.167.22):**
- LLM: KV Q8_0 + FlashAttn + n_threads_batch=8 → **1.88 tok/s**（基线 1.0-1.4，约 +40~90%）
- ASR spacemit EP: **失败** — SenseVoice int8 的 u8 量化权重 EP 不支持（`weight dtype u8 not implemented`，子图 `SpineSubgraph_*_0_0`，`SPACEMIT_EP_DISABLE_OP_TYPE_FILTER=MatMul;DequantizeLinear` 无效）。**已回退 `[asr] provider = cpu`**（RTF=0.25）
- TTS spacemit EP: **失败并导致进程 abort** — VITS 的 Transpose 算子 EP 内核报 `invalid perm, input shape size is not equal to perm size`（子图 `SpineSubgraph_*_32_32`），Ort::Exception 穿过 C API 未接住 → terminate。**已回退 `[tts] provider = cpu`**；同时在 `TTSContext::synthesize` / `SileroVAD::acceptWaveform` 加 try/catch，EP 抛错不再拖死进程
- VAD spacemit EP: IDLE 语音检测实测正常，保留 `[vad] provider = spacemit`（待长时间 A/B）
- sherpa-onnx session.cc 增加 EP 旋钮环境变量透传（`SPACEMIT_EP_DUMP_SUBGRAPHS` 等），子图 dump 已验证可用
- 部署: `/root/voice_bot/`（备份 `voice_bot.old` + `voice_bot.crash` + `/root/voice_bot.bak.20260814`），补传 `silero_vad.onnx` + SenseVoice 模型到 `/root/models/`
- 备份: submodule 内部改动（sherpa-onnx EP 旋钮透传、llama.cpp IME 内核）已另存 `patches/*.patch`——父仓库 push 不携带 submodule 工作树改动，克隆后需 `git apply` 恢复

**待办:**
- SenseVoice 换非 u8 量化方案（fp32 / fp16 权重）或等 EP 支持 u8 权重后再开 ASR spacemit
- VITS 试 `SPACEMIT_EP_DISABLE_OP_TYPE_FILTER=Transpose` 能否绕过 invalid perm（可用环境变量直接试，需上板）
- VAD 在真实语音下的 spacemit EP 正确性长时间观察

## 2026-08-12

### VAD 打断机制重新设计 (AEC + Silero VAD)

基于 SpeexDSP 声学回声消除 + Silero VAD 实现了全双工打断机制。

**架构变更:**
- 全局替换为 Silero VAD: 移除 WebRTC VAD (`src/VAD.cpp`, `include/VAD.hpp`, `third_party/vad/`, `CMakeLists.txt` 中 `webrtc-vad` target)
- 新增 SpeexDSP AEC 模块: `third_party/speexdsp/` (vend 回声消除子集: `mdf.c` + `fftwrap.c` + `smallft.c`)
- 新增 AecProcessor: `include/AecProcessor.hpp`, `src/AecProcessor.cpp` (SpeexDSP MDF 封装, float32→int16 转换)
- 新增 FarEndRefBuffer: `include/FarEndRefBuffer.hpp`, `src/FarEndRefBuffer.cpp` (TTS 输出分流远端参考, 线性插值重采样)

**数据流 (PLAYBACK 打断):**
```
TTS out (44.1kHz) → resample to 16kHz → FarEndRefBuf ─┐
                                                        ├→ SpeexDSP AEC → SileroVAD → isDetected? → INTERRUPT
Mic in (16kHz)    ─────────────────────────────────────┘
```

**状态机:**
- IDLE: Silero VAD 检测语音段 → ASR → GENERATING
- GENERATING: 初始化 AEC + FarEndRef, 启动 TTS 流水线
- PLAYBACK: 推入 AEC 帧处理 → SileroVAD 回音消除后检测打断 → 触发时停止 TTS/播放, 返回 IDLE
- 单 SileroVAD 实例: IDLE 做语音检测, PLAYBACK 前 reset() 做打断检测

**移除:** `USE_SILERO_VAD` 条件编译 → Silero 成为唯一 VAD, 不再需要 `#ifdef`

## 2026-08-11

### 待解决问题

1. **CPU/IME 利用率验证** — 需在板上用 perf 实测向量指令占比和 IME 硬件使用率
2. **LLM 速度优化** — 当前 RISC-V 上 1-1.4 tok/s, 考虑:
   - 0.5B 模型替换
   - KV Cache int8 量化
   - 投机解码
   - 模型微调 + 蒸馏

### 已完成 / 已确认

- [x] ASR 模型升级至 SenseVoice int8
- [x] LLM streaming + TTS 流水线并行
- [x] VAD 打断功能移除 (无 AEC 不可靠, 代码留存在 git tag `archive-pre-restructure`)
- [x] TTS 播放采样率 8kHz 为实测优化值, 非 bug

## 2026-08-08

### VAD 打断系统移除

经过多轮架构调整和参数调优, VAD 打断功能无法在真实场景中可靠工作。核心矛盾: 能量域阈值无法区分 TTS 回声与用户语音。

移除内容 (代码备份至 git tag `archive-pre-restructure`):
- 双 VAD 实例 (main + barge_in)
- PLAYBACK 打断检测
- `collectBargeSpeech()`, `drainSpeechEnd()`, `pollBargeIn()`

结论: 引入 WebRTC AEC 是打断功能的前置条件。

### 修复项

- [x] Debug 构建链接失败
- [x] CLI 参数化 (9 个参数)
- [x] ASR 精度差 (SenseVoice int8)
- [x] PLAYBACK 永不退出 (static 变量 bug)
- [x] ASR 逐轮变慢 (IDLE 滑动窗 + trimSilence)
- [x] ASR drain() 无限循环 (5s 超时)
- [x] VAD 能量预过滤 + 噪声底自适应
- [x] LLM 日志过滤器 (抑制 abort 期间 decode 失败日志)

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
| P1-a | 线程亲和（`pthread_setaffinity_np` + ORT affinities） | ✅ 完成并实测定型 | LLM 不绑核（绑簇毁 prefill 3.5 倍）、TTS 绑 4-7，见 2026-08-24 |
| P1-b | 资源/性能基线实测 | 🔒 已否决（2026-09-03） | 不立专项；需要时用现有 `monitor_res.sh`/`analyze_res.py`/`run_experiments.sh` 临时采集即可 |
| P2-a | 投机解码（0.6B drafter） | 🔒 已否决（2026-09-03） | 复杂度/收益比不划算（300-450 行 + tokenizer 兼容风险 + 采样器改造），方案存档见下方小节，不再执行 |
| P2-b | `spine_llm_engine` A/B | 🔒 已否决 | 实为 ORT SDK 示例封装，后端与现状相同，换引擎无收益；仅参数 A/B 价值 |
| P3-a | `-march`/`-mtune` 调优 | 🔒 已评估暂缓 | 2026-08-30 复审后仅保留 march/mtune 子项；LTO/PGO/RVV-FFT 因复杂度/收益比过差已删（见下方小节） |

### 待办清单

> 2026-09-03 优化收尾决策后，本清单只保留"改配置/一行代码"级别的可选项，
> 其余全部否决（详见 2026-09-03 条目）。

```
- [x] P0-a/b/c ASR/VAD/TTS provider 可配置（--asr-provider/--vad-provider/--tts-provider + ini）
- [x] P0-d LLM KV Q8_0
- [x] P0-e LLM n_threads_batch=8 + FlashAttn
- [x] P0-f EP 旋钮环境变量透传（sherpa-onnx session.cc）
- [x] P0-g TTS/VAD EP 异常防护（try/catch）
- [x] P1-a 线程亲和分核绑定（2026-08-24 完成并实测定型：LLM 不绑核、TTS 绑 4-7）
- [ ] P3-a march 试 zba/zbb/zbs/zvl256b + -mtune（半小时，可选；LTO/PGO/RVV-FFT 子项已删）
- [ ] ASR threads 4→8 A/B（只改 ini，可选）
- [ ] THP 大页 A/B（半天，可选）
- [ ] VAD spacemit 长时间观察（被动，不设专项）
- [v] P1-b 基线专项（已否决，需要时临时采集）
- [v] P2-a 投机解码（已否决，方案存档）
- [v] ASR spacemit 恢复 / EP 重量化（已否决）
- [v] kokoro TTS A/B、上下文参数配置化、音频热路径重构、状态机重构、事件驱动、微调蒸馏（已否决）
```

### P2/P3 详细方案（已评估，暂缓执行）

> **2026-09-03 更新：P2-a 投机解码已正式否决**（见当日条目），本节仅作方案存档，不再执行。

#### P2-a 投机解码（剩余最高杠杆，预期 1.88 → 3+ tok/s）【已否决，方案存档】

**原理**：draft-verify。drafter 小模型每步快速猜 n_draft 个 token，
verifier 大模型单 batch 并行验证——批量 GEMM 摊薄 X60 上 per-token
串行 latency 瓶颈（IME 吞吐高、串行慢的场景最受益）。0.6B-Q8 当
drafter 配 1.7B-Q4 verifier（08-30 模型定型后的组合，08-24 实测 1.7B
应用级 decode 3.9 t/s），接受率预计 0.6-0.8，理论 1.8-2.5×。

**代码事实（已核实）**：
- 本仓库 llama.cpp 213c4a0b8（b7855-379，无 C API 投机接口）
  （llama.h 无 `llama_completion` / `llama_draft_model`）
- 投机支持仅存在于 common/（`common_speculative_*`），本项目未构建
  （`LLAMA_BUILD_COMMON` 未开）；但树内
  `examples/speculative-simple` 是纯 C API draft-verify 的现成模板
- `generate_response`（src/LLM.cpp:224）仅 ~140 行、纯 C API，
  外部契约只有 per-token 回调 + requestStop()，改造面收敛于单文件

**方案 A（推荐，复估约 300-450 行含配置/日志）**：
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

**风险**：tokenizer 一致性需上板首验（Qwen3-0.6B 与 Qwen3-1.7B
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

#### P3-a march/mtune（2026-08-30 复审后仅存子项）

> 原方案含 LTO/PGO/AEC RVV-FFT 三个子项，复审因复杂度/收益比过差**整体删除，不再考虑**：
> - **LTO**：`BUILD_SHARED_LIBS=ON`（SpacemiT ORT 仅 .so），热路径全在
>   libggml-cpu/libllama 等 .so 内，跨 .so LTO 无效，仅惠及非热点的
>   voice_bot 自身，且链接时间/内存翻倍——收益趋零
> - **PGO**：需逐 .so instrument（热路径在第三方 .so）+ `GCOV_PREFIX`
>   板上路径适配，1-2 天工作量换 5-10% 且依赖负载代表性
> - **AEC RVV FFT**：AEC 仅 PLAYBACK 打断态跑 30ms 帧非瓶颈，
>   kissfft 移植 1-2 天 / 手写 RVV 混合基 3-5 天，ROI 全表最低

| 子项 | 改动点 | 复杂度 | 收益/风险 |
|------|--------|--------|-----------|
| march 追加 zba/zbb/zbs + zvl256b + `-mtune=spacemit-x60` | `boards/spacemit_x60.cmake` BOARD_MARCH 一行 + `CMakeLists.txt:118` ggml-cpu 一行 | 半小时（每改一轮全量重编 20-40min） | 个位数%，仅惠及标量密集代码；板上 ISA 已含 `zba_zbb_zbc_zbs`（cpuinfo 核实），SpacemiT 官方库 `.comment` 同组 flags，无非法指令风险 |

**决策**：硬件优化暂告段落。剩余杠杆排序：P2-a（投机解码）>
P1-a 线程亲和上板验证 > P1-b 基线实测 > ASR threads A/B > P3-a
march/mtune >> 已删除的 LTO/PGO/RVV-FFT 与已否决的 P2-b。

> 2026-09-03 收尾决策后此排序作废：P2-a / P1-b 已否决，P1-a 已完成，
> 仅余 P3-a march/mtune、ASR threads A/B、THP 三个可选项。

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
| 投机解码 drafter 接受率低 | 先 dry-run 测接受长度，不达标则撤销 |

---

## 2026-10-18

### VAD 噪音卡死修复 + 采集脚本三处 bug 修复 + asr_bench 新增

**VAD 卡死根因（实锤，库内隐藏机制）**：sherpa-onnx `voice-activity-detector.cc`
的 AcceptWaveform 在内部缓冲超过 `max_speech`（ini 20s）后，会把判定阈值**静默**
切换为硬编码 0.90 / min_silence 0.1s（逃逸舱，`new_threshold_=0.90`），缓冲排空才
恢复。持续环境噪音（实测：室友打游戏）使语音段永不闭合 → 缓冲只涨不消 → 阈值永久
0.90，表现为"贴麦说话也不触发"。闭合条件随阈值联动恶化（neg_threshold=0.75），
形成卡死闭环。VAD 本身**没有**任何"环境噪音校准"机制。

**应用层修复（`src/main.cpp`，不改第三方库）**：

1. PLAYBACK 逐帧丢弃已闭合段——打断判定只用在途状态，闭合段无消费者，
   积压后会被带回 IDLE 误识别为幻影问句；
2. `leavePlayback(keep_vad=true)` 时 `silero_vad.clear()`——保留在途语音
   （vad_carry 设计意图）但丢弃陈旧闭合段；
3. IDLE watchdog：`isDetected()` 连续超过 `max_speech+5s` 判定逃逸舱卡死，
   主动 `reset()` 恢复阈值与模型 RNN 状态并打印日志。正常语音在 max_speech
   处已被强制收尾，不误伤。

**采集脚本 bug（20261018_204617 复测暴露，均已修复验证）**：

- bench `--ab` 中间档 `q8KV+noFA` 非法：llama.cpp 中 V cache 量化强制要求
  flash_attn（llama-context.cpp:2895 报错），阶梯改为
  `f16+noFA → q8K+noFA(仅K量化) → q8KV+FA`；
- report 的 bench 行全是 0.00：llama-bench CSV 所有字段带引号，awk 解析前
  未剥引号导致数值字段全部归零；
- dialog TTFT≈0：llama.cpp `LLAMA_LOG_DEBUG("set_abort_callback: call")`
  在 "[AI]: " 后独占一个写块被误认为首 token，现按噪声块偏移跳过；
  用旧数据验证恢复出 TTFT≈2.1s（首轮 2.95s 含 system prompt prefill，
  后续轮 1.6-1.7s，KV 跨轮复用的直接证据）。

**bench 复测新发现**：tg128@8t ≈ 1.0 tok/s vs @4t 4.2 tok/s——8 线程 decode
比 4 线程慢 4 倍（疑似跨簇同步开销），从反面佐证运行时 decode=4 线程的决策；
KV 量化+FA 在 128 token 短上下文差异甚微（KV 访存占比小），展示该优化价值
需长上下文档位（llama-bench `-d`）。

**asr_bench 新增**：`tools/asr_bench.cpp`（EXCLUDE_FROM_ALL，照 tts_bench
模式），固定 test_wavs/zh.wav 解码 3 轮测 ASR RTF（输入可复现，附识别文本
核对）；采集脚本新增 `asr` 阶段（`--asr-bin`/`--wav`），report/summary 已收编。
板上实测 RTF 均值 0.212-0.215，识别文本正确。

## 2026-09-29

### 答辩收尾：新增 `scripts/collect_defense_metrics.sh` 外部测量采集脚本

进入答辩准备阶段。2026-09-12 精简化删除 `--test-*` 自测模式与分项计时后，
`run_experiments.sh` 对交付二进制失效；本脚本**不改交付代码**，完全从进程
外部采集答辩所需指标并自动汇总报告。答辩演示的二进制即被测二进制。

**口径决策（用户拍板）**：changelog 中优化期的性能数字均为早期 AI 会话所测、
未经答辩人亲自复现，**一律不作答辩引用**（仅内部备查）；PPT 数字全部来自
本脚本在最终交付二进制、最终配置上的板上复测。"优化前→后"的对比叙事改用
`bench --ab` 开关阶梯（f16+noFA → q8KV+noFA → q8KV+FA，同板同模型单变量）
表达，含义直接且可现场重测；绑核等反例如被追问数字，改 ini 单变量重跑补齐。

**子命令与产出（`all` = 依次全跑，输出 `defense_metrics/<时间戳>/`）：**

| 阶段 | 产出 | 内容 |
|------|------|------|
| `env` | env_snapshot.txt + config_snapshot.ini | cpuinfo ISA（核对 RVV/xsmtvdotii）、频率/调频、内存、温度、ini 快照、模型文件与大小、二进制 sha256 |
| `ime` | ime_check.txt | objdump vmadot 计数 + readelf NEEDED/RPATH + ldd，输出 PASS/FAIL 判定（答辩截图素材） |
| `bench` | bench_baseline.csv | llama-bench pp512/tg128 × 线程 4,8，口径同 bench_llm_board.sh，只测最终定型模型；`--ab` 追加上述开关阶梯（CSV 首列 preset） |
| `tts` | tts_rtf.csv | 新增 `tools/tts_bench.cpp`（EXCLUDE_FROM_ALL，仿 vad_probe 模式；配置与 src/TTS.cpp 完全一致），3 句×3 轮逐句计时出 RTF |
| `dialog` | dialog_timing.csv + res_*.csv + first_response_manual.csv | 真实对话分段计时（每轮 ASR RTF、ASR→LLM 间隙、TTFT、整轮生成时长、回复字数与字/秒）+ 自动挂接 monitor_res.sh + 秒表首响手动录入 |
| `report` | report.md + summary.csv | 自动汇总"指标×数值×口径×来源文件"；**不含历史存档清单**，附复测方法说明 |

**dialog 外部计时原理**：voice_bot stdout 标记（`[ASR] Transcribing Xs...` /
`[You]:` / `[AI]: ` / 生成结束 `\033[0m`）都是无换行 flush，行级时间戳无法区分；
改为对 stdout **每个写块**打时间戳（`script -T` 优先，python3 捕获兜底，
`COLLECT_ENGINE` 可强制），再用 `grep -abo` 取标记字节偏移映射回写块时间，
逐轮还原分段耗时。应用级 TTFT ≈ prefill + 首个 decode + sample（含采样链）；
回复字数取 `[AI]: ` → `\033[0m` 区间的 UTF-8 码点数，字/秒为应用级生成速度
（与裸 bench 的 tg 对照，gap 即应用层开销）。

**与 defense-qa §0 口径的一点偏差**（文档已同步）：
"生成至首句"段改用 TTFT 代替——`[Speaking...]` 标记只在 think token 经过
回调时打印，模板级 think 预填后正常对话不出现。

**实现期踩坑存档**（复用价值）：
- `script -T` timing 文件记录的是**块间隔**而非绝对时间（scriptreplay 格式），需累计；
- 新版 util-linux `script -q` 只抑终端提示，typescript 文件仍带 `Script started/done`
  头尾行，不在 timing 字节流内，必须剥行否则偏移整体错位；
- awk（含 mawk）中**未初始化变量做数组下标是空串键而非 0**，计数器必须 BEGIN 初始化；
- 非交互 shell 的后台任务继承 SIGINT=IGNORE（trap 装不上），停 monitor_res.sh 须用 TERM。

已验证：x86 开发机全阶段实跑（env/ime/report 真二进制；tts_bench 真实模型
RTF；bench --ab 用 stub 验证三档阶梯与 preset 列；dialog 用模拟 stdout 时序
双引擎对照，解析值与已知时序完全一致，字数统计正确）；shellcheck 零告警。
板上待跑：`cmake --build build_riscv --target tts_bench` 并部署后，
`bash collect_defense_metrics.sh all --ab -b ./voice_bot`。

操作文档：**[docs/metrics-collection-guide.md](metrics-collection-guide.md)**
（部署清单、分阶段判读要点、产物对照表、PPT 引用格式、故障排除、
答辩前一天 checklist），README 文档列表已收录。

## 2026-09-12

### 代码精简化：删除全部调试/测试代码，CLI 收敛为三个选项

项目进入交付阶段，将含大量调试代码的版本整体备份至 `backup_debug_version/`
（src/、include/、CMakeLists.txt、README.md、config/、boards/），主代码做如下精简：

**已删除的调试/测试设施：**

| 删除项 | 原位置 |
|--------|--------|
| `--test-llm` / `--test-asr` / `--test-tts` 自测模式（含 `--test-abort` 模拟打断） | main.cpp |
| `Timer` 全局计时报告（`Timer::begin/end/report`、按状态计时、`[STATE]` 迁移日志） | Timer.cpp/hpp（文件已删）+ main.cpp |
| LLM 逐 token 分项耗时（prefill/decode/sample ms + tok/s 报告） | LLM.cpp |
| `setVerboseEvict()` KV 驱逐日志开关、`get_n_past()` | LLM.cpp/hpp |
| TTS 调试 WAV 落盘（`setDebugWav`、`tts.debug_wav` ini 键、`/tmp/tts_debug_stereo.wav`） | TTS.cpp/hpp + 4 个 ini |
| TTS 每句合成计时打印（"合成 Xms ⚠️慢于实时"）与每次合成的 sample_rate 打印 | TTS.cpp |
| `StreamingASR` 流式识别类（早已被 OfflineASR 取代的死代码） | ASR.cpp/hpp |
| `AudioDevice::debugPlayBuffer()`（从未被调用） | AudioDevice_v2.1.cpp/hpp |

**CLI 收敛：** 只保留 `--config <path>` / `--vad` / `--manual`（外加 `--help`）。
原 `--llm-model`、`--threads`、`--asr-provider` 等约 20 个命令行选项全部删除，
对应配置统一经 INI 文件设置（`config/default.ini.example` / `boards/<BOARD>.ini`）。

**构建精简：** whisper.cpp 子模块在代码中完全未使用，已从 CMakeLists 摘除
（不再编译/链接）；子模块目录本身保留在磁盘上未删除。

**影响说明：** `scripts/run_experiments.sh`、`bench_llm_board.sh`、`deploy_bench.sh`、
`monitor_res.sh`、`analyze_res.py` 等基准脚本依赖已删除的 `--test-*` 模式与
分项耗时输出，对本版本二进制已失效，保留在仓库中仅供参考；如需恢复测试能力，
从 `backup_debug_version/` 取回对应代码即可。

## 2026-09-03

### 优化收尾决策：硬件优化阶段关闭，复杂项全部否决

用户决策：不再进行复杂优化（复杂系统稳定性差，也无法沉淀稳定方法论）。
据此对全部剩余优化项做最终处置，已应用手段清单另见
`docs/applied-optimizations.md`（同日创建）。

**已否决（不再执行，方案/分析存档备查）：**

| 项目 | 否决理由 |
|------|----------|
| P2-a 投机解码（0.6B drafter） | 300-450 行改造 + tokenizer 兼容风险 + 采样器链改动，换 decode 局部提速；复杂度高 |
| ASR EP 恢复 / 重量化 | EP 算子覆盖打地鼠（u8 权重、Transpose、Mul/Reshape/Gather 连环不兼容），依赖外部 EP 升级，不可控 |
| P1-b 性能基线专项 | 不立专项；需要时用 `monitor_res.sh`/`analyze_res.py`/`run_experiments.sh` 临时采集 |
| kokoro TTS A/B | 当前 aishell3 RTF 0.35-0.42 已达标，换模型收益不确定 |
| 音频热路径去堆分配（A2） | x86 无感、板上非瓶颈，重构引入回归风险 |
| 状态机重构 + 测试骨架（A3） | 2-3 天工作量，纯可维护性收益，回归风险高 |
| 轮询 → 事件驱动（A5） | 当前不是瓶颈 |
| 上下文参数配置化 | 现值可用，无 A/B 需求 |
| 场景微调/蒸馏 | 长期项，超出本阶段范围 |

**保留的可选项（零架构变化，失败即回退，想做才做）：**

1. **P3-a march/mtune**：`boards/spacemit_x60.cmake` BOARD_MARCH 追加 zba/zbb/zbs/zvl256b + `-mtune=spacemit-x60`，半小时改动 + 一次全量重编。
2. **ASR threads 4→8 A/B**：只改 ini（ASR 阶段 LLM 空闲，8 核可用）。
3. **THP 大页 A/B**：板上半天实验，`--test-llm` 即可验证。

**被动观察（不写代码，不设专项）：** VAD spacemit 长期稳定性随日常使用观察；
llama.cpp 上游 IME/RVV 内核改进半年左右 re-pin 一次并回归 `--test-llm`。

## 2026-09-02

### 对比实验指标采集脚本（run_experiments.sh）

为"不同模型 / 硬件加速 provider / 线程配置"的批量 A/B 实验新增
`scripts/run_experiments.sh`（纯 bash 零依赖，板上/开发机通用）：

- 复用 `--test-llm/--test-asr/--test-tts` 自测模式，按实验矩阵
  （`scripts/experiment_matrix.example.tsv`：`标签 | 模式 | 附加参数`）逐组拉起进程
- 指标：LLM 加载耗时 / tok/s / prefill/decode/sample 分项 / 首 token 延迟估算
  （ttft_ms_est ≈ prefill+decode+sample）、ASR/TTS RTF、进程与整机 CPU%、
  RSS 峰值、温度峰值
- 输出单个聚合 CSV（`experiment_logs/exp_<时间戳>.csv`，25 列，顶部 # 行环境元信息）
  + 终端汇总表；支持 `-r` 重复取均值
- 与 `monitor_res.sh` 分工：本脚本出每次实验一行的对比指标，后者出细粒度时序
- 已在 x86 开发机验证（LLM 多轮 × 重复 / TTS / ASR 三种模式解析均正确）；
  可直接支撑 P1-b 性能基线与后续 P3-a march A/B

## 2026-08-30

### 模型 A/B 决策落定 + 首响实测达标（模型层优化收尾）

承接 2026-08-24 的"后续决策点"与 2026-08-25 的"待用户实测"，两项均已完成：

1. **LLM 模型 A/B 结论：质量优先，定型 Qwen3-1.7B-Q4_0**。
   板上已实际切换运行（dense 架构，应用级 decode ~3.9 t/s、prefill 2.9s/90 tok，
   均优于 0.8B hybrid 对应项，详见 08-24 对比矩阵）。仓库内默认配置同步更新，
   消除文档/代码与实际运行状态的偏差：
   - `boards/spacemit_x60.ini` `[models] llm` → `Qwen3-1.7B-Q4_0.gguf`
   - `config/default.ini.example`、`README.md`、`src/main.cpp` 默认路径同步
   - 通用板卡模板（`boards/generic_*.ini`）保留 0.8B（低配板兜底）
   - 投机解码 drafter 沿用 `Qwen3-0.6B-Q8_0`，verifier 即 1.7B 本体
2. **首响实测达标**：8/25 分句策略（逗号切分 + 首句 8 字提前切）+ system
   prompt 精简后，真实对话首响（说完 → 首字出声）约 **6s**（优化前 10-30s），
   达到预期目标。

**模型层遗留（转入下一阶段，非阻塞）**：kokoro TTS A/B、ASR EP 重量化（RTF
0.25 → 预期 <0.1）、上下文参数配置化。

## 2026-08-25

### 首响延迟压缩 + TTS EP 定性 + --test-tts 工具

> 用户实测真实对话首响 10-30s（用户说完 → 首字出声）。链路拆解：
> VAD 静音(0.5s) → ASR(~1.3s) → prefill(3.2s) → 生成至首完整句(2.5-5s+)
> → TTS 合成(0.7-1.4s)。

**改动（板上实测验证）:**

1. **分句策略改造**（`src/main.cpp` GENERATING 回调）：
   - 逗号（，,）也成为切分点（≥2 码点防碎句）——LLM 说到逗号 TTS 即开工，
     不必等句号；
   - 首句提前切分：首句无标点时满 N 码点即推（默认 8，ini
     `[tts] first_sentence_len` / CLI `--tts-first-len`，0 关闭）；
   - 覆盖"首句很长不带逗号"的最差情形。
2. **system prompt 精简**（`src/LLM.cpp`）：~110 → ~55 字符，删除已被
   模板级 think 预填取代的"禁止思考"类指令。首轮 prompt 总量 ~104 →
   ~66 token（含删 user 后缀、预填替代自生成 think 块的合计效果），
   **板上 prefill 3214 → 1825ms（-43%）**。
3. **生成上限与 stop 序列**（`src/LLM.cpp`）：`n_predict` 硬上限（默认
   200，ini `[llm] n_predict` / `--llm-n-predict`）+ `<|im_start|>` 作为
   额外 stop（模型开新 turn 时终止本轮）——治尾部 30s 长篇情形。
4. **TTS EP 恢复实验（定性失败）**：`SPACEMIT_EP_DISABLE_OP_TYPE_FILTER=
   Transpose` 确实绕过了原 Transpose invalid perm，但暴露 EP 分区器更深的
   问题——session 创建期依次对 Mul → Reshape → Gather 报 "kernel not
   found"（认领了未实现类型约束的节点），打地鼠无尽头。**结论：spacemit
   EP 与 VITS 不兼容，TTS 定格 cpu（RTF 0.35-0.42）**。已顺手在
   `TTSContext::load_model` 加 EP 异常防护 + 自动回退 cpu（此前防护只包
   synthesize，session 创建期抛错会 terminate 进程）。
5. **新增 `--test-tts <text>` 自测模式**：合成 3 句测速（RTF），与
   `--tts-provider` 配合做 EP A/B——本次实验的工具基础。

**待用户实测**：真实语音对话首响体感（预期简单问题 10s → 6s 左右；
LLM 到首个逗号 ~8 字 ≈ 2s，加 ASR+prefill+TTS ≈ 5-6s）。

## 2026-08-24

### 彻底解决思考模式泄漏：模板级预填空 think 块

**问题**：换 Qwen3-1.7B 后模型仍会输出思维链。此前尝试过的方法全部失效：
- system prompt "严禁思考"指令——模型遵循度差；
- logit bias 物理屏蔽——被采样器单候选路径绕过（从未生效），真正启用后
  模型直接输出 EOG 放弃作答（见下方"证伪"记录）。

**正解**（`src/LLM.cpp` load_model + generate_response）：Qwen3 官方 chat
template 的 `enable_thinking=false` 机制——在 `"<|im_start|>assistant\n"`
之后**预填空 think 块** `"<think>\n\n</think>\n\n"`。模型将预填内容视为
"思考已完成"，从下一个 token 起直接作答。这是模板级开关，不经采样、
不依赖指令遵循，稳定可靠。

- 启用判定：`<think>`/`</think>` 各 tokenize 恰好 1 个 token（含该特殊
  token 的模型才会命中；不能用 `llama_vocab_is_control` 判定——Qwen 系
  将其标为 USER_DEFINED 而非 CONTROL，此坑实测踩过）；
- 对 Qwen3.5-0.8B 同样生效：模型原本每句自生成空 think 块（约 5 token），
  预填后连这也省了（x86 实测 17→7 token/句）；
- 上板实测（1.7B）："为什么天空是蓝色的"等物理/比较类问题均直接作答，
  零 think token 输出。

### LLM 性能诊断与修复：1.88 → 4.4+ tok/s（热运行 2.3 倍）

> 背景：1.88 tok/s 与上游同 SoC 参考（Qwen2.5-0.5B Q4_0 tg128 ≈ 10 tok/s）
> 差距过大，怀疑 Qwen3.5 混合架构（recurrent/SSM 层）未走 IME 加速路径。

#### 一、板上诊断结果（llama-bench A/B + 应用分项计时）

**llama-bench 矩阵**（KV Q8_0 + FA，`/root/llama-bench/bench_20260824_210249.csv`）：

| 模型 | 架构 | pp512 @4t | tg128 @4t |
|------|------|-----------|-----------|
| Qwen3.5-0.8B | hybrid | 12.9 t/s | **5.70 t/s** |
| Qwen3.5-2B | hybrid | 8.7 t/s | 2.93 t/s |
| Qwen3-1.7B | dense | **20.2 t/s** | 4.22 t/s |

**核心发现：hybrid 无罪，损耗全在应用层。** 0.8B 裸测 5.70 t/s 是应用内
1.88 的 3 倍；hybrid 的循环层拖慢的是 **prefill**（小算子+频繁屏障，
pp512 比 dense 1.7B 慢 36%），decode 反而略快。为生成循环新增分项计时
（prefill/decode/sample，`src/LLM.cpp` generate_response）后定位出两个
应用层元凶：

1. **采样链顺序错误（~220ms/token 隐性开销）**：原链条
   `temp → top_p → top_k → …` 中 top_p 的实现第一步就是对候选全集做
   softmax + partial_sort——248K 词表 = 每 token 248K 次 expf + 全集排序，
   X60 上耗时上百 ms（llama-bench 不跑采样链故无此项）。重排为
   `temp → top_k(40) → top_p → penalties → dist` 后 top_p 只作用于
   40 个元素：**sample 220ms → 6ms/token**。
2. **LLM 线程绑核反而毁掉 prefill（3.5 倍）**：X60 为 2 簇×4 核（独立
   1MB L2）。绑簇 0-3 时 decode 不变（178ms/tok，调度器本就归簇），
   但 prefill 的 8 个 batch 线程被挤进 4 核，hybrid 模型 prefill 从
   3.6s 恶化到 12.5s（90 token）。跨簇掩码 0-5 更糟（decode 慢 2.5 倍，
   两 L2 间弹跳）。**最终配置：LLM 不绑核，TTS 绑 4-7 隔离**。
   另发现：前次记录的"KV Q8_0+FA 后 1.88 tok/s"中约 1/3 是采样链开销。

**修复后实测（0.8B，板上 `--test-llm` 三轮）**：

| 轮次 | 整体 | 分项 |
|------|------|------|
| 第 1 轮（冷启动 90 tok prefill） | 2.31 t/s | prefill 3.48s，decode 178ms/tok，sample 6ms/tok |
| 第 2/3 轮（热运行） | **4.40 / 4.46 t/s** | decode 稳定 5.4 t/s |

#### 二、`<think>` 屏蔽机制证伪与移除

原 logit bias 屏蔽 `<think>` **从未真正生效**：temp=0.2 常把候选集塌缩成
单个 token，`dist` 的单候选快速路径（`llama-sampler.cpp` size==1 直接
p=1.0 选中）绕过了 bias——模型一直靠输出空 think 块"<think>\n\n</think>"
绕行（约 5 token/句，由上层回调隐藏）。实测把 bias 提前生效后：误杀的
换行符 token (id 198，来自 "Ċ<think>" 字面量 tokenize 的垃圾产物) 直接
毁掉生成；即便精确只屏蔽 `<think>` 本身，Qwen3.5-Instruct 被拒绝输出
think 块后次优选择是 `<|im_end|>`（首 token 即 EOG，0 token 输出）。
**结论：移除 bias**，保留模型自然空 think 块；换 dense 模型（Qwen3-1.7B
原生支持非思考模式）后可重新评估。

#### 三、其余 Phase 0 改动

1. **TTS 调试 WAV 默认关闭**（`src/TTS.cpp`）：原每句逐样本 fwrite 拖慢
   tts_worker；改 ini `[tts] debug_wav` / CLI `--tts-debug-wav` 开关，
   开启时整段缓冲单次写入。
2. **删 user turn 冗余 think 后缀**（`src/LLM.cpp`）：与 system prompt
   重复，白耗 prefill。
3. **P1-a 线程亲和工具**（新增 `include/ThreadAffinity.hpp`）：ini/CLI
   可调可关；ggml/OpenMP 计算线程由 llm_worker 派生并继承掩码，TTS 的
   ORT 池经 `ScopedAffinity` 守卫 init 继承 4-7。
4. **llama-bench 诊断工具包**（`scripts/deploy_bench.sh` +
   `scripts/bench_llm_board.sh`）：独立交叉构建（同 IME1 标志，验证 160
   条 vmadot），Qwen3-1.7B-Q4_0 已传板（`/root/models/`，MD5 校验一致）。

#### 四、后续决策点

- **模型切换评估（质量优先）**：1.7B dense 应用级 decode 3.9 t/s（253ms/tok）、
  prefill 比 0.8B 还快（2.9s vs 3.6s / 90 tok）、参数 2.3 倍。典型回答总时
  长 0.8B≈10.7s vs 1.7B≈13.0s——质量大幅提升、速度代价 ~20%。ini 改
  `[models] llm` 一行即可切换 A/B。
- **投机解码**（P2-a 方案不变）：0.6B-Q8 drafter；verify 换 1.7B 可兼得
  质量与速度。
- prefill 仍是冷启动大头（3.5s/90 token）：system prompt 精简、首句
  更短策略可进一步压首响延迟。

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

### 资源监测体系（线程命名 + 采集/分析脚本）

为"是否还有优化空间"数据采集做准备：

- **线程命名**：`llm_worker`（LLM 生成线程）/ `tts_worker`（TTS 合成线程）/ `ma_capture` / `ma_play`（miniaudio 设备线程，在回调内 `pthread_setname_np`）。主线程保持 `voice_bot` 不改名，避免破坏 pgrep/killall
- **`scripts/monitor_res.sh`**（板上运行，零依赖读 /proc+sysfs）：每 tick 一行 CSV——负载/内存/RSS/每核 CPU%/每核频率/温度/各线程 CPU%。`-p PID` 挂接、`-c cmd` 自启动、`-e` 注入 `SPACEMIT_EP_DEBUG_PROFILE`、`-i/-d/-o` 间隔/时长/输出
- **`scripts/analyze_res.py`**（开发机）：生成报告——每核 avg/max/超阈值占比、降频占比、温度、RSS、线程 CPU Top-N、饱和窗口判定与优化方向提示
- 部署: 板上 `/root/voice_bot/scripts/`，输出 `/root/voice_bot/logs/`
- 采集建议: 完整语音交互会话期间挂接采集（`monitor_res.sh -i 1` 跑到 Ctrl+C），CSV 拉回开发机分析；重点看 GENERATING 阶段 llm_worker 与 tts_worker 的抢核情况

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

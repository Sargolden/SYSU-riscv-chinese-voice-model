# 模拟答辩问题库（voice_bot @ MilkV Jupiter M1）

> 用途：赛前抽题演练 + 技术文档/答辩 PPT 素材索引。
> 难度：★ 基础送分题 / ★★ 需要讲清因果 / ★★★ 老师可能深挖到底的题。
>
> **口径原则：本文档不含任何性能数字。** 答辩 PPT 引用的数字必须全部来自
> `scripts/collect_defense_metrics.sh` 的板上复测（2026-09-29 决策：changelog 中的
> 优化期数字为早期 AI 会话所测、未经答辩人亲自复现，一律不作答辩引用，仅内部备查）。
> 答题要点后括号内为证据锚点：changelog 日期、文件路径——锚点用于讲清来龙去脉，
> 数字以复测报告 `defense_metrics/<ts>/report.md` 为准。
>
> ⚠️ 注：文中涉及的 `--test-llm`/`--test-asr`/`--test-tts` 自测模式、Timer 计时报告
> 与 LLM 分项耗时均已于 2026-09-12 精简化中从主代码移除（备份在 `backup_debug_version/`），
> 本文档相关测量方法描述的是优化阶段的历史做法，见 changelog 同日条目。
> 2026-09-29 起，最终采集改用 `scripts/collect_defense_metrics.sh`：不改交付代码，
> 从进程外部测量（stdout 写块时间戳还原分段耗时 + llama-bench 基线与 --ab 开关阶梯 +
> tools/tts_bench 的 TTS RTF + 资源监测 + IME 验证），自动汇总 report.md，
> 见 changelog 2026-09-29 条目。

## 0. 指标体系与测量方法（背这节"怎么测"）

目标硬件与加速资源（引自 changelog 头部，答辩前建议与板上 `/proc/cpuinfo` 核对）：
MilkV Jupiter M1（SpacemiT X60，8 核，2 簇×4 核、每簇独立 L2，16GB RAM，BianbuOS 2.0）；
加速三路：RVV 1.0（`rv64gcv_zvfh`）+ SpacemiT IME1（`xsmtvdotii` i8i4 GEMM）
+ SpacemiT ORT 2.0.2 EP（`libonnxruntime.so` + `libspacemit_ep.so`）。

| 指标 | 定义 | 测量方式 | 工具/位置 |
|------|------|----------|-----------|
| LLM decode 速度（应用级 tok/s） | 生成阶段每 token 平均耗时的倒数 | 生成循环里对 prefill/decode/sample 三段分别计时，用 `--test-llm` 多轮实测；冷/热分开报（首轮含冷 prefill，后面各轮是增量） | src/LLM.cpp generate_response；changelog 08-24；复测: `collect_defense_metrics.sh bench`（tg128 裸值）+ `dialog`（TTFT/整轮生成时长/字每秒，应用级） |
| 裸模型基线（pp/tg） | llama-bench 的 pp512 / tg128，模型×线程数矩阵 | `scripts/bench_llm_board.sh`，参数镜像运行时配置（FA、KV Q8_0、同线程数），CSV 存档于板 | scripts/ + deploy_bench.sh；板上 llama-bench 目录；最终模型复测: `collect_defense_metrics.sh bench [--ab]` |
| prefill 延迟 | 提示词编码耗时（注意标注 token 数） | 分项计时 prefill 段；或按 pp 速率换算；对比时固定 token 数 | 同上 |
| 采样开销 | 每 token 的 sample 段耗时 | 分项计时 sample 段；采样链调整前后各测一轮 | src/LLM.cpp init_sampler 注释 |
| 首响延迟 | 用户说完（VAD 判定静音）→ 首字出声 | 真实对话人工秒表/录像核对；链路拆解 = VAD 静音窗 + ASR 耗时 + prefill + 生成至首句（由分句策略决定）+ TTS 合成首句，各段都有日志计时可以交叉验证 | changelog 08-25；复测: `collect_defense_metrics.sh dialog`（秒表录入 + ASR/TTFT/生成分段自动拆解） |
| ASR RTF | 识别耗时 / 音频时长（<1 才实时） | `--test-asr` 自测模式，固定测试音频（已移除）；现用 `collect_defense_metrics.sh dialog`：stdout 写块时间戳还原每轮 ASR 耗时÷音频时长 | src/ASR.cpp；collect_defense_metrics.sh |
| TTS RTF | 合成耗时 / 合成音频时长 | `--test-tts <text>` 合成多句测速（已移除）；复测用 `tools/tts_bench`（配置与 src/TTS.cpp 完全一致，3 句×3 轮逐句计时），由 `collect_defense_metrics.sh tts` 驱动 | src/TTS.cpp；tools/tts_bench.cpp |
| 资源占用 | 每核 CPU%/频率/温度/RSS/单线程占比 | `monitor_res.sh` 零依赖读 /proc+sysfs 出 CSV → `analyze_res.py` 出报告（关注 GENERATING 期 llm_worker 与 tts_worker 抢核）；dialog 阶段自动挂接 | scripts/ |
| EP 子图耗时 | EP 编译子图逐段耗时 | 环境变量 `SPACEMIT_EP_DEBUG_PROFILE` 导出 profile json | sherpa-onnx session.cc patch |
| IME 生效验证 | 编译产物确实含矩阵扩展指令 | `objdump -d libggml-cpu.so \| grep vmadot`（应大量命中）；`readelf -d` 查 NEEDED 与 RPATH | changelog 08-14；一键复测: `collect_defense_metrics.sh ime` |
| 打断/恢复正确性 | abort 后 KV 状态恢复且不崩 | `--test-llm` 带 `--test-abort`（定时模拟打断，走 rebuild 路径） | src/main.cpp 测试模式 |
| 线程亲和 A/B | 绑定方案对 prefill/decode/RTF 的影响 | **单变量**改 ini，同负载重跑，monitor CSV + 分项计时前后对比 | changelog 08-24 |
| 投机接受率（未来） | 每 verify 轮 accepted / n_draft | 计划在 P2-a 实现中逐轮日志打印，先 dry-run 再决定去留 | changelog P2-a 小节 |

**测量纪律（答辩方法论得分点）**：单变量对照；ini/CLI 一键回退；冷热分开报；
裸 bench 与应用级分开归因（两者 gap 本身就是定位线索）；**反例也存档**
（绑核、logit bias、TTS EP 三大证伪案例都在 changelog）。

**历史对比数字的答法（2026-09-29 决策）**：凡涉及"优化前→后"的问答（Q3.1、Q6.2、
Q6.4 等），故事照 changelog 讲（每步做了什么、为什么），但**数字用复测值**：
开关阶梯用 `collect_defense_metrics.sh bench --ab`（f16+noFA → q8KV → +FA，
同板同模型单变量）；应用级指标用 dialog/report 实测；绑核反例如被追问数字，
改 ini 单变量重跑一轮即可现场补齐。changelog 存档数字只用于内部交叉 sanity check，
不写上 PPT。

---

## 1. 选题与总体设计 ★

- **Q1.1 为什么选 RISC-V 而不是树莓派/Jetson 这类成熟板卡做语音助手？**
  → 要点：想验证国产开源指令集生态；X60 带 RVV 和 IME 专用矩阵单元，是"不用 GPU 也能跑 LLM"的典型低功耗场景。难点不在堆算力，而在算子适配和内存带宽。
- **Q1.2 全链路为什么都跑在端侧本地？云端 API 不香吗？**
  → 要点：主要图隐私、离线可用，延迟也稳定可控。代价是性能只能从这块板子上一点点榨出来，这恰恰是课题的技术含量所在。
- **Q1.3 整条流水线是什么？各阶段用的什么模型？**
  → 要点：`VAD(Silero) → ASR(SenseVoice int8) → LLM(Qwen3-1.7B-Q4_0) → TTS(VITS-icefall-zh-aishell3, 8kHz) → 播放(AEC 打断)`；状态机 IDLE/RECORDING/GENERATING/PLAYBACK（src/main.cpp）。
- **Q1.4 为什么每个环节选这个模型？（ASR/TTS/LLM 各说一句理由）**
  → 要点：SenseVoice 是中文离线识别里精度和速度比较均衡的选择，用的 int8 量化版；Qwen3-1.7B 是 dense 模型，A/B 之后按质量优先定下来的（对比过程和结论见 changelog 08-24/08-30）；VITS aishell3 做中文合成，支持流式输出（kokoro 的 A/B 还挂在遗留清单里）。
- **Q1.5 项目规模多大？代码结构？**
  → 要点：应用层 9 个源文件（main/ASR/LLM/TTS/VAD/AEC/FarEndRef/AudioDevice/Timer）；6 个 submodule（llama.cpp fork、sherpa-onnx fork、whisper.cpp、speexdsp、miniaudio、piper1-gpl）；2 个关键 patch（IME NORM 修复、EP 旋钮透传）。

## 2. 系统架构与数据流 ★★

- **Q2.1 画出 GENERATING 阶段 LLM 与 TTS 的流水线并行关系。**
  → 要点：llm_worker 逐 token 生成，在回调里按句号/逗号分句（首句还有长度截断），通过 pushSentence 交给 tts_worker 并行合成，再进播放队列。LLM 还没说完 TTS 就已经开工，这是首响优化很关键的一环（changelog 08-25）。
- **Q2.2 状态机怎么转移？打断（barge-in）路径详细走一遍。**
  → 要点：PLAYBACK 状态下，mic 进来先走 AEC（回声消除），再进 SileroVAD；一旦检测到人声，就停掉 TTS 和播放，调 llm.requestStop()（abort callback 中断 llama_decode），然后回到 IDLE。
- **Q2.3 为什么 AEC 是打断功能的前置条件？**
  → 要点：光靠能量阈值分不清 TTS 的回声和用户的声音，早期没有 AEC 的版本打断一直不可靠（WebRTC VAD 那条路也验证过走不通，归档在 changelog 08-08）。所以必须拿远端参考信号做回声消除，参考信号由 FarEndRefBuffer 提供，44.1k 到 16k 用线性插值重采样。
- **Q2.4 为什么 AEC 用 SpeexDSP MDF 而不是 WebRTC AEC？**
  → 要点：我们把 speexdsp 的回声消除子集（mdf.c、fftwrap.c、smallft.c 三个文件）vend 进来静态编译，依赖很小；MDF 频域自适应滤波在这个场景下抑制回声够用了。
- **Q2.5 TTS 输出为什么是 8kHz？会不会太糊？**
  → 要点：这是实测调出来的值，不是 bug（changelog 08-11 有记录）。这个采样率下 RTF 和首响延迟都是最好的，语音可懂度也够日常交互用，答辩时可以现场试听。
- **Q2.6 多轮对话的上下文怎么管理？**
  → 要点：用单序列 KV；system prompt 固定在头部；assistant 的回复生成时就写进 KV，不重复喂；快接近 n_ctx 上限时做滑动窗驱逐（seq_rm+seq_add 左移，保持位置连续），如果驱逐不掉就全部清掉冷启动（src/LLM.cpp:148，具体窗口参数以代码为准）。

## 3. LLM 推理与优化（答辩重头戏）★★★

- **Q3.1 LLM 性能优化做了哪几步？每步的贡献怎么量化的？**
  → 要点（按测量方式讲，数字回查 changelog）：①KV Q8_0 + FlashAttention + n_threads_batch=8（08-14 那轮实测）；②采样链重排（sample 分项计时前后对比，08-24）；③线程亲和定型（prefill/decode 分项计时 A/B，08-24）；④模型 A/B 定型（llama-bench 矩阵 + 应用分项，08-24/08-30）。强调：每一步都是在板上实测闭环的，不是估算。
- **Q3.2 讲讲采样链顺序 bug：为什么 top_p 放前面会产生巨大的隐性开销？**
  → 要点：原来的链是 temp→top_p→top_k，top_p 第一步就要对全词表做 softmax 加 partial_sort，每个 token 都来一遍，在弱核上开销能到百毫秒级（是分项计时抓出来的）。重排成 temp→top_k(40)→top_p→penalties→dist 之后，top_p 只处理前 k 个元素。教训：**采样器顺序也是性能旋钮**，而且 llama-bench 不含采样，裸测和应用的差距往往就藏在这种应用层开销里。
- **Q3.3 为什么 LLM 不绑核，TTS 反而绑另一簇？**
  → 要点：X60 是 2 簇×4 核、每簇独立 L2。LLM 绑单簇的话，decode 不受影响（调度器本来就会归簇），但 prefill 的 batch 线程会被挤到一半的核上，prefill 明显变差（量级见 changelog 08-24）；跨簇掩码更糟，decode 变慢，因为线程在两个 L2 之间来回弹跳。最后定下来：LLM 不绑，TTS 绑到另一簇隔离。结论：**亲和性必须按负载实测，不能直接照抄别人的做法**。
- **Q3.4 KV Cache 为什么量化 Q8_0？为什么不上 Q4_0？**
  → 要点：KV 带宽是 decode 的瓶颈之一，Q8_0 能把访存量减半，精度风险又低；Q4_0 有精度风险（风险表里明确没启用，留着以后做 A/B）。
- **Q3.5 FlashAttention 在 CPU 上有意义吗？**
  → 要点：有。它减少了注意力中间矩阵的访存，这个融合的思路在 CPU 上也成立，和 KV 量化配合着用；效果并进 08-14 那轮实测里了。
- **Q3.6 Qwen3 思考模式泄漏怎么彻底解决的？为什么 logit bias 失败？**
  → 要点：试了三次才解决。第一次在 system prompt 里下禁令，模型遵守得不好；第二次用 logit bias，低温塌缩成单候选时会被 dist 的单候选快速路径绕过，**等于从来没生效**，强行启用后模型直接输出 EOG 放弃作答；最后正解是走官方 chat template 机制，在 `assistant\n` 后面预填空的 think 块，模型就认为思考已经完成了。附带一个坑：判断模板支不支持，要看 tokenize 出来是不是单 token，不能用 vocab_is_control（Qwen 系的这些标记标的是 USER_DEFINED）。
- **Q3.7 0.8B 换 1.7B 的 A/B 怎么做的？hybrid 架构为什么 prefill 慢？**
  → 要点：用了 llama-bench 矩阵（模型×pp/tg×线程）加应用级分项计时两组证据。hybrid 的 recurrent/SSM 层小算子多、同步屏障频繁，batch 吞吐受影响，但 decode 反而略快；最终按质量优先定型 dense（完整矩阵和结论见 changelog 08-24 的 CSV 以及 08-30 的决策记录）。
- **Q3.8 hybrid 模型打断后为什么必须整个重建 context？**
  → 要点：SSM 的循环状态没法用 seq_rm 做部分回滚，一触发就断言崩溃；所以打断路径上 kv_dirty 之后只能 rebuild_context 整个重建（src/LLM.cpp:186）。dense 模型没有这个问题，这也是换 dense 一个顺带的收益。
- **Q3.9 n_predict 上限和 `<|im_start|>` stop 是治什么的？**
  → 要点：都是治超长输出的：硬上限兜底，模型开新 turn 时又能自然终止，避免它自问自答。
- **Q3.10 采样链里为什么要 penalties？**
  → 要点：主要抑制小模型重复循环。这条采样链是有状态的长生命周期对象，跨 token、跨轮次复用，以后做投机解码改造时，必须按 accept 的顺序喂入（见 Q7.2）。

## 4. ASR / VAD / TTS 细节 ★★

- **Q4.1 ASR 为什么走 cpu 不走 SpacemiT EP？**
  → 要点：SenseVoice int8 的 u8 量化权重 EP 不支持（报错 `weight dtype u8 not implemented`）；用 DISABLE_OP_TYPE_FILTER 把 MatMul/DequantizeLinear 过滤掉也不行；只能回退 cpu，RTF 用 `--test-asr` 来量化。恢复条件是权重不是 u8，或者 EP 升级支持了（低优先级遗留项）。
- **Q4.2 TTS 走 EP 的失败过程能讲成"排除法"的故事吗？**
  → 要点：第一轮报 Transpose invalid perm，用 DISABLE_OP_TYPE_FILTER 绕过；第二轮又暴露 Mul→Reshape→Gather 一连串 "kernel not found"（分区器认领了根本没实现的节点）；最后结论是"打地鼠没完没了"，VITS 和 EP 不兼容，定型 cpu（changelog 08-25）。方法论：**每一步都有环境变量级的实验证据，不是猜的**。
- **Q4.3 VAD 为什么能用 EP？它和 ASR/TTS 命运不同的原因？**
  → 要点：VAD 模型小、算子简单，EP 能全覆盖；IDLE 检测实测正常，还在做长时间 A/B 观察（方法就是 provider 一键切换，再拿真实会话对比）。
- **Q4.4 EP 出异常会拖死进程吗？防护怎么做的？**
  → 要点：Ort::Exception 穿过 sherpa-onnx 的 C API 时曾经直接 terminate（08-14 实锤过）；所以现在 TTS 的 synthesize/load_model、VAD 的 acceptWaveform 全用 try/catch 包起来，load_model 阶段失败会自动回退到 cpu provider。
- **Q4.5 首句提前切分为什么需要？阈值怎么定？**
  → 要点：主要覆盖"首句很长、整句不带逗号"这种最差情况；ini 里 `[tts] first_sentence_len` 可调，设 0 关闭。合理取值是 ASR+prefill+TTS 耗时和句意完整性的折中，靠首响实测一轮轮迭代出来的（changelog 08-25）。
- **Q4.6 system prompt 精简的依据是什么？**
  → 要点：模板级的 think 预填（Q3.6）已经从机制上把思考关掉了，所以"禁止思考"这类指令就多余了，可以删；效果用首轮 prefill 的分项计时验证过（对比数据见 changelog 08-25）。

## 5. RISC-V 工程与交叉编译 ★★

- **Q5.1 交叉编译工具链怎么组织的？**
  → 要点：toolchain-riscv.cmake 是个 dispatcher，按 `-DBOARD=` 找 boards/*.cmake；spacemit_x60.cmake 定 march/abi、sysroot 和板级开关（IME/ORT/RVV/ZFH/ZICBOP/ZIHINTPAUSE）；ggml-cpu 再单独叠加 `_xsmtvdotii` 这个私有扩展。
- **Q5.2 怎么验证 IME 加速真的编进去了？**
  → 要点：`objdump -d libggml-cpu.so | grep vmadot` 大量命中，再用 `readelf -d` 查 NEEDED（libspacemit_ep）和 RPATH；答辩可以现场演示。
- **Q5.3 BUILD_SHARED_LIBS 为什么强制 ON？带来什么代价？**
  → 要点：SpacemiT ORT 只发 .so，必须动态链接；代价就是 LTO 这类全程序优化跨 .so 失效（这也是复审时删掉 LTO 的直接原因）。
- **Q5.4 两个 patch 分别解决什么问题？**
  → 要点：①llama.cpp 的 IME patch：rvv_impl 里 NORM 忽略了 gamma/beta 权重，导致输出损坏，所以把 NORM/RMS_NORM 从 supports_op 摘掉，回退 CPU；②sherpa-onnx 的 patch：在 session.cc 把 5 个 SPACEMIT_EP_* 环境变量透传进 provider options。教训：**厂商 fork 的"加速"也可能有正确性的坑，要逐算子验证**。
- **Q5.5 submodule 的 patch 怎么管理？别人 clone 后怎么复现？**
  → 要点：父仓库 push 不会带上 submodule 工作树里的改动，所以 patch 单独存在 patches/*.patch，别人 clone 之后用 `git apply` 恢复。
- **Q5.6 板上没有 perf，怎么做的性能观测？**
  → 要点：自己搭了一套：给线程命名（llm_worker/tts_worker/ma_*），用 monitor_res.sh 零依赖读 /proc 和 sysfs 出 CSV，再让 analyze_res.py 出报告；EP 那边用 SPACEMIT_EP_DEBUG_PROFILE 导 json。内核没有 IME 的 PMU 驱动，硬件计数器这条路线直接排除（这也是复审时简化 P1-b 的依据）。
- **Q5.7 x86 上能跑吗？跨平台怎么处理？**
  → 要点：x86 能跑。有 build_x86.sh，provider 默认 cpu，没有 IME 路径；同一套代码靠 ini/CLI 切换，boards/generic_*.ini 兜底低配板（配小模型）。

## 6. 性能评测方法论 ★★

- **Q6.1 你的性能数字可信吗？怎么测的？**
  → 要点：三个工具互证：应用内分项计时（prefill/decode/sample 分开，`--test-llm` 多轮冷/热跑）、llama-bench 矩阵（参数镜像运行时配置，CSV 存档）、monitor_res.sh 从资源侧交叉验证。测量口径全部见本文档第 0 节的表格。
- **Q6.2 首响延迟的预算怎么拆、怎么验证？**
  → 要点：按链路分段拆模型：VAD 静音窗、ASR、prefill、生成到首句、TTS 合成。每一段都有独立的日志计时，加起来和端到端人工计时交叉验证；每个优化动作也逐一映射到对应分段（分句策略→生成到首句，prompt 精简→prefill，流水线并行→段间重叠）。
- **Q6.3 A/B 实验的纪律是什么？**
  → 要点：单变量对照、ini/CLI 一键回退、前后数据都存档（CSV/日志），反例也要记录——绑核、logit bias、TTS EP 这三个"证伪"案例都留了档。
- **Q6.4 裸模型 bench 和应用内性能为什么会有 gap？这个 gap 怎么定位的？**
  → 要点：bench 里不含采样链、打断重建、调度交互这些应用层开销；给生成循环加上分项计时后，就能逐段归因（采样链的开销就是这么抓出来的）。**裸模型 bench 不等于应用性能**，这是本课题最重要的方法论输出之一。

## 7. 展望与追问（老师最爱问）★★★

- **Q7.1 下一步最大的优化是什么？为什么还没做？**
  → 要点：投机解码（P2-a）。用小 drafter 加大 verifier，单 batch 验证，把串行的每 token 延迟摊薄，正好针对 X60"IME 吞吐高、串行慢"这个瓶颈。方案已经细化到改动点级别（changelog P2-a 小节），收益预期以 drafter 接受率的实测为准。暂缓是因为本轮周期要聚焦模型定型和首响达标。
- **Q7.2 投机解码的具体实现路线？有什么坑？**
  → 要点：llama.h 没有 C API 的投机接口，common_speculative_* 又要开 LLAMA_BUILD_COMMON、会拖进来一堆东西，所以打算手写 draft-verify（树里的 examples/speculative-simple 可以当模板）。坑：verify 需要独立的 greedy 链（现在的链不是 greedy）；penalties 状态必须按 accept 顺序喂；拒绝时要对 seq_rm 做尾部回滚（dense 没问题，hybrid 会炸）；tokenizer 一致性要上板先验证。
- **Q7.3 为什么不用 n-gram 投机解码？省一个 drafter 模型。**
  → 要点：n-gram 这条路同样卡在没有 C API；而且对话上下文短的时候接受率不稳定。小 drafter 跟目标模型同源，分布更贴近，更好控制（接受率以 dry-run 实测为准）。
- **Q7.4 ASR 还能更快吗？**
  → 要点：有个短平快的：asr threads A/B。ASR 阶段 LLM 空闲、全核可用，改个 ini 一轮就能测，RTF 用 `--test-asr` 量化。另外可以换 streaming 模型，边录边识别，把整段 ASR 耗时隐藏掉（models/ 里已经有流式 zipformer），代价是识别质量。EP 那条路得看厂商（u8 权重支持）。
- **Q7.5 TTS 换 kokoro 值得吗？**
  → 要点：这是遗留的 A/B 项。kokoro 音质口碑好，但模型更大，得用 `--test-tts` 的 RTF 加真实首响实测来权衡。
- **Q7.6 march/mtune 还有多少空间？为什么留着？LTO/PGO 为什么删了？**
  → 要点：march 追加位操作扩展、加 mtune，就是两行改动，低风险、长尾收益，留作低成本项。LTO/PGO/RVV-FFT 复审时删掉的理由：LTO 跨 .so 无效；PGO 要逐个 .so 插桩，而且收益取决于负载够不够有代表性；RVV-FFT 是 AEC 不是瓶颈。**敢于删项也是工程决策能力**。
- **Q7.7 这个系统能商品化吗？差距在哪？**
  → 要点：离商品化还有差距。首响和商品级的交互体验还有距离（这是算力代差，不是纯工程能完全弥补的），另外还有说话人无关的远场降噪、唤醒词、多轮个性化这些没做。但工程方法论是能迁移的：A/B 纪律、观测体系、正确性验证这些。
- **Q7.8 如果给你 GPU 板卡，架构会怎么变？**
  → 要点：GPU 批量吞吐高，串行瓶颈就缓解了，投机解码的优先级会下降；EP 换成 CUDA/TensorRT；ASR/TTS 可以上更大的模型；流水线并行结构本身不变——**架构设计是硬件无关的**。
- **Q7.9 项目里最难的三个技术点？**
  → 参考：①SpacemiT IME 的正确性排雷（NORM 忽略 gamma/beta 这个坑，逐算子定位到 patch 厂商 fork）；②裸 bench 和应用性能 gap 的归因（自己建了分项计时才破的案）；③思考模式三连败之后找到模板级正解。每个都能展开讲五分钟。
- **Q7.10 你个人写了多少代码？分工？**
  → 据实回答；可以强调：submodule 的 patch、LLM 生成循环改造、AEC/打断链路、观测脚本，都是自己亲手定位加实测闭环的。

## 8. 与集成电路专业的关系（核心定位题，必背）★★★

> 这一节回答两件事：项目里哪些部分是"集成电路的"；沿着它能往哪些芯片方向深入。
> 定位策略：**别把自己定位成"写了个语音应用的软件作者"，而是"把 LLM 装进一颗真实
> SoC 的软硬件协同工程师"**——应用只是试验载体（workload）。

### Q8.1 一句话定位

上层语音应用只是 workload，项目的技术内核是**面向专用硬件的软硬件协同优化**
（DSA，Domain-Specific Architecture，领域专用架构时代的核心工程问题）：
把 LLM 推理放进一块非 GPU 的 RISC-V SoC，围绕它的**计算单元**（IME 矩阵扩展，
i8 激活×i4 权重这条数据通路）、**ISA**（RVV 1.0 / zvfh / 厂商自定义的 xsmtvdotii）、
**存储层次**（2 簇独立 L2 的局部性）、**数据通路宽度**（Q4/Q8/int8 量化）来做
映射、测量和排障。

### Q8.2 项目内容 ↔ IC 知识点映射（答辩主力表）

| 项目里做的事 | 背后的体系结构/IC 知识 | 答辩可展开点 |
|---|---|---|
| IME 矩阵扩展调用（xsmtvdotii 指令，i8×i4 GEMM） | 核内矩阵单元/指令级加速扩展（思路类比 Intel AMX；内部微架构未公开，**只类比、不说死**）；低位宽 MAC：面积/功耗/带宽三赢 | 为什么是 i8i4：用字长换能效；和 GPU 那种通用吞吐型正好对照 |
| xsmtvdotii 自定义指令 | **ISA 扩展设计**：操作码空间、软硬件全链路（编译器/binutils/内核都要跟上） | RISC-V 开放生态允许厂商加私有扩展——本项目能碰到底层的根本原因 |
| RVV 1.0 + zvfh 向量化 | 向量处理机（SIMD）、向量寄存器与动态长度（vsetvl）、半精度数据类型 | RVV 动态向量长度 vs x86 AVX 定长宽度的设计哲学差异 |
| 权重/KV 量化（Q4_0/Q8_0/int8） | **定点数据通路设计**：字长-精度-功耗折中，数字 IC 设计经典课目；IME 的 i8i4 要求量化格式匹配硬件数据通路 | 量化不是算法技巧，是"为硅的数据通路选字长" |
| KV Q8_0 + FlashAttention | 存储层次利用：削减片内外访存量；roofline 模型——decode 每生成一个 token 都要流过全部权重，算术强度低→**带宽受限**而非算力受限 | 用 roofline 讲清"为什么这块板子慢在哪"，非常 IC |
| 2 簇×4 核独立 L2 绑核实验 | cache 局部性/一致性、片上互连、类 NUMA-on-chip 效应 | 跨簇 L2 弹跳惩罚是我们**实测**出来的存储层次行为，不是背书 |
| 投机解码（规划中） | 算法层对抗内存墙：batch 验证摊薄每次权重读取=提升算术强度 | 内存墙正是存算一体架构的动机（衔接 Q8.4） |
| IME NORM 算子 bug patch | **post-silicon debug / errata 软件规避**：硅后发现问题→逐算子定位→软件摘除回退，类比 CPU 勘误+微码绕过 | 这是全项目最"芯片"的经历，务必会讲（证据：patches/llama-cpp-spacemit-ime.patch） |
| EP 算子分区与兼容性（打地鼠） | 软硬件划分（HW/SW partitioning）：计算图切分哪些子图卸载到加速后端；"kernel not found"=硬件功能覆盖度边界 | 加速器不只是"快"，还要"覆盖"——功能边界与性能同等重要 |
| PMU/perf 缺失与自建观测 | 硬件性能计数器是微架构观测基础设施，需要芯片设计阶段就埋好；板上 IME 无 PMU 驱动→只能软件侧替代 | 我们自建 /proc+sysfs 观测体系是被"硬件可观测性不足"逼出来的 |
| AEC 的 FFT 与 MDF 自适应滤波 | DSP 硬件经典内容：FFT 运算架构、LMS 类自适应滤波器的定点实现 | 信号处理课的直接落点；未来做 DSP/通信芯片的接口 |
| 交叉编译 march/mtune | 编译器-硅片接口：一行 flag 决定能否用到芯片的扩展单元 | 工具链是软件与硅之间最薄的一层 |

### Q8.3 尖锐追问："你是 IC 专业的，为什么做偏软件的项目？"

话术骨架（三句，背熟）：
1. 项目重心不在应用层，而在**硬件加速和体系结构适配**：让模型匹配 IME 的数据通路（量化格式）、把 RVV/自定义指令用起来（工具链）、服从存储层次（线程拓扑实测）。每个优化决策依据的都是微架构特性，不是纯软件技巧；
2. 反过来，**只有把真实 workload 跑上硅，才会暴露出教科书之外的问题**：IME 算子的正确性坑、簇间 L2 弹跳、decode 带宽受限。这些经历让"看得懂硅"有了实感——知道性能数字背后的电路级原因；
3. 行业趋势（DSA/AI 加速器）最缺**同时懂 workload 和微架构的人**：芯片设计师要懂模型怎么用硬件，本课题正好是一次从算法到硅的全栈演练。

### Q8.4 未来深入路径（按与本项目的衔接度排序）

| 方向 | 入门路径 | 与本项目的衔接 |
|---|---|---|
| RISC-V 处理器/加速器设计 | 读开源核源码：Rocket → BOOM → 香山 XiangShan；Chisel/SystemVerilog；尝试给开源核加一个向量/矩阵单元 | 本项目是"用扩展"，下一步是"造扩展"；国产 RISC-V 生态（进迭时空 SpacemiT/赛昉/平头哥玄铁）正是用人热点 |
| AI 加速器（NPU）架构 | 读 TPU 论文（Jouppi et al., ISCA 2017）；架构评估工具 ScaleSim / Timeloop | IME 的 i8i4 数据通路与算子覆盖问题，就是 NPU 架构设计的正反面案例 |
| 存算一体（CIM/PIM） | 读综述 + 跟踪产业（Mythic、知存、后摩等） | 本项目反复撞上的内存墙（decode 带宽受限）正是 CIM 的动机，答辩可主动提，显得有视野 |
| AI 编译器 | MLIR / TVM：算子到加速器的映射、图切分与调度 | EP 的 SpineSubgraph 子图分区，就是最朴素的 HW/SW 划分实例 |
| 芯片验证 | SystemVerilog / UVM；覆盖率驱动思维 | 逐算子验证 IME、抓出 NORM bug 的经历≈一次迷你的 post-silicon 验证 |
| FPGA 原型 | 用 FPGA 实现量化 GEMM/向量单元，接上本项目的量化模型 | 低成本拿到"自己造加速器跑 LLM"的完整闭环，毕设/竞赛可行 |

### Q8.5 联动常识题（防被芯片背景老师顺手考）

- **"IME 和 GPU 的差别？"** → 专用 vs 通用。IME 面向低精度矩阵算子，功能覆盖窄但能效高；GPU 是通用 SIMT 吞吐型。EP 算子不兼容这个现象，其实就是"专用"的另一面。
- **"存算一体听说过吗？"** → 用内存墙叙事答：每 token 流过全部权重→带宽受限→把 MAC 搬进存储阵列。
- **"RISC-V 为什么适合做加速器研究？"** → 开放 ISA、可加自定义扩展（本项目 xsmtvdotii 是活例）、无授权壁垒、开源核生态完整。
- **"你的项目里如果下一颗芯片，你会改什么？"** → 开放题，可答：给加速器配 PMU（可观测性）、扩大算子覆盖（NORM/Transpose 类）、加近存通路缓解权重流带宽——展示架构师思维。

## 9. PPT / 技术文档素材映射

| 章节 | 建议内容 | 素材来源 |
|------|----------|----------|
| 封面/背景 | 选题动机（Q1.1-1.2）+ **专业定位一句话**（Q8.1：DSA 软硬件协同） | README |
| 专业结合点 | IC 知识映射表精选 4-6 行（Q8.2）——**IC 专业答辩的立足之本，建议单独一页** | 本文档第 8 节 |
| 系统架构 | 流水线图 + 状态机图（Q1.3, Q2.1-2.2） | docs/architecture.md, src/main.cpp |
| 硬件平台 | X60 框图：2 簇×4 核/L2/IME/RVV 三路加速（第 0 节） | changelog 头部 |
| 指标体系 | 指标×测量方法表（第 0 节），体现评测严谨性 | 本文档 |
| 优化主线 | 各阶段优化阶梯/对比图——**数字全部来自 collect_defense_metrics.sh 复测**（最终配置实测 + bench --ab 开关阶梯），标注测量口径（Q3.1, Q6.2） | defense_metrics/<ts>/report.md |
| 踩坑案例 | 采样链顺序 / 绑核反例 / EP 打地鼠 / think 三连败（Q3.2/3.3/4.2/3.6）——故事按 changelog 讲，数字用单变量复测补齐 | changelog 各日期 |
| 工程体系 | patch 管理 / monitor 体系 / bench 工具包 / A/B 纪律（Q5.4-5.6, Q6.3） | patches/, scripts/ |
| 展望 | 投机解码方案图（draft-verify 时序）（Q7.1-7.2） | changelog P2-a 小节 |
| 备查附录 | 指标测量方法表（第 0 节）+ 复测原始 CSV（dialog_timing/bench_baseline/tts_rtf） | 本文档 + defense_metrics/<ts>/ |

**答辩演示建议**：现场跑 `--test-llm`（分项计时直出）+ 演示打断；备 `objdump | grep vmadot` 截图防现场翻车。
# 已应用优化手段清单

> 日期：2026-09-03
> 目标硬件：MilkV Jupiter M1 (SpacemiT X60, 8 核 @ 1.6 GHz, 16 GB RAM, BianbuOS 2.0)
> 本文只记录**当前代码与配置中已生效的优化方法**，不记录效果数据（效果见 `docs/changelog.md`）。
> 与 changelog 顶部的"硬件优化路线图"互补：路线图跟踪待办与暂缓项，本文沉淀已落地项。

## 1. 编译与 ISA 层

- **RVV 1.0 向量化**：`-march=rv64gcv_zvfh`，ggml 开启 `GGML_RVV` + `GGML_RV_ZFH`（半精度向量）。
- **辅助扩展**：`GGML_RV_ZICBOP`（缓存预取）+ `GGML_RV_ZIHINTPAUSE`（自旋让核）。
- **SpacemiT IME1 矩阵加速**：ggml-cpu 单独追加私有扩展 `_xsmtvdotii`（`-march=rv64gc_zfh_v_zvfh_zicbop_zihintpause_xsmtvdotii`），生成 `vmadot` i8i4 GEMM 内核。
- **交叉编译时禁用原生检测**：`GGML_NATIVE=OFF`，避免探测到开发机的 x86 特性。
- **关闭无关后端**：RISC-V 下 BLAS/CUDA/Metal/Vulkan/SYCL/RPC/CURL 全部 OFF，只保留 CPU+IME 路径。

## 2. 推理后端层（SpacemiT ORT EP）

- **EP provider 可配置**：ASR/VAD/TTS 三处 provider 经 CLI/ini 暴露（`--asr-provider` 等），RISC-V 默认 spacemit、可一键回退 cpu。
- **当前生效状态**：仅 **VAD 走 spacemit EP**；ASR（u8 权重不支持）与 TTS（VITS 算子不兼容）已回退 cpu。
- **EP 旋钮环境变量透传**：`SPACEMIT_EP_DUMP_SUBGRAPHS` / `SPACEMIT_EP_DEBUG_PROFILE` / `SPACEMIT_EP_DISABLE_OP_*_FILTER` / `SPACEMIT_EP_DISABLE_FLOAT16_EPILOGUE` 经 sherpa-onnx session.cc 透传，支持子图 dump 与逐算子 profile。
- **EP 异常防护**：TTS session 创建与合成、VAD 推理均包 try/catch，EP 抛 `Ort::Exception` 不再 terminate 进程；TTS 支持 session 创建失败后自动回退 cpu。

## 3. LLM 推理层

- **KV Cache 量化**：`type_k=Q8_0` / `type_v=Q8_0`（load_model 与 rebuild_context 同步覆盖）。
- **Flash Attention**：`flash_attn_type=ENABLED`。
- **prefill/decode 线程解耦**：`n_threads_batch=8`（prefill 吃满 8 核），decode 保持 4 线程。
- **量化格式约束（选型纪律）**：LLM 权重必须停留在 Q4_0/Q4_1，否则掉出 IME 内核路径。
- **采样链顺序重排**：`temp → top_k(40) → top_p → penalties → dist`，使 top_p 只作用于 top_k 裁剪后的 40 个候选，避免对 248K 词表全集做 softmax + 排序。
- **KV 滑动窗口**：上下文超限时逐出中段 token、保留 system prompt 与最近窗口（`sliding_window_evict`）。
- **模板级 think 预填**：复用 Qwen3 chat template 的 `enable_thinking=false` 机制，在 assistant 起始 token 后预填空 `<think>\n\n</think>\n\n` 块，跳过思维链生成；启用判定基于 tokenize 结果（`<think>`/`</think>` 各恰好 1 token）。
- **输出长度治理**：`n_predict` 硬上限（默认 200）+ `<|im_start|>` 作为额外 stop 序列。
- **prompt 精简**：system prompt 压缩（删除被 think 预填取代的指令）+ 删除 user turn 冗余后缀，降低每轮 prefill token 量。
- **生成循环分项计时**：prefill/decode/sample 分开计时，用于定位应用层瓶颈。

## 4. 模型选型层

- **LLM**：Qwen3-1.7B-Q4_0（dense 架构，经 A/B 定型，质量优先）。
- **ASR**：SenseVoice int8 离线批式识别（cpu provider）。
- **TTS**：vits-icefall-zh-aishell3（cpu provider），`max_num_sentences = 1` 最小延迟配置。
- **VAD**：Silero VAD 全局替换 WebRTC VAD（spacemit EP provider）。

## 5. 系统与调度层

- **线程亲和**（`include/ThreadAffinity.hpp`）：ini/CLI 可调可关。
  - LLM 不绑核（绑簇会毁掉 8 线程 prefill；跨簇掩码被禁止）。
  - TTS 绑核 4-7（簇 1），ORT 线程池经 `ScopedAffinity` 守卫 init 继承掩码，与 LLM 隔离。
  - ggml/OpenMP 计算线程由 llm_worker 派生并继承其亲和掩码。
- **线程命名**：`llm_worker` / `tts_worker` / `ma_capture` / `ma_play`，便于 `/proc` 级观测。

## 6. 流水线与延迟层

- **LLM 流式生成 + TTS 流水线并行**：LLM 逐 token 回调，凑够一句即推给 tts_worker 合成播放，不等整段生成完。
- **分句策略**：逗号（，,）也作为切分点（≥2 码点防碎句）；首句无标点时满 N 码点（默认 8）即提前切分，覆盖"长首句无标点"最差情形。
- **VAD 能量预过滤 + 噪声底自适应**。
- **ASR 防抖**：IDLE 滑动窗 + trimSilence 防逐轮变慢；drain() 5s 超时防无限循环。
- **TTS 调试 WAV 开关化**：默认关闭逐样本写盘，开启时整段缓冲单次写入（ini `[tts] debug_wav`）。

## 7. 音频链路层（全双工打断）

- **SpeexDSP AEC**：vendored 精简子集（`mdf.c` + `fftwrap.c` + `smallft.c`），MDF 算法回声消除。
- **FarEndRefBuffer**：TTS 输出分流一份作为远端参考，线性插值重采样到 16kHz 喂给 AEC。
- **单 SileroVAD 实例复用**：IDLE 做语音检测，PLAYBACK 前 reset() 转做打断检测（AEC 消回声后再判 VAD，6 帧确认触发打断）。
- **TTS 播放采样率 8kHz**：实测优化值（电话级带宽降低播放与 AEC 负载）。

## 8. 可观测性与实验工具链

- **资源监测**：`scripts/monitor_res.sh`（板上零依赖读 /proc+sysfs，输出负载/RSS/每核 CPU/频率/温度/线程 CPU% 时序 CSV）+ `scripts/analyze_res.py`（开发机出报告：饱和窗口、降频占比等）。
- **对比实验**：`scripts/run_experiments.sh` 按实验矩阵 TSV 批量跑 `--test-llm/--test-asr/--test-tts` 自测模式，输出聚合 CSV（25 列含 tok/s、RTF、首 token 延迟估算、RSS/温度峰值），支持重复取均值。
- **板上 LLM 基准**：`scripts/deploy_bench.sh` + `scripts/bench_llm_board.sh`，同 IME1 标志独立交叉构建 llama-bench。
- **模块自测模式**：`--test-llm` / `--test-asr` / `--test-tts`，与 provider/线程开关配合做单项 A/B。
- **备份纪律**：submodule 内部改动（sherpa-onnx EP 旋钮、llama.cpp IME 内核）另存 `patches/*.patch`；板上部署保留旧二进制备份。

## 附：未执行项索引（详见 changelog 2026-09-03 收尾决策）

**保留的可选项（低成本，零架构变化）**：P3-a march/mtune 微调、ASR threads 4→8 A/B、THP 大页 A/B。
**被动观察**：VAD spacemit 长时间观察、llama.cpp 上游定期 re-pin。
**已否决（2026-09-03）**：投机解码（P2-a）、ASR EP 重量化、P1-b 基线专项、kokoro TTS A/B、上下文参数配置化、音频热路径去堆分配、状态机重构、轮询改事件驱动、场景微调/蒸馏。
**更早评估后删除/否决**：LTO、PGO、AEC RVV-FFT（2026-08-30）、spine_llm_engine 引擎替换（P2-b）。

# 答辩指标采集教程

> 目标读者：答辩前的项目成员（你自己）。
> 目标：**PPT 上出现的每一个性能数字，都是你在这块板上亲手跑出来的，且能现场复现。**
>
> 口径决策（2026-09-29）：changelog 里的优化期数字是早期 AI 会话测的，未经亲自复现，
> 一律不引用（仅内部备查）。本教程的全部数字来自 `scripts/collect_defense_metrics.sh`
> 在**最终交付二进制、最终配置**上的复测。

## 0. 工具链一览

```
collect_defense_metrics.sh（采集编排，板上运行）
├── env     环境快照        → env_snapshot.txt, config_snapshot.ini
├── ime     IME 验证        → ime_check.txt（PASS/FAIL，截图素材）
├── bench   llama-bench     → bench_baseline.csv（--ab 时含开关阶梯）
├── tts     tts_bench       → tts_rtf.csv（tools/tts_bench，配置同 src/TTS.cpp）
├── dialog  真实对话计时     → dialog_timing.csv, res_*.csv, first_response_manual.csv
└── report  自动汇总        → report.md, summary.csv ← 答辩数据底稿
```

| 指标 | 来自哪个阶段 | 测量口径 |
|------|-------------|----------|
| 裸模型 pp512/tg128（tok/s） | bench | llama-bench，KV Q8_0+FA，线程 4/8 |
| 优化开关阶梯（"优化前→后"） | bench `--ab` | f16+noFA → q8KV → q8KV+FA，同板同模型单变量 |
| TTS RTF | tts | 合成耗时/音频时长，3 句×3 轮 |
| ASR RTF（每轮真实语音） | dialog | 识别耗时/音频时长（stdout 写块时间戳还原） |
| TTFT（≈prefill+首个 decode+sample） | dialog | `[AI]:` 写块 → 首 token 写块 |
| 应用级生成速度（字/s） | dialog | 回复 UTF-8 字数 / 整轮生成时长 |
| 首响延迟 | dialog | **人工秒表**：说完 → 首字出声（defense-qa §0 口径） |
| 资源占用（CPU/RSS/温度/线程） | dialog（自动挂 monitor_res.sh） | /proc+sysfs 采样 |
| IME 生效验证 | ime | objdump vmadot 计数 + readelf NEEDED/RPATH |

## 1. 一次性准备（开发机侧）

### 1.1 交叉编译 tts_bench

`tts_bench` 是诊断工具（`EXCLUDE_FROM_ALL`，不随默认构建），需显式构建：

```bash
# 交叉编译环境已配好（build_riscv/ 存在）的情况下：
cmake --build build_riscv --target tts_bench -j8
# 产物：build_riscv/tts_bench
```

如果 `build_riscv/` 还没配置过，先按 [cross-compile-guide.md](cross-compile-guide.md)
跑一次 `./scripts/build_riscv.sh`（会同时产出 voice_bot 与依赖库）。

### 1.2 准备 llama-bench

板上 `/root/llama-bench/` 如果还在（优化期部署过），直接用；没有则按
`scripts/deploy_bench.sh` 头部说明重新部署（产物需与主构建同源：
同 toolchain、同 RVV/IME 标志）。

### 1.3 部署到板

假设板子 `root@100.87.167.22`，板上 voice_bot 在 `/root/voice_bot/`：

```bash
scp build_riscv/tts_bench \
    scripts/collect_defense_metrics.sh \
    scripts/monitor_res.sh \
    scripts/analyze_res.py \
    root@100.87.167.22:/root/voice_bot/
```

依赖检查（板上）：`script`（util-linux，BianbuOS 自带）或 `python3` 至少其一；
`objdump`/`readelf`（binutils）用于 ime 阶段，缺失时该阶段会自动 SKIP 并注明。

## 2. 快速上手

板上执行：

```bash
ssh root@100.87.167.22
cd /root/voice_bot
bash collect_defense_metrics.sh all --ab -b ./voice_bot -i config/default.ini
```

> `-b`/`-i` 不写也行，脚本会自动搜索 `./voice_bot` 与 `./config/default.ini`，
> 显式写出是为了让 `command.txt` 里的复现命令无歧义。

预计耗时（X60 参考）：

| 阶段 | 耗时 | 说明 |
|------|------|------|
| env + ime | <1 分钟 | 纯信息采集 |
| bench（含 --ab） | 5-10 分钟 | 3 组预设 × (pp512+tg128) × 2 线程档 |
| tts | 1-2 分钟 | 9 句合成 |
| dialog | 5-10 分钟 | **需要你在场对话**（见 §3.5） |
| report | <10 秒 | 自动汇总 |

结束后把产物拉回开发机：

```bash
# 开发机侧
scp -r root@100.87.167.22:/root/voice_bot/defense_metrics ./defense_metrics
```

`defense_metrics/<时间戳>/report.md` 就是答辩数据底稿。

## 3. 分阶段详解与判读要点

各阶段可单独跑：`bash collect_defense_metrics.sh <阶段> -o <已有目录>`，
产物汇入同一目录，最后 `report` 统一汇总。中断了重跑单个阶段即可，不用全部重来。

### 3.1 env — 环境快照

判读要点：
- `ISA 核对` 两行应都是 ✅（RVV、xsmtvdotii）。cpuinfo 不暴露自定义扩展时
  第二行会提示"以 objdump 为准"，去 ime 阶段看 vmadot 计数即可；
- 频率/调频确认 governor=performance（或至少不是 powersave 限频）；
- 模型文件三行不应有 ⚠️ 不存在；
- **二进制 sha256 会进报告**——它是"测的就是交付版"的证据。重新部署过
  voice_bot 后务必重跑 env，否则 sha 与 ime/bench 产物对不上。

### 3.2 ime — IME 生效验证

判读要点：`VERDICT: PASS` 且 vmadot 命中数为几百量级。
**答辩材料**：把 `ime_check.txt` 整段截图放备查页（Q5.2 的现场演示就是它）。

### 3.3 bench — 裸模型基线（含 --ab 阶梯）

产出 `bench_baseline.csv`，首列 `preset`：

| preset | 含义 | 答辩用途 |
|--------|------|----------|
| `f16+noFA(近似优化前)` | KV 不量化、不开 FlashAttention | 阶梯起点（"优化前"的诚实近似，标注清楚是复测近似） |
| `q8KV+noFA` | 只加 KV Q8_0 | KV 量化的独立贡献 |
| `q8KV+FA(最终配置)` | 当前线上配置 | 阶梯终点 = 交付数字 |

判读要点：tg128 是 decode 速度（用户感知到的"打字速度"），pp512 是 prefill
吞吐（影响首响）。引用时写成 `tg128@8t = X tok/s（llama-bench，Q8_0+FA）`。

### 3.4 tts — TTS RTF

产出 `tts_rtf.csv`（逐句原始值）。判读要点：RTF < 1 即快于实时；
短句（"你好。"）的 RTF 单独看——它在首响关键路径上（Q4.5 的首句提前切分）。

### 3.5 dialog — 真实对话分段计时（重点，需要在场）

流程：
1. 脚本自动用 `script -T`（或 python3 兜底）启动 voice_bot，并后台挂
   `monitor_res.sh` 采资源；
2. **你进行 3-5 轮真实对话**，建议覆盖：短问（"你好"）、中问（"介绍一下
   中山大学"）、长问（需要多句回答的问题）。**同时用秒表/录像测首响**：
   从"说完最后一个字"到"音箱出第一个字"，每轮记一个数；
3. 按 ESC 退出，脚本自动解析出 `dialog_timing.csv`：

| 列 | 含义 |
|----|------|
| `audio_s` / `asr_s` / `asr_rtf` | 该轮音频时长 / ASR 耗时 / RTF |
| `asr_to_ai_s` | ASR 完成 → LLM 开始（状态切换开销，应 <0.2s） |
| `ttft_s` | 首 token 延迟 ≈ prefill + 首个 decode + sample |
| `gen_s` / `resp_chars` / `chars_per_s` | 整轮生成时长 / 回复字数 / 应用级字每秒 |
| `ignored` | 1 = 该轮被"太短忽略"（ASR 仍计时，但不计入有效轮均值） |

4. 随后按提示逐条录入秒表首响值（回车结束），自动出均值/最小/最大/标准差。

注意事项：
- 对话时**别碰键盘**（除最后 ESC），按键 echo 不干扰解析但保持干净为好；
- 播放中打断（barge-in）发生在生成结束之后，该轮数据完整，正常计入 CSV；
  若是生成过程中按 ESC 退出，末轮只有 `gen_s` 为空，其余列仍有效；
- `script` 异常的环境可用 `COLLECT_ENGINE=python3 bash collect_defense_metrics.sh dialog ...` 强制切换引擎。

### 3.6 report — 汇总

读同目录所有产物，生成 `report.md` + `summary.csv`。缺失的阶段会在表格里
标"未采集/未录入"，不会报错——补齐该阶段后重跑 `report` 即可。

## 4. 产物文件对照表

| 文件 | 内容 | 答辩用途 |
|------|------|----------|
| `report.md` | 汇总报告（指标×数值×口径×来源） | PPT 数字底稿，直接抄 |
| `summary.csv` | 同上，机器可读 | 做图表 |
| `env_snapshot.txt` / `config_snapshot.ini` | 环境与配置指纹 | 备查附录"实验环境"页 |
| `ime_check.txt` | IME 验证 PASS/FAIL | 备查页截图 |
| `bench_baseline.csv` | llama-bench 原生行 | 阶梯图原始数据 |
| `tts_rtf.csv` / `dialog_timing.csv` | 逐句/逐轮原始值 | 被追问时现场复算 |
| `first_response_manual.csv` | 秒表首响原始值 | 首响数字出处 |
| `res_*.csv` + monitor.log | 资源采样 | 资源占用图（analyze_res.py） |
| `dialog_raw.txt` / `dialog_blocks.tsv` | 原始字节流与写块时间戳 | 解析备查（一般不用看） |
| `command.txt` | 复现命令 | 可复现性证据 |

## 5. 可选复测项（被追问时的弹药）

| 场景 | 做法 |
|------|------|
| 模型 A/B（0.8B vs 1.7B） | `bash collect_defense_metrics.sh bench -m /root/models/Qwen3-0.6B-Q8_0.gguf -o defense_metrics/ab_06b`（换路径分别跑，对比 tg128） |
| 绑核反例（LLM 绑簇毁 prefill） | 复制 ini 改 `[llm] affinity = 0-3`，`-i` 指定后重跑 dialog，对比 TTFT |
| ASR 线程 A/B | 改 ini `[asr] threads = 8`，重跑 dialog，对比 asr_rtf |
| TTS provider | `--tts-bin` 跑两遍：`tts` 阶段自动读 ini 的 provider，改 ini 后重跑 |

原则不变：**单变量、改 ini、原始 CSV 各自归档**（`-o` 分开目录）。

## 6. 从数据到 PPT

引用格式建议（数字+口径+出处三件套）：

> LLM decode：**4.4 tok/s**（llama-bench tg128@8t，KV Q8_0+FA，bench_baseline.csv）
> 首响延迟：**均值 6.0s**（秒表 n=5，说完→首字出声，first_response_manual.csv）
> 应用级生成：**8.2 字/s**（真实对话 n=5 均值，dialog_timing.csv）

- 裸 bench 与应用级数字**必须分开标**（Q6.4：两者的 gap 是方法论得分点，不是矛盾）；
- "优化前→后"阶梯图的"前"是 `f16+noFA` 复测近似，图上注明"同板同模型复测"，
  不要写成优化期原始记录；
- 反例故事（绑核/logit bias/TTS EP）照 defense-qa 讲，数字被追问再用 §5 现场补。

## 7. 故障排除

| 症状 | 处理 |
|------|------|
| `找不到 llama-bench` | `--bench-bin /root/llama-bench/llama-bench`，或先跑 deploy_bench.sh |
| `找不到 tts_bench` | 没部署/没编译：见 §1.1；或 `--tts-bin` 显式指定 |
| ime 阶段 SKIP | 板上无 binutils：`apt install binutils`，或把 libggml-cpu.so 拉回开发机用交叉 objdump 数 vmadot |
| dialog 无输出记录 | voice_bot 没起来：先看 `defense_metrics/<ts>/` 同级 stderr；手动 `./voice_bot` 验证音频设备 |
| 回复字数列为空 | 板上无 UTF-8 locale（`locale -a` 确认）；不影响其他列 |
| 无 res_*.csv | monitor_res.sh 没挂上：确认它与采集脚本同目录，且 voice_bot 启动成功 |
| report 里 sha256 对不上 | 采集期间重新部署过 voice_bot：以最新一次为准重跑 env+ime |
| 想强制 python3 引擎 | `COLLECT_ENGINE=python3`（script 行为异常的兜底） |

## 8. 答辩前一天 Checklist

- [ ] 板上跑通 `all --ab`，report.md 无"未采集"行（首响除外，确认已录入 ≥5 次）
- [ ] `ime_check.txt` 是 PASS，截图已存
- [ ] report.md 的数字已全部抄进 PPT，且每个都带了口径标注
- [ ] `defense_metrics/<ts>/` 整个目录已备份回开发机（评委要原始数据时给这个）
- [ ] 现场演示预案：`--manual` 模式跑一轮真实对话 + 提前录好的录像兜底
- [ ] defense-qa §0 的"怎么测"段落能脱稿讲（写块时间戳原理是本方法论的亮点）

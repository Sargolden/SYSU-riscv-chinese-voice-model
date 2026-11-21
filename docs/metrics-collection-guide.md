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
├── asr     asr_bench       → asr_rtf.csv（固定 zh.wav × 3 轮，附识别文本）
├── dialog  真实对话计时     → dialog_timing.csv, res_*.csv, first_response_manual.csv
└── report  自动汇总        → report.md, summary.csv ← 答辩数据底稿
```

| 指标 | 来自哪个阶段 | 测量口径 |
|------|-------------|----------|
| 裸模型 pp512/tg128（tok/s） | bench | llama-bench，KV Q8_0+FA，线程 4/8 |
| 优化开关阶梯（"优化前→后"） | bench `--ab` | f16+noFA → q8K+noFA → q8KV+FA，同板同模型复测 |
| ASR RTF（固定音频基准） | asr | 固定 zh.wav 解码 3 轮，识别耗时/音频时长，附文本核对 |
| TTS RTF | tts | 合成耗时/音频时长，3 句×3 轮 |
| ASR RTF（每轮真实语音） | dialog | 识别耗时/音频时长（stdout 写块时间戳还原） |
| TTFT（≈prefill+首个 decode+sample） | dialog | `[AI]:` 写块 → 首个有效 token 写块 |
| 应用级生成速度（字/s） | dialog | 回复 UTF-8 字数 / 整轮生成时长 |
| 首响延迟 | dialog | **人工秒表**：说完 → 首字出声（defense-qa §0 口径） |
| 资源占用（CPU/RSS/频率/温度/线程） | dialog（自动挂 monitor_res.sh） | /proc+sysfs 采样 |
| IME 生效验证 | ime | objdump vmadot 计数 + readelf NEEDED/RPATH |

## 1. 板上现状与一次性准备

### 1.1 当前开发板（2026-11-21 已核对）

当前采集对象为 `root@10.42.0.121`，正式部署目录是 **`/root/voice_bot_prj`**：

```text
/root/voice_bot_prj/
├── collect_defense_metrics.sh
├── monitor_res.sh
├── analyze_res.py
├── models/
└── voice_bot/
    ├── voice_bot
    ├── llama-bench
    ├── asr_bench
    ├── tts_bench
    ├── config/default.ini
    └── lib/
```

板端脚本、`voice_bot` 和三个基准程序已与开发机当前构建产物核对一致，动态库无缺失；
ASR 固定测试音频、UTF-8 locale、`script`、Python 和 binutils 均已具备，**无需重新部署即可采集**。
CPU 当前为 8 核 `performance @ 1.6GHz`，配置中的 `Device_1` 录音设备和 `Device` 播放设备
也与实际声卡一致。

两个板上特有的注意事项：

- 不要使用旧的 `/root/voice_bot` 部署目录。
- 不要让脚本自动选择 `/usr/bin/llama-bench`：该文件实际是 x86-64 二进制。必须使用
  `--bench-bin ./voice_bot/llama-bench`，同时显式指定 `-b ./voice_bot/voice_bot`。

### 1.2 缺少工具时再构建和部署（开发机侧）

`tts_bench`、`asr_bench` 是诊断工具（`EXCLUDE_FROM_ALL`，不随默认构建），缺失时显式构建：

```bash
# 交叉编译环境已配好（build_riscv/ 存在）的情况下：
cmake --build build_riscv --target tts_bench asr_bench -j8
# 产物：build_riscv/tts_bench、build_riscv/asr_bench
# llama-bench：build_riscv/bin/llama-bench
```

如果 `build_riscv/` 还没配置过，先按 [cross-compile-guide.md](cross-compile-guide.md)
跑一次 `./scripts/build_riscv.sh`。基准工具必须与主构建同源：同 toolchain、同 RVV/IME 标志。

需要更新板端工具时，注意脚本和二进制位于不同目录：

```bash
scp build_riscv/tts_bench build_riscv/asr_bench build_riscv/bin/llama-bench \
    root@10.42.0.121:/root/voice_bot_prj/voice_bot/

scp scripts/collect_defense_metrics.sh \
    scripts/monitor_res.sh \
    scripts/analyze_res.py \
    root@10.42.0.121:/root/voice_bot_prj/
```

依赖要求：`script`（util-linux）或 `python3` 至少其一；`objdump`/`readelf`（binutils）
用于 ime 阶段，缺失时该阶段会自动 SKIP 并注明。

## 2. 快速上手：一键完整采集（推荐）

在开发机终端正常登录，保留交互式终端，然后执行：

```bash
ssh root@10.42.0.121
cd /root/voice_bot_prj

OUT="defense_metrics/$(date +%Y%m%d_%H%M%S)"
echo "本次输出目录: $OUT"

bash collect_defense_metrics.sh all --ab \
  -b ./voice_bot/voice_bot \
  -i ./voice_bot/config/default.ini \
  --bench-bin ./voice_bot/llama-bench \
  --tts-bin ./voice_bot/tts_bench \
  --asr-bin ./voice_bot/asr_bench \
  -o "$OUT"
```

`all --ab` 会自动执行：

```text
env → ime → bench（含开关阶梯）→ tts → asr → dialog → report
```

当前部署布局下不要省略这些路径：既能避免把 `./voice_bot` 目录误当作二进制，也能避免
误用系统 `/usr/bin/llama-bench`。采集期间不要运行其他重负载程序，不要更换模型、INI 或二进制。

预计耗时（X60 参考）：

| 阶段 | 耗时 | 说明 |
|------|------|------|
| env + ime | <1 分钟 | 纯信息采集 |
| bench（含 --ab） | 数十分钟 | 3 组预设 × (pp512+tg128) × 2 线程档 |
| tts | 1-2 分钟 | 9 句合成 |
| asr | <1 分钟 | 固定音频解码 3 轮 |
| dialog | 5-10 分钟 | **需要你在场对话**（见 §3.5） |
| report | <10 秒 | 自动汇总并分析资源数据 |

这不是完全无人值守任务：进入 dialog 阶段后，完成至少 5 轮有效对话，按 ESC 退出，
再按提示逐行录入至少 5 个首响秒数，最后直接回车。脚本会自动生成 `report.md` 和 `summary.csv`。

结束后把本次产物整个拉回开发机（将 `<时间戳>` 换成前面打印的目录名）：

```bash
# 开发机侧，在仓库根目录执行
scp -r root@10.42.0.121:/root/voice_bot_prj/defense_metrics/<时间戳> \
    ./defense_metrics/
```

`defense_metrics/<时间戳>/report.md` 就是答辩数据底稿。

## 3. 分阶段详解与判读要点

各阶段可单独跑，产物汇入同一目录，最后 `report` 统一汇总。中断了只重跑失败阶段即可，
不用全部重来。分阶段运行仍须使用完整显式路径；在 `/root/voice_bot_prj` 下设置：

```bash
OUT="defense_metrics/<已有目录>"
ARGS=(
  -b ./voice_bot/voice_bot
  -i ./voice_bot/config/default.ini
  --bench-bin ./voice_bot/llama-bench
  --tts-bin ./voice_bot/tts_bench
  --asr-bin ./voice_bot/asr_bench
)

# 示例：只补跑 ASR，最后重新汇总
bash collect_defense_metrics.sh asr "${ARGS[@]}" -o "$OUT"
bash collect_defense_metrics.sh report "${ARGS[@]}" -o "$OUT"
```

### 3.1 env — 环境快照

判读要点：
- `ISA 核对` 两行应都是 ✅（RVV、xsmtvdotii）。cpuinfo 不暴露自定义扩展时
  第二行会提示"以 objdump 为准"，去 ime 阶段看 vmadot 计数即可；
- 频率/调频确认 governor=performance（或至少不是 powersave 限频）；
- 模型文件三行不应有 ⚠️ 不存在；
- **二进制 sha256 会进报告**——它是"测的就是交付版"的证据。重新部署过
  voice_bot 后务必重跑 env，否则 sha 与 ime/bench 产物对不上。

### 3.2 ime — IME 生效验证

判读要点：`VERDICT: PASS` 且 vmadot 命中数大于 0。PASS 证明加速指令编入了最终库，
不单独等价于运行时性能收益；性能收益仍由 bench 或专门 A/B 回答。
**答辩材料**：把 `ime_check.txt` 整段截图放备查页（Q5.2 的现场演示就是它）。

### 3.3 bench — 裸模型基线（含 --ab 阶梯）

产出 `bench_baseline.csv`，首列 `preset`：

| preset | 含义 | 答辩用途 |
|--------|------|----------|
| `f16+noFA(近似优化前)` | K/V Cache 均为 F16，不开 FlashAttention | 阶梯起点（"优化前"的诚实近似，标注清楚是复测近似） |
| `q8K+noFA(仅K量化)` | 仅 K Cache 改为 Q8_0，V Cache 保持 F16，不开 FA | K 量化的独立贡献 |
| `q8KV+FA(最终配置)` | K/V Cache 均为 Q8_0，开启 FlashAttention | 阶梯终点 = 交付数字 |

中间档不是 `q8KV+noFA`：当前 llama.cpp 要求 V Cache 量化必须同时开启 FlashAttention。
判读时，tg128 是 decode 速度（用户感知到的"打字速度"），pp512 是 prefill 吞吐（影响首响）。
当前运行时 decode 为 4 线程、prefill 为 8 线程，因此最终配置重点引用
`tg128@4t` 和 `pp512@8t`，同时保留其余线程档作为扩展性数据。

### 3.4 asr / tts — 单模块 RTF

`asr` 阶段产出 `asr_rtf.csv`（3 轮原始值）和 `asr_bench.log`。输入是 ASR 模型目录下固定的
`test_wavs/zh.wav`，可复现；除 RTF < 1 外，还要检查三轮识别文本一致且符合音频内容。
这里的固定音频基准与 dialog 的真实语音口径分开报告。

`tts` 阶段产出 `tts_rtf.csv`（短、中、长 3 句 × 3 轮）和 `tts_bench.log`。RTF < 1 即快于实时；
短句（"你好。"）的 RTF 单独看——它在首响关键路径上（Q4.5 的首句提前切分）。

### 3.5 dialog — 真实对话分段计时（重点，需要在场）

流程：
1. 脚本自动用 `script -T`（或 python3 兜底）启动 voice_bot，并后台挂
   `monitor_res.sh` 采资源；
2. **完成至少 5 轮有效真实对话**，覆盖短问（"你好"）、中问（"介绍一下中山大学"）、
   长问（需要多句回答的问题）。等程序进入监听状态后再开口，避免吞掉句首；若有
   "太短，忽略"的轮次，补测到至少 5 轮 `ignored=0`。**同时用秒表/录像测首响**：
   从"说完最后一个字"到"音箱出第一个字"，每轮记一个数；
3. 按 ESC 退出，脚本自动解析出 `dialog_timing.csv`：

| 列 | 含义 |
|----|------|
| `audio_s` / `asr_s` / `asr_rtf` | 该轮音频时长 / ASR 耗时 / RTF |
| `asr_to_ai_s` | ASR 完成 → LLM 开始（状态切换开销，应 <0.2s） |
| `ttft_s` | 首 token 延迟 ≈ prefill + 首个 decode + sample |
| `gen_s` / `resp_chars` / `chars_per_s` | 整轮生成时长 / 回复字数 / 应用级字每秒 |
| `ignored` | 1 = 该轮被"太短忽略"（ASR 仍计时，但不计入有效轮均值） |

4. 随后按提示逐条录入至少 5 个秒表首响值（最后直接回车结束），自动出均值/最小/最大/标准差。

注意事项：
- TTFT 只覆盖 LLM 到首个有效 token；真实首响还包含 VAD 判停、ASR、首句 TTS 和播放链路，
  两者不能混用；
- 对话时**别碰键盘**（除最后 ESC），按键 echo 不干扰解析但保持干净为好；
- 播放中打断（barge-in）发生在生成结束之后，该轮数据完整，正常计入 CSV；
  若是生成过程中按 ESC 退出，末轮只有 `gen_s` 为空，其余列仍有效；
- `script` 异常的环境可用 `COLLECT_ENGINE=python3 bash collect_defense_metrics.sh dialog ...` 强制切换引擎。

### 3.6 report — 汇总与完整性检查

读同目录所有产物，生成 `report.md` + `summary.csv`，并自动调用 `analyze_res.py` 分析最新资源
采样。缺失的阶段会在表格里标"未采集/未录入"，不会报错——补齐该阶段后重跑 `report` 即可。

```bash
wc -l "$OUT"/{bench_baseline.csv,asr_rtf.csv,tts_rtf.csv,dialog_timing.csv,first_response_manual.csv}
grep -E '未采集|未录入' "$OUT/report.md" || true
```

完整采集的行数预期：bench 13 行（表头 + 12 条结果）、ASR 4 行、TTS 10 行、
dialog 至少 6 行且至少 5 轮 `ignored=0`、首响至少 6 行。若 bench 行数不足，同时检查
`bench_stderr.log`，不要引用缺失档位的数据。

## 4. 产物文件对照表

| 文件 | 内容 | 答辩用途 |
|------|------|----------|
| `report.md` | 汇总报告（指标×数值×口径×来源） | PPT 数字底稿，直接抄 |
| `summary.csv` | 同上，机器可读 | 做图表 |
| `env_snapshot.txt` / `config_snapshot.ini` | 环境与配置指纹 | 备查附录"实验环境"页 |
| `ime_check.txt` | IME 验证 PASS/FAIL | 备查页截图 |
| `bench_baseline.csv` / `bench_stderr.log` | llama-bench 原生行与错误日志 | 阶梯图原始数据、缺档排查 |
| `asr_rtf.csv` / `asr_bench.log` | 固定音频逐轮 RTF 与识别文本 | ASR 速度和正确性核对 |
| `tts_rtf.csv` / `tts_bench.log` | 逐句 RTF 原始值 | TTS 实时性图表 |
| `dialog_timing.csv` | 真实对话逐轮分段原始值 | 被追问时现场复算 |
| `first_response_manual.csv` | 秒表首响原始值 | 首响数字出处 |
| `res_*.csv` + monitor.log | 资源采样 | 资源占用图（analyze_res.py） |
| `dialog_raw.txt` / `dialog_blocks.tsv` / `dialog_events.tsv` | 原始字节流、写块时间戳与事件 | 解析备查（一般不用看） |
| `command.txt` | 复现命令 | 可复现性证据 |

## 5. 可选复测项（被追问时的弹药）

以下命令沿用 §3 的 `ARGS`，但每组实验都必须另设不同的 `OUT`，避免覆盖最终基线。

| 场景 | 做法 |
|------|------|
| 模型 A/B（0.8B vs 1.7B） | 分别将 `-m /root/models/Qwen3.5-0.8B-Q4_0.gguf`、`-m /root/models/Qwen3-1.7B-Q4_0.gguf` 传给 bench，对比 tg128；模型架构不同，结论只限该对照 |
| 绑核反例（LLM 绑簇毁 prefill） | 复制 ini 改 `[llm] affinity = 0-3`，`-i` 指定副本后重跑 dialog，对比 TTFT |
| ASR 线程 A/B | 改 ini 副本的 `[asr] threads = 8`，分别重跑 asr 和 dialog，对比两种口径的 asr_rtf |
| TTS provider | 改 ini 副本的 `[tts] provider`，分别运行 tts 阶段；不是更换 tts_bench 二进制 |

原则不变：**单变量、改 ini 副本、原始 CSV 各自归档**（`-o` 分开目录）。

## 6. 从数据到 PPT

引用格式建议（数字+口径+出处三件套）：

> LLM decode：**X.XX tok/s**（llama-bench tg128@4t，KV Q8_0+FA，bench_baseline.csv）
> 首响延迟：**均值 X.XXs**（秒表 n=5，说完→首字出声，first_response_manual.csv）
> 应用级生成：**X.X 字/s**（真实对话 n=5 均值，dialog_timing.csv）

- 裸 bench 与应用级数字**必须分开标**（Q6.4：两者的 gap 是方法论得分点，不是矛盾）；
- 固定音频 ASR RTF 与真实对话 ASR RTF 也必须分开标；
- TTFT 与真实首响是两个口径，不要把首个 token 时间写成真实首响；
- "优化前→后"阶梯图的"前"是 `f16+noFA` 复测近似，图上注明"同板同模型复测"，
  不要写成优化期原始记录；
- 反例故事（绑核/logit bias/TTS EP）照 defense-qa 讲，数字被追问再用 §5 现场补。

## 7. 故障排除

| 症状 | 处理 |
|------|------|
| llama-bench 报 `Exec format error` 或无法启动 | 误用了 x86-64 的 `/usr/bin/llama-bench`；显式使用 `--bench-bin ./voice_bot/llama-bench` |
| 把 `./voice_bot` 目录当成程序、找不到配置或模型 | 确认 cwd 为 `/root/voice_bot_prj`，使用 `-b ./voice_bot/voice_bot -i ./voice_bot/config/default.ini` |
| `找不到 llama-bench` | 使用 §2 的显式 `--bench-bin`；文件确实缺失时按 §1.2 部署 |
| `找不到 tts_bench/asr_bench` | 使用 `--tts-bin ./voice_bot/tts_bench`、`--asr-bin ./voice_bot/asr_bench`；确实缺失时按 §1.2 构建部署 |
| ime 阶段 SKIP | 板上无 binutils：`apt install binutils`，或把 libggml-cpu.so 拉回开发机用交叉 objdump 数 vmadot |
| dialog 无输出记录 | 先确认没有其他 voice_bot 占用声卡，再从 `/root/voice_bot_prj` 手动运行 `./voice_bot/voice_bot --config ./voice_bot/config/default.ini` 检查音频设备和模型加载 |
| 回复字数列为空 | 板上无 UTF-8 locale（`locale -a` 确认）；不影响其他列 |
| 无 res_*.csv | monitor_res.sh 没挂上：确认它与采集脚本同目录，且 voice_bot 启动成功 |
| report 里 sha256 对不上 | 采集期间重新部署过 voice_bot：以最新一次为准重跑 env+ime，并重新采集受影响的性能数据 |
| 想强制 python3 引擎 | `COLLECT_ENGINE=python3`（script 行为异常的兜底） |

## 8. 答辩前一天 Checklist

- [ ] 板上用 §2 的完整命令跑通 `all --ab`，report.md 无"未采集/未录入"行
- [ ] bench/ASR/TTS/dialog/首响产物行数符合 §3.6，有效对话和首响均不少于 5 次
- [ ] `ime_check.txt` 是 PASS，截图已存
- [ ] report.md 的数字已全部抄进 PPT，且每个都带了口径标注
- [ ] `defense_metrics/<ts>/` 整个目录已备份回开发机（评委要原始数据时给这个）
- [ ] 现场演示预案：`--manual` 模式跑一轮真实对话 + 提前录好的录像兜底
- [ ] defense-qa §0 的"怎么测"段落能脱稿讲（写块时间戳原理是本方法论的亮点）

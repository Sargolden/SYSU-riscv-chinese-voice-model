# 答辩指标采集报告

- 采集时间: 2026-11-21 20:16:45
- 主机/架构: milkv-jupiter / riscv64（8 核）
- 二进制 sha256: `ac68ae4a8761949c7fe1ffd18ffcc4d9430847b1b19146c7226c44985667eb97`
- 运行命令: `/root/voice_bot_prj/voice_bot/voice_bot --config /root/voice_bot_prj/voice_bot/config/default.ini`
- 配置快照: `config_snapshot.ini`

> 口径决策（2026-09-29）：本报告所有数字均为答辩前在**最终交付二进制、
> 最终配置**上亲自复测，可复现。changelog 中的优化期历史数字为早期 AI 会话
> 所测、未经答辩人复现，**一律不作答辩引用**；优化贡献叙事用 bench --ab
> 开关阶梯（同板同模型单变量复测）代替。

## 1. 本次复测汇总

| 指标 | 数值 | 口径 / 来源 |
|------|------|-------------|
| IME 生效验证 | PASS — IME (xsmtvdotii) 矩阵指令已编入 ggml-cpu 后端 | objdump vmadot=160，ime_check.txt |
| 裸模型基线（tok/s） | f16+noFA(近似优化前): pp512@4t=23.00 tg128@4t=3.98 pp512@8t=20.61 tg128@8t=0.95 ；q8K+noFA(仅K量化): pp512@4t=20.95 tg128@4t=4.03 pp512@8t=19.38 tg128@8t=0.95 ；q8KV+FA(最终配置): pp512@4t=20.19 tg128@4t=4.21 pp512@8t=18.88 tg128@8t=1.05  | llama-bench pp512/tg128，bench_baseline.csv |
| TTS RTF | n=9, RTF均值 0.374, 最小 0.257, 最大 0.616 | tts_bench 3 句×3 轮，配置同 src/TTS.cpp，tts_rtf.csv |
| ASR RTF（基准口径） | n=3, RTF均值 0.210, 最小 0.206, 最大 0.216 | asr_bench 固定 zh.wav×3 轮，配置同 src/ASR.cpp，asr_rtf.csv |
| 对话分段耗时（均值） | n=9, ASR 0.62s/RTF 0.335, ASR→AI 0.01s, TTFT 1.92s, 生成 6.53s, 生成速度 7.1 字/s | stdout 写块时间戳外部还原，dialog_timing.csv |
| 首响延迟（手动） | n=6, 均值 3.72s, 最小 3.00s, 最大 5.10s, 标准差 0.69s | 秒表：说完→首字出声，first_response_manual.csv |

指标说明：ASR RTF=识别耗时/音频时长（<1 实时）；TTFT≈prefill+首个 decode+sample
（首 token 写块时间，应用级口径，含采样链）；生成速度=回复 UTF-8 字数/整轮生成时长
（应用级口径，对应裸 bench 的 tg 值，gap 即应用层开销）；TTS RTF=合成耗时/音频时长。

## 2. 复测方法与可复现性

- 每个数字都能用同目录产物复算：dialog_timing.csv（逐轮原始值）、
  bench_baseline.csv（llama-bench 原生行）、tts_rtf.csv（逐句原始值）、
  asr_rtf.csv（固定音频逐轮原始值，asr_bench.log 附识别文本供核对）。
- 优化开关贡献（如 PPT 需要"优化前→后"阶梯）：用 `--ab` 复测，预设为
  f16+noFA → q8KV+noFA → q8KV+FA（最终配置），同板同模型单变量，含义直接。
- 绑核/亲和反例如需数字：改 ini 单变量后重跑 dialog/bench 对照即可。
- 模型 A/B（0.8B vs 1.7B）如需复测：`-m <旧模型.gguf>` 分别跑 bench 对比。
- 首响延迟为人工秒表口径（defense-qa §0 规定），建议答辩前录 5 次以上。

## 3. 资源占用

```
=== 资源占用报告: /root/voice_bot_prj/defense_metrics/20261121_191728/res_20261121_201356.csv ===
采样点数: 101 | 采样间隔约 1s
负载: avg=5.34 max=6.56
内存: 已用峰值=2314MB avg, 2566MB peak (RSS)
温度: max=32.0C
voice_bot 进程 CPU: avg=20% max=1375%

--- 每核 CPU 占用 ---
  core0: avg= 40.4%  max=100.0%  超80%时间占比= 31.7%
  core1: avg= 52.0%  max=100.0%  超80%时间占比= 44.6%
  core2: avg= 38.8%  max=100.0%  超80%时间占比= 29.7%
  core3: avg= 39.0%  max= 99.3%  超80%时间占比= 29.7%
  core4: avg= 25.1%  max=100.0%  超80%时间占比=  9.9%
  core5: avg= 20.0%  max= 89.2%  超80%时间占比=  5.9%
  core6: avg= 20.3%  max= 89.8%  超80%时间占比=  5.0%
  core7: avg= 20.4%  max= 88.2%  超80%时间占比=  5.9%

--- 每核频率 ---
  core0: min=1.60GHz max=1.60GHz  降频(<90%峰值)占比=  0.0%
  core1: min=1.60GHz max=1.60GHz  降频(<90%峰值)占比=  0.0%
  core2: min=1.60GHz max=1.60GHz  降频(<90%峰值)占比=  0.0%
  core3: min=1.60GHz max=1.60GHz  降频(<90%峰值)占比=  0.0%
  core4: min=1.60GHz max=1.60GHz  降频(<90%峰值)占比=  0.0%
  core5: min=1.60GHz max=1.60GHz  降频(<90%峰值)占比=  0.0%
  core6: min=1.60GHz max=1.60GHz  降频(<90%峰值)占比=  0.0%
  core7: min=1.60GHz max=1.60GHz  降频(<90%峰值)占比=  0.0%

--- 线程 CPU 占用 Top10（按线程名聚合, 占比=该线程活跃采样比例）---
  voice_bot        avg= 347.5%  max=2569.0%  活跃占比=178.2%
  llm_worker       avg=  66.0%  max= 192.0%  活跃占比=162.4%
  tts_worker       avg=  17.5%  max= 168.0%  活跃占比= 18.8%
  ma_play          avg=   4.0%  max= 165.0%  活跃占比= 48.5%
  ma_capture       avg=   1.1%  max=  51.0%  活跃占比= 38.6%

--- 饱和分析 ---
  采样中 ≥6 核超 80% 的时刻: 6 个 (5.9%)
  结论: 资源整体有余量, 瓶颈更可能在串行 latency（→ 投机解码 P2-a）
```

## 4. 产物清单

```
总计 172
drwxr-xr-x 2 root root  4096 11月21日 20:16 .
drwxr-xr-x 7 root root  4096 11月21日 19:17 ..
-rw-r--r-- 1 root root   632 11月21日 20:13 asr_bench.log
-rw-r--r-- 1 root root    87 11月21日 20:13 asr_rtf.csv
-rw-r--r-- 1 root root  4926 11月21日 20:13 bench_baseline.csv
-rw-r--r-- 1 root root     0 11月21日 19:17 bench_stderr.log
-rw-r--r-- 1 root root    98 11月21日 20:13 command.txt
-rw-r--r-- 1 root root  1976 11月21日 19:17 config_snapshot.ini
-rw-r--r-- 1 root root  5156 11月21日 20:16 dialog_blocks.tsv
-rw-r--r-- 1 root root   468 11月21日 20:16 dialog_events.tsv
-rw-r--r-- 1 root root 45449 11月21日 20:16 dialog_raw.txt
-rw-r--r-- 1 root root   509 11月21日 20:16 dialog_timing.csv
-rw-r--r-- 1 root root  1865 11月21日 19:17 env_snapshot.txt
-rw-r--r-- 1 root root    44 11月21日 20:16 first_response_manual.csv
-rw-r--r-- 1 root root  1926 11月21日 19:17 ime_check.txt
-rw-r--r-- 1 root root  1625 11月21日 20:16 monitor.log
-rw-r--r-- 1 root root  4970 11月21日 20:16 report.md
-rw-r--r-- 1 root root 36588 11月21日 20:16 res_20261121_201356.csv
-rw-r--r-- 1 root root  1009 11月21日 20:16 summary.csv
-rw-r--r-- 1 root root  1244 11月21日 20:13 tts_bench.log
-rw-r--r-- 1 root root   233 11月21日 20:13 tts_rtf.csv
```

## 5. PPT 引用提醒

- 每个数字标注口径（裸 bench vs 应用级；测量工具与文件），见 defense-qa §6。
- 反例（绑核/logit bias/TTS EP）故事照讲，数字用单变量复测补齐（见第 2 节）。
- 现场演示建议：ime_check.txt 的 VERDICT 截图 + 一段真实对话录像兜底。

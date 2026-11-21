# 答辩指标采集报告

- 采集时间: 2026-10-18 21:34:36
- 主机/架构: milkv-jupiter / riscv64（8 核）
- 二进制 sha256: `c41ede420908a158851bee3823b03bfff1ebf81b0b19b0d83dacb0d318f23995`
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
| 裸模型基线（tok/s） | f16+noFA(近似优化前): pp512@4t=23.04 tg128@4t=4.05 pp512@8t=20.65 tg128@8t=0.95 ；q8KV+FA(最终配置): pp512@4t=20.10 tg128@4t=4.20 pp512@8t=18.83 tg128@8t=1.03  | llama-bench pp512/tg128，bench_baseline.csv |
| TTS RTF | n=9, RTF均值 0.355, 最小 0.248, 最大 0.535 | tts_bench 3 句×3 轮，配置同 src/TTS.cpp，tts_rtf.csv |
| ASR RTF（基准口径） | n=3, RTF均值 0.215, 最小 0.209, 最大 0.223 | asr_bench 固定 zh.wav×3 轮，配置同 src/ASR.cpp，asr_rtf.csv |
| 对话分段耗时（均值） | n=3, ASR 0.74s/RTF 0.327, ASR→AI 0.01s, TTFT 0.00s, 生成 6.76s, 生成速度 6.7 字/s | stdout 写块时间戳外部还原，dialog_timing.csv |
| 首响延迟（手动） | n=3, 均值 3.33s, 最小 3.00s, 最大 4.00s, 标准差 0.47s | 秒表：说完→首字出声，first_response_manual.csv |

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
=== 资源占用报告: /root/voice_bot_prj/defense_metrics/20261018_204617/res_20261018_212359.csv ===
采样点数: 83 | 采样间隔约 1s
负载: avg=5.38 max=6.93
内存: 已用峰值=2266MB avg, 2578MB peak (RSS)
温度: max=31.0C
voice_bot 进程 CPU: avg=12% max=1188%

--- 每核 CPU 占用 ---
  core0: avg= 19.4%  max= 99.3%  超80%时间占比= 13.3%
  core1: avg= 35.6%  max=100.0%  超80%时间占比= 30.1%
  core2: avg= 19.1%  max=100.0%  超80%时间占比= 13.3%
  core3: avg= 20.5%  max= 98.8%  超80%时间占比= 13.3%
  core4: avg= 16.2%  max=100.0%  超80%时间占比=  7.2%
  core5: avg=  9.7%  max= 85.4%  超80%时间占比=  1.2%
  core6: avg= 10.0%  max= 89.9%  超80%时间占比=  2.4%
  core7: avg=  9.6%  max= 89.9%  超80%时间占比=  1.2%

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
  llm_worker       avg=  64.3%  max= 171.0%  活跃占比= 72.3%
  voice_bot        avg=  40.8%  max= 153.0%  活跃占比=113.3%
  tts_worker       avg=   6.7%  max= 132.0%  活跃占比=  8.4%
  ma_capture       avg=   0.8%  max=   3.0%  活跃占比= 55.4%
  ma_play          avg=   0.7%  max=   6.0%  活跃占比= 20.5%

--- 饱和分析 ---
  采样中 ≥6 核超 80% 的时刻: 1 个 (1.2%)
  结论: 资源整体有余量, 瓶颈更可能在串行 latency（→ 投机解码 P2-a）
```

## 4. 产物清单

```
总计 160
drwxr-xr-x 2 root root  4096 10月18日 21:26 .
drwxr-xr-x 4 root root  4096 10月18日 20:46 ..
-rw-r--r-- 1 root root   632 10月18日 21:23 asr_bench.log
-rw-r--r-- 1 root root    87 10月18日 21:23 asr_rtf.csv
-rw-r--r-- 1 root root  3428 10月18日 21:23 bench_baseline.csv
-rw-r--r-- 1 root root   112 10月18日 21:05 bench_stderr.log
-rw-r--r-- 1 root root    98 10月18日 21:23 command.txt
-rw-r--r-- 1 root root  1976 10月18日 20:46 config_snapshot.ini
-rw-r--r-- 1 root root  4161 10月18日 21:25 dialog_blocks.tsv
-rw-r--r-- 1 root root   125 10月18日 21:25 dialog_events.tsv
-rw-r--r-- 1 root root 44165 10月18日 21:25 dialog_raw.txt
-rw-r--r-- 1 root root   225 10月18日 21:25 dialog_timing.csv
-rw-r--r-- 1 root root  1865 10月18日 20:46 env_snapshot.txt
-rw-r--r-- 1 root root    24 10月18日 21:26 first_response_manual.csv
-rw-r--r-- 1 root root  1926 10月18日 20:46 ime_check.txt
-rw-r--r-- 1 root root   624 10月18日 21:25 monitor.log
-rw-r--r-- 1 root root  4886 10月18日 21:34 report.md
-rw-r--r-- 1 root root 27548 10月18日 21:25 res_20261018_212359.csv
-rw-r--r-- 1 root root   926 10月18日 21:34 summary.csv
-rw-r--r-- 1 root root  1244 10月18日 21:23 tts_bench.log
-rw-r--r-- 1 root root   233 10月18日 21:23 tts_rtf.csv
```

## 5. PPT 引用提醒

- 每个数字标注口径（裸 bench vs 应用级；测量工具与文件），见 defense-qa §6。
- 反例（绑核/logit bias/TTS EP）故事照讲，数字用单变量复测补齐（见第 2 节）。
- 现场演示建议：ime_check.txt 的 VERDICT 截图 + 一段真实对话录像兜底。

# 变更日志

## 2026-08-11

### 待解决问题

1. **VAD 打断机制** — 纯能量域 VAD 无法区分 TTS 回声与用户语音, 需引入 AEC (声学回声消除) 后重新设计
2. **CPU/IME 利用率验证** — 需在板上用 perf 实测向量指令占比和 IME 硬件使用率
3. **LLM 速度优化** — 当前 RISC-V 上 1-1.4 tok/s, 考虑:
   - 0.5B 模型替换
   - KV Cache int8 量化
   - 投机解码
   - 模型微调 + 蒸馏
4. **仓库标准化** (已完成) — C/C++ 架构优于 Python, 已完成目录重构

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

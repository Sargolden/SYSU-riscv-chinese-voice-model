# 贡献指南

## 构建与自测

```bash
# x86 开发机
./scripts/build_x86.sh

# RISC-V 交叉编译 (默认 SpacemiT X60)
./scripts/build_riscv.sh

# 其他板卡
BOARD=generic_riscv ./scripts/build_riscv.sh
```

改动后请做端到端验证（VAD 模式实际语音交互）：

```bash
./build/voice_bot --vad
```

> 注：原先的 `--test-llm` / `--test-asr` 内置自测模式已于 2026-09-12
> 精简化中移除（备份在 `backup_debug_version/`），见 docs/changelog.md 同日条目。

## 提交信息规范

采用 [Conventional Commits](https://www.conventionalcommits.org/zh-hans/)：

- `feat:` 新功能
- `fix:` 缺陷修复
- `perf:` 性能优化
- `docs:` 文档
- `refactor:` 重构
- `chore:` 构建/工具/杂项

示例：`perf: LLM decode 阶段绑定大核提升 tg 速度`。

不要使用 "Backup"、"Update" 一类无语义的提交信息；一个提交只做一件事。

## 代码风格

仓库根目录提供 `.clang-format` 与 `.editorconfig`。不做全仓库一次性重排；
改动某个文件时，顺手对你修改的区域执行格式化即可。

## 移植新板卡

1. 新增 `boards/<BOARD>.cmake`（编译参数）和 `boards/<BOARD>.ini`（运行参数），
   可参考 `boards/spacemit_x60.*` 与 `boards/generic_riscv.*`。
2. 用 `BOARD=<BOARD> ./scripts/build_riscv.sh` 交叉编译验证。
3. 在 README 的编译章节补充说明。

## 变更记录

重要改动（性能数据、架构调整、依赖变更）记入 `docs/changelog.md`，
沿用现有的按日期分节格式，性能数字须附实测来源（日志/CSV）。

## 分支与发布

- `master` 主分支保持稳定，功能开发在独立分支进行后合并。
- 里程碑用 `git tag` 打版本号，版本号与 `CMakeLists.txt` 中
  `project(VoiceAssistant VERSION x.y)` 对齐。

## 许可证

贡献的代码默认以 Apache-2.0 发布（见根目录 `LICENSE`）。
引入新的第三方依赖前，请确认其许可证与 Apache-2.0 兼容
（MIT/BSD/Apache 可以；GPL/LGPL 不可以）。

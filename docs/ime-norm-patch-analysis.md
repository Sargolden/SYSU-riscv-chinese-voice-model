# llama.cpp SpacemiT IME NORM 补丁详解

> 对象：`patches/llama-cpp-spacemit-ime.patch`
> 性质：正确性修复（硅后缺陷的软件规避），**SpacemiT X60 构建必须打**
> 最后核查上游状态：2026-09-12

## 1. 背景

SpacemiT X60 芯片带有一块 IME（Int8 Matrix Extension）矩阵加速单元。llama.cpp
上游（由厂商代码合入）在 `ggml/src/ggml-cpu/spacemit/` 提供了对应的 ggml 加速
后端，本项目在 `boards/spacemit_x60.cmake` 中通过 `GGML_CPU_RISCV64_SPACEMIT=ON`
启用它，为 LLM 推理带来显著加速。

问题出在：该后端把 `NORM` / `RMS_NORM`（归一化算子，Transformer 每层都有）也
声明为"可以走加速路径"，但**它的实现是错的**。

## 2. Bug 详解

### 2.1 现象

不打补丁时在 X60 上：编译正常、进程不崩、不报错，但 **LLM 输出全是错乱文本**。
归一化在每一层都会执行，每层都错一点，最终结果完全不可读。这类 bug 最危险
的地方就是没有明显故障信号。

### 2.2 根因

旧版（本项目钉住的 213c4a0b，2026-03-08）`ime.cpp` 中 rvv_impl 的 norm 内核
长这样：

```cpp
auto * p_gamma_data = (const float *) nullptr;   // 硬编码为空！
auto * p_beta_data  = (const float *) nullptr;
...
if (p_gamma_data == nullptr && p_beta_data == nullptr) {
    // 纯归一化（不带权重）
} else if (p_beta_data == nullptr) {
    // 乘 gamma 的分支 —— 永远走不到
    ...
}
```

gamma/beta（归一化的可学习权重）指针被**硬编码为 nullptr**，下面挂着一整套
永远走不进去的权重应用分支——显然是从某个支持"融合归一化"（norm + 权重乘加
合一）的内部版本移植过来时断了线的代码。如果归一化权重经由该算子传入，就会
被**静默忽略**，"带权归一化"被算成"裸归一化"。

### 2.3 定位方法

- x86 参考输出 vs 板上输出交叉对比，确认是后端差异而非模型/配置问题
- 逐算子摘除：把可疑算子逐个从 IME 路径摘掉，定位到 NORM/RMS_NORM
- 读内核源码确认 gamma/beta 断线

这是典型的 **post-silicon debug / errata 软件规避**：硅后发现问题 → 逐算子
定位 → 软件摘除回退，与 CPU 厂商发勘误表、打微码补丁同类。

## 3. 补丁内容

补丁做的事很克制：把 NORM/RMS_NORM 从 IME 路径的**两处声明**中删掉，让这两个
算子回退到 ggml 的普通 CPU 实现：

1. `supports_op`（原 `ime.cpp` 约 970 行）：删除 NORM/RMS_NORM 的"支持"声明
2. `get_tensor_traits`（约 990 行）：删除返回 `rvv_impl` 的 case

归一化计算量占比很小，回退 CPU 对整体速度几乎无影响——用可忽略的性能换正确性。

### 打补丁与验证

```bash
cd third_party/llama.cpp
git apply ../../patches/llama-cpp-spacemit-ime.patch
# 板上验证：运行 voice_bot，确认 LLM 输出为正常中文（而非乱码）
```

## 4. 为什么用补丁文件管理（而不是直接改子模块）

git 子模块的硬限制：**父仓库对子模块只记录一个 commit 哈希，子模块工作区里的
改动不会随父仓库提交**。所以对本项目两个子模块的修改都导出为 `.patch` 存在
`patches/` 里，全新克隆后 `git apply` 恢复。

- 补丁生成方式：在子模块里改完后 `git diff > ../../patches/xxx.patch`
- `git apply` 按 hunk 头行号 + 上下文行双重定位做严格匹配替换；子模块版本被
  钉死保证了上下文一定对得上，打不上就说明子模块版本不对——严格匹配在这里是
  安全保障而非麻烦

替代方案是 fork 子模块并改 `.gitmodules` 指向自己的 fork——改动有完整版本
历史但维护成本高，对"就改十几行"的场景过重，故未采用。

## 5. 上游状态核查（2026-09-12）

对 ggml-org/llama.cpp 最新 master 的实际核查结果：

| 检查项 | 结果 |
|--------|------|
| `ime.cpp` 是否仍把 NORM/RMS_NORM 路由到 spacemit 路径 | **是**（master 的 `get_tensor_traits` 约 1623-1624 行、`compute_forward` 约 973/981 行） |
| norm 内核是否处理了权重 | **否**。内核已挪到新文件 `rvv_kernels.cpp`（`forward_norm_f32` 约 2530 行、`forward_rms_norm_f32` 约 1630 行），只做归一化本身，不读 `op->src[1]`；旧版那套 gamma/beta 死分支已被删除，但"忽略权重"的语义未变 |
| ggml norm 算子是否融合权重 | 否。`ggml_norm`/`ggml_rms_norm` 新旧版本都是一元算子 `(a, eps)`，权重在计算图中是独立的 MUL 节点 |

**结论：上游至今未修。** 但注意两点：

1. **旧补丁打不上 master**：spacemit 目录已大重构（`ime.cpp` 从约 1000 行涨到
   1742 行，拆出 `rvv_kernels.cpp`、`ime2_kernels.cpp`、`repack.cpp`、`spine_*`
   等），hunk 上下文全部对不上，`git apply` 必然失败。升级时需手工移植——在
   master 的 `ime.cpp` 摘掉两处 NORM/RMS_NORM case（共约 4 行）。
2. **升级后应先做不打补丁的 A/B**：由于 ggml norm 是一元算子、权重走独立 MUL，
   上游重写后的"纯归一化"内核在语义上有可能恰好是对的。正确姿势是升级后先
   原样编译上板验证输出，乱码再摘 case——遵循项目"上游半年 re-pin 一次并回归
   验证"的既定纪律（changelog 2026-09-03）。

## 6. 作为项目创新点的定位建议

这条修复适合写进创新点，但要摆对位置：

- **定位**：正确性排雷 + 硅后缺陷软件规避，**不是性能优化**（它实际是牺牲
  可忽略的性能换正确性；包装成加速点会被评委戳穿）
- **讲法**：芯片勘误软件规避（errata workaround）+ 软硬件协同验证能力
  （x86 参考对比、逐算子摘除定位），对 IC 专业项目尤其切题
- **证据链**：补丁原文、修复前后输出对比、旧内核中 `p_gamma_data = nullptr`
  硬编码的代码片段（一锤定音的直接证据）
- **加强项**：上游至今未修，可将问题整理成 issue/PR 反馈 llama.cpp 社区；
  一旦被确认或合并，就从"自用补丁"升级为"被社区认可的贡献"

参考措辞：

> "在移植厂商 IME 加速栈过程中，通过输出交叉验证发现其 NORM/RMS_NORM 算子
> 实现忽略归一化权重（gamma/beta 指针硬编码为空），导致模型输出错乱；采用
> 逐算子摘除法定位后，以补丁方式摘除该算子的硬件路径并回退至参考实现，完成
> 硅后缺陷的软件规避，并将问题反馈上游社区。"

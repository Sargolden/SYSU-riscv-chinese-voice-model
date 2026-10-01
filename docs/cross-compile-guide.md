# 交叉编译完整教程（从零开始）

> 适用场景：一台全新的 x86-64 Linux 开发机 + 一块全新的 RISC-V 开发板，一步不跳的完整流程。
> 最后更新：2026-09-12（对应精简化后的代码，CLI 仅有 `--config` / `--vad` / `--manual`）。

## 0. 总览

```
克隆仓库 → 拉子模块 → 打补丁（仅 X60）→ 装交叉工具链 → 交叉编译
→ 下载模型 → 烧录板子系统 → 拷贝文件 → 板上放配置文件 → 运行
```

先确认目标板属于哪一类，后续每一步都按这一列走：

| 目标板 | BOARD | 工具链默认位置 / 前缀 | 板级 ini |
|--------|-------|----------------------|----------|
| MilkV Jupiter M1（SpacemiT X60） | `spacemit_x60`（默认） | `/opt/spacemit`，`riscv64-unknown-linux-gnu-` | `boards/spacemit_x60.ini` |
| VisionFive 2、HiFive Unmatched 等**无 RVV** 板 | `generic_riscv` | `/opt/riscv`，`riscv64-buildroot-linux-gnu-` | `boards/generic_riscv.ini` |
| K230、C908、P550 等**有 RVV 1.0** 板 | `generic_rvv_riscv` | 同上 `/opt/riscv` | `boards/generic_rvv_riscv.ini` |

> ⚠️ VisionFive 2（SiFive JH7110，U74 核）**没有向量扩展**，必须走 `generic_riscv`；
> 用 RVV 产物跑它会 SIGILL 崩溃。板上可用 `grep -i isa /proc/cpuinfo` 确认有无 `v`。

---

## 1. 开发机准备

### 1.1 基础软件包（Debian/Ubuntu）

```bash
sudo apt update
sudo apt install -y git cmake build-essential wget aria2 python3
```

要求 cmake ≥ 3.10。

### 1.2 克隆仓库 + 拉子模块

```bash
git clone <仓库地址>
cd SYSU-riscv-chinese-voice-model
git submodule update --init --recursive
```

5 个子模块（llama.cpp、sherpa-onnx、whisper.cpp、miniaudio、speexdsp）体量很大。
**不拉子模块，后面 cmake 一定报错。**

### 1.3 打补丁（按板卡和锁定依赖版本检查）

VF2 等无 RVV 板需要检查 `patches/llama-cpp-riscv-quants-non-rvv-guard.patch` 是否适用于当前 llama 提交以及是否已经应用；不能笼统跳过所有补丁。独立 VAD 诊断不构建 llama，可使用 `scripts/build_vad_diagnostics.sh`，详见 `03-VF2诊断版使用说明.md`。下面的 SpacemiT 专用补丁仅用于 X60。

```bash
cd third_party/llama.cpp && git apply ../../patches/llama-cpp-spacemit-ime.patch
cd ../sherpa-onnx && git apply ../../patches/sherpa-onnx-spacemit-ep-env.patch
cd ../..
```

- 第一个：修复 SpacemiT IME 路径下 NORM/RMS_NORM 算子忽略归一化权重的**正确性 bug**
  （不打则 X60 上 LLM 输出错乱，详见 `docs/ime-norm-patch-analysis.md`）
- 第二个：sherpa-onnx 透传 5 个 `SPACEMIT_EP_*` 调试环境变量（调优/排障用，可选）

子模块的本地修改无法随父仓库提交保存，所以以补丁形式存放在 `patches/`，
每次全新克隆后都需要重新 apply。

### 1.4 安装交叉工具链（因板而异，最容易卡住的一步）

工具链不属于仓库，需要自行安装。

#### 情况 A：SpacemiT X60

安装 SpacemiT 官方交叉工具链（随 Bianbu OS 配套 SDK 发布）到 `/opt/spacemit`：

```bash
sudo mkdir -p /opt/spacemit
sudo tar xzf <spacemit-toolchain.tar.gz> -C /opt/spacemit --strip-components=1
```

验证（注意前缀是 `riscv64-unknown-linux-gnu-`）：

```bash
/opt/spacemit/bin/riscv64-unknown-linux-gnu-g++ --version
```

要求工具链根下存在 `sysroot/` 子目录（`boards/spacemit_x60.cmake` 强制要求）。

#### 情况 B：通用 RISC-V 板

推荐下载 Bootlin 预编译工具链（toolchains.bootlin.com），选 `riscv64-lp64d--glibc--stable`：

```bash
wget https://toolchains.bootlin.com/downloads/releases/toolchains/riscv64-lp64d/tarballs/riscv64-lp64d--glibc--stable-<版本>.tar.xz
sudo mkdir -p /opt/riscv
sudo tar xJf riscv64-lp64d--glibc--stable-*.tar.xz -C /opt/riscv --strip-components=1
```

注意实际前缀以 `bin/` 目录为准（可能是 `riscv64-linux-gnu-` 或
`riscv64-buildroot-linux-gnu-`），构建时用 `-DBOARD_TOOLCHAIN_PREFIX=` 指定。

**RVV 板额外检查**：GCC 必须 ≥ 13 才支持 `rv64gcv_zvfh`：

```bash
echo 'int main(){return 0;}' | /opt/riscv/bin/<前缀>-g++ -x c++ - -march=rv64gcv_zvfh -mabi=lp64d -o /tmp/t && echo OK
```

**glibc 兼容性**：工具链 sysroot 的 glibc 不能比板子系统的新，否则板上运行报
`GLIBC_2.xx not found`。板上查版本用 `ldd --version`。

#### 工具链装在非默认位置

不用改任何文件，构建时覆盖变量：

```bash
cmake -B build_riscv -DCMAKE_TOOLCHAIN_FILE=toolchain-riscv.cmake \
  -DBOARD=<板卡> -DTOOLCHAIN_ROOT=/你的路径 -DBOARD_TOOLCHAIN_PREFIX=<前缀>
cmake --build build_riscv -j$(nproc)
```

---

## 2. 交叉编译

### 2.1 一条命令

```bash
./scripts/build_riscv.sh                              # X60（默认）
BOARD=generic_riscv ./scripts/build_riscv.sh          # 无 RVV 通用板
BOARD=generic_rvv_riscv ./scripts/build_riscv.sh      # RVV 1.0 通用板
```

多板并存可指定构建目录：`BOARD=generic_riscv ./scripts/build_riscv.sh build_vf2`。

脚本只封装了两步：`cmake -B <目录> -DCMAKE_TOOLCHAIN_FILE=toolchain-riscv.cmake -DBOARD=<板卡>`
+ `cmake --build -j`。

### 2.2 背后发生了什么（报错时对照排查）

1. `toolchain-riscv.cmake` 按 `BOARD` 加载 `boards/<BOARD>.cmake`，后者指定编译器路径、
   `-march`（如 `rv64gcv_zvfh`）、sysroot 和 `BOARD_ENABLE_*` 后端开关
2. 根 `CMakeLists.txt` 据此配置三个推理引擎：
   - **llama.cpp**：按开关启用 `GGML_RVV`、SpacemiT IME（仅 X60）
   - **sherpa-onnx**：编译 C API。**X60 会联网下载 SpacemiT ORT 2.0.1**（厂商定制
     onnxruntime）；通用板下载官方纯 CPU 版 onnxruntime。**首次构建必须联网**
   - **speexdsp**：只挑 3 个源文件编成最小 AEC 静态库

> 注意：仓库根目录的 `spacemit-ort/` 是 2.0.2 版，构建**不会使用它**（sherpa-onnx
> 的 cmake 写死下载 2.0.1），别被迷惑。

### 2.3 离线环境

提前在联网机器下载对应压缩包，放到仓库根目录 / `~/Downloads/` / `/tmp/` 之一，
文件名必须一字不差：

- X60：`spacemit-ort.riscv64.2.0.1.tar.gz`
- 通用板：`onnxruntime-linux-riscv64-glibc2_17-Release-1.14.1.zip`

### 2.4 确认产物

```
build_riscv/
├── voice_bot    ← 可执行文件
└── lib/         ← 运行时依赖的 .so（X60 含 libonnxruntime.so + libspacemit_ep.so）
```

`voice_bot` 的 RPATH 已设为 `$ORIGIN/lib`，**部署时 `lib/` 必须和可执行文件保持相对位置一起拷**。

```bash
file build_riscv/voice_bot
# 应输出: ELF 64-bit LSB pie executable, UCB RISC-V, ...
```

---

## 3. 下载模型

模型不入 git，四个都要：

```bash
mkdir -p models && cd models

# ASR: SenseVoice int8（约 229MB）
aria2c -x 4 -s 4 https://hf-mirror.com/csukuangfj/sherpa-onnx-sense-voice-zh-en-ja-ko-yue-int8-2024-07-17/resolve/main/sherpa-onnx-sense-voice-zh-en-ja-ko-yue-int8-2024-07-17.tar.bz2
tar xvf sherpa-onnx-sense-voice-zh-en-ja-ko-yue-int8-2024-07-17.tar.bz2

# LLM: Qwen3-1.7B Q4_0（约 1GB；低端板可换 Qwen3-0.8B，记得同步改 ini）
aria2c -x 16 -s 16 https://huggingface.co/Qwen/Qwen3-1.7B-GGUF/resolve/main/Qwen3-1.7B-Q4_0.gguf

# TTS: icefall VITS（约 204MB）
wget https://github.com/k2-fsa/sherpa-onnx/releases/download/tts-models/vits-icefall-zh-aishell3.tar.bz2
tar xvf vits-icefall-zh-aishell3.tar.bz2

# VAD: Silero（只有几 MB，容易漏！代码中路径硬编码为 ../models/silero_vad.onnx）
wget https://github.com/k2-fsa/sherpa-onnx/releases/download/asr-models/silero_vad.onnx
```

---

## 4. 开发板准备与部署

### 4.1 烧录操作系统

| 板子 | 系统 |
|------|------|
| MilkV Jupiter M1 | BianbuOS 2.0（SpacemiT 官网镜像，Titan Flasher 或 dd 烧写） |
| VisionFive 2 | StarFive 官方 Debian 镜像（烧 SD 卡） |
| K230 | 嘉楠官方 SDK 镜像 |

烧完启动，接串口或 HDMI+键盘完成首次配置（联网、开 ssh）。

### 4.2 板上基础检查

```bash
uname -m                    # 应为 riscv64
grep -i isa /proc/cpuinfo   # 确认有无 "v"（RVV），决定用哪个 BOARD 的产物
ldd --version               # glibc 版本须 ≥ 工具链 sysroot 编译目标
arecord -L                  # 录音设备名（如 plughw:CARD=UACDemoV10）
aplay -L                    # 播放设备名
```

### 4.3 拷贝到板上

```bash
# 开发机上执行
scp -r build_riscv/voice_bot build_riscv/lib models config boards \
    root@<板子IP>:/root/voice_bot/
```

板子没网就用 U 盘/串口 rz，内容一样。

### 4.4 板上配置并运行

程序从**当前工作目录**读 `config/default.ini`：

```bash
cd /root/voice_bot
cp boards/spacemit_x60.ini config/default.ini     # X60
# cp boards/generic_riscv.ini config/default.ini   # 通用板

# 若 4.2 查到的声卡名与 ini 不一致，编辑 config/default.ini 修改
# audio.capture_device / audio.playback_device

./voice_bot            # VAD 模式：直接说话
./voice_bot --manual   # 手动模式：按住空格说话，松开送识别
```

看到 `System Fully Ready!` 即成功。所有调优参数（模型路径、线程数、provider、
绑核等）都在 ini 里；命令行只有 `--config` / `--vad` / `--manual` 三个开关。

---

## 5. 不同情况速查

| 情况 | 做法 |
|------|------|
| X60 | 打补丁 → `/opt/spacemit` 工具链 → 默认 `build_riscv.sh` → `spacemit_x60.ini` |
| 无 RVV 板（VisionFive 2 等） | 不打补丁 → `/opt/riscv` → `BOARD=generic_riscv` → `generic_riscv.ini` |
| RVV 1.0 板（K230 等） | 不打补丁 → GCC≥13 工具链 → `BOARD=generic_rvv_riscv` → `generic_rvv_riscv.ini` |
| 工具链不在默认路径 | cmake 加 `-DTOOLCHAIN_ROOT=... -DBOARD_TOOLCHAIN_PREFIX=...` |
| 开发机/板子没网 | 预下载 onnxruntime 压缩包放仓库根或 `/tmp`；模型用 U 盘拷 |
| 板上 glibc 太老 | 换更老版本的交叉工具链重新编译 |
| 全新板卡（列表没有） | 复制一对最接近的 `boards/*.cmake` + `boards/*.ini` 改名改参数，无需动 CMakeLists 和源码 |
| 先在 PC 上验证 | `./scripts/build_x86.sh`，产物 `build/voice_bot` 本机直接跑 |

## 6. 最常见的坑

1. 忘了拉子模块 → cmake 报子模块目录为空
2. X60 忘了打补丁 → 能编译但 LLM 输出错乱（IME NORM bug）
3. 首次构建没联网 → sherpa-onnx 下载 onnxruntime 失败
4. 板上只拷了 `voice_bot` 没拷 `lib/` → 运行时找不到 `libonnxruntime.so`
5. 板上没放 `config/default.ini` → 走代码默认值，模型路径大概率不对
6. 拿 RVV 产物跑 VisionFive 2 → SIGILL（VF2 无向量扩展，必须用 `generic_riscv`）
7. 板上声卡设备名和 ini 对不上 → 无录音/无声，用 `arecord -L` / `aplay -L` 核对

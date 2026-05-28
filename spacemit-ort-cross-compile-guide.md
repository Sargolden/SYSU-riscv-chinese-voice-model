# SpacemiT ORT 交叉编译完整流程

> 目标：在 x86 主机上交叉编译 Voice Bot，启用 SpacemiT 官方 ORT（RVV+IME 加速），部署到 MilkV Jupiter M1 (X60)

---

## 一、CMakeLists.txt 改动说明

改动极小，共 3 处：

### 1. sherpa-onnx 之前加 SpacemiT 配置（核心）

```cmake
if(TARGET_ARCH STREQUAL "riscv")
    set(SHERPA_ONNX_ENABLE_SPACEMIT ON CACHE BOOL "启用 SpacemiT ORT (RVV+IME 加速)" FORCE)
    set(BUILD_SHARED_LIBS ON CACHE BOOL "SpacemiT ORT 需要动态链接" FORCE)
endif()
```

- `SHERPA_ONNX_ENABLE_SPACEMIT=ON`：让 sherpa-onnx 使用 SpacemiT 版 ORT（含 `spacemit_ep`，自动检测 X60 启用 RVV+IME）
- `BUILD_SHARED_LIBS=ON`：SpacemiT ORT 只提供 `.so`，必须动态链接
- 放在 `add_subdirectory(third_party/sherpa-onnx)` 之前，不影响已处理的 llama.cpp / whisper.cpp

### 2. 可执行文件加 RPATH

```cmake
if(TARGET_ARCH STREQUAL "riscv")
    set_target_properties(voice_bot PROPERTIES
        BUILD_RPATH "${CMAKE_BINARY_DIR}/lib"
        INSTALL_RPATH "$ORIGIN/lib"
    )
endif()
```

- `$ORIGIN/lib` = 运行时在可执行文件同目录的 `lib/` 下找 `.so`
- 部署时把 `.so` 放到 `voice_bot` 旁边的 `lib/` 目录即可

### 3. 构建信息汇总加 SpacemiT 状态

纯显示，不影响编译。

---

## 二、前置准备

### 2.1 SpacemiT 工具链

确认已安装 SpacemiT 官方工具链（路径可能不同，按实际调整）：

```bash
ls /opt/spacemit/bin/riscv64-unknown-linux-gnu-g++
# 或
ls /opt/spacemit-k1/bin/riscv64-unknown-linux-gnu-g++
```

### 2.2 SpacemiT ORT 预编译包

从 GitHub 下载 SpacemiT 官方 ORT：

```bash
# 创建存放目录
mkdir -p ~/spacemit-ort && cd ~/spacemit-ort

# 下载 spacemit-com/onnxruntime v2.0.2 预编译包
# （URL 需根据实际 release 页面确认，以下是典型路径）
wget https://github.com/spacemit-com/onnxruntime/releases/download/v2.0.2/onnxruntime-linux-riscv64-spacemit-2.0.2.tar.gz
tar xzf onnxruntime-linux-riscv64-spacemit-2.0.2.tar.gz

# 确认关键文件存在
ls onnxruntime-linux-riscv64-spacemit-2.0.2/lib/
# 应看到：
#   libonnxruntime.so
#   libonnxruntime.so.1.17.0  (版本号可能不同)
#   libspacemit_ep.so
ls onnxruntime-linux-riscv64-spacemit-2.0.2/include/
# 应看到 onnxruntime_c_api.h 等头文件
```

> **注意**：如果 GitHub release 页面的包名/URL 不同，去 https://github.com/spacemit-com/onnxruntime/releases 查看实际下载链接。

### 2.3 sherpa-onnx 源码

确保 `third_party/sherpa-onnx` 是较新版本（2024 年 12 月之后的 commit），包含 SpacemiT 支持：

```bash
cd third_party/sherpa-onnx
git log --oneline -5
# 确认能看到 SpacemiT 相关的 cmake 文件
ls cmake/onnxruntime-linux-riscv64-spacemit.cmake
```

如果不存在，更新子模块：

```bash
cd third_party/sherpa-onnx
git pull origin master
```

---

## 三、交叉编译工具链文件

创建 `toolchain-riscv.cmake`（放在项目根目录）：

```cmake
# toolchain-riscv.cmake — SpacemiT X60 交叉编译工具链
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR riscv64)

# ====== 工具链路径（按实际安装位置修改） ======
set(SPACEMIT_TOOLCHAIN "/opt/spacemit")
set(CMAKE_C_COMPILER   "${SPACEMIT_TOOLCHAIN}/bin/riscv64-unknown-linux-gnu-gcc")
set(CMAKE_CXX_COMPILER "${SPACEMIT_TOOLCHAIN}/bin/riscv64-unknown-linux-gnu-g++")
set(CMAKE_AR           "${SPACEMIT_TOOLCHAIN}/bin/riscv64-unknown-linux-gnu-ar")
set(CMAKE_RANLIB       "${SPACEMIT_TOOLCHAIN}/bin/riscv64-unknown-linux-gnu-ranlib")
set(CMAKE_STRIP        "${SPACEMIT_TOOLCHAIN}/bin/riscv64-unknown-linux-gnu-strip")

# ====== sysroot ======
set(CMAKE_SYSROOT "${SPACEMIT_TOOLCHAIN}/riscv64-unknown-linux-gnu/sysroot")
set(CMAKE_FIND_ROOT_PATH "${CMAKE_SYSROOT}")

# ====== 编译标志 ======
# -march=rv64gcv_zvfh: 启用 RVV 1.0 + 半精度浮点向量
# -mabi=lp64d: 双精度浮点 ABI
set(CMAKE_C_FLAGS_INIT   "-march=rv64gcv_zvfh -mabi=lp64d")
set(CMAKE_CXX_FLAGS_INIT "-march=rv64gcv_zvfh -mabi=lp64d")

# ====== 搜索策略 ======
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)   # 主机上找编译工具
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)     # sysroot 里找库
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)     # sysroot 里找头文件
```

> **关键**：`-march=rv64gcv_zvfh` 启用 RVV 1.0 + Zvfh（半精度浮点向量），这是 SpacemiT ORT 利用向量加速的前提。

---

## 四、编译步骤

### 4.1 配置

```bash
# 在项目根目录
mkdir -p build-riscv && cd build-riscv

cmake .. \
    -DCMAKE_TOOLCHAIN_FILE=../toolchain-riscv.cmake \
    -DCMAKE_BUILD_TYPE=Release \
    -DGGML_RVV=ON
```

**CMake 输出中应看到：**

```
-- [架构检测] 检测到 RISC-V 架构: riscv64
-- [SpacemiT] 已启用 SpacemiT ORT 加速 (RVV+IME)
-- SpacemiT ORT: ON (RVV+IME 加速)
-- 动态链接: ON (libonnxruntime.so + libspacemit_ep.so)
```

**如果 CMake 报错找不到 SpacemiT ORT**，手动指定路径：

```bash
cmake .. \
    -DCMAKE_TOOLCHAIN_FILE=../toolchain-riscv.cmake \
    -DCMAKE_BUILD_TYPE=Release \
    -DGGML_RVV=ON \
    -DSHERPA_ONNX_SPACEMIT_ORT_DIR="$HOME/spacemit-ort/onnxruntime-linux-riscv64-spacemit-2.0.2"
```

> 变量名 `SHERPA_ONNX_SPACEMIT_ORT_DIR` 取决于 sherpa-onnx 版本，如果不对，查看 `third_party/sherpa-onnx/cmake/onnxruntime-linux-riscv64-spacemit.cmake` 中的变量定义。

### 4.2 编译

```bash
make -j$(nproc)
```

编译完成后确认产物：

```bash
ls -lh voice_bot
file voice_bot
# 应输出: ELF 64-bit LSB executable, UCB RISC-V, ...

# 检查动态库依赖
${SPACEMIT_TOOLCHAIN}/bin/riscv64-unknown-linux-gnu-readelf -d voice_bot | rg NEEDED
# 应看到 libonnxruntime.so, libspacemit_ep.so 等
```

---

## 五、部署到板子

### 5.1 目录结构

板子上建议的部署结构：

```
/opt/voice_bot/
├── voice_bot              # 可执行文件
├── lib/
│   ├── libonnxruntime.so      # SpacemiT ORT 核心
│   ├── libonnxruntime.so.1.17 # 版本符号链接（如有）
│   └── libspacemit_ep.so      # SpacemiT 硬件加速 EP
├── models/
│   ├── kokoro-multi-lang-v1.1/   # TTS 模型
│   │   ├── model.onnx            # 或 model.int8.onnx（INT8 量化版）
│   │   ├── tokens.txt
│   │   ├── voices.bin
│   │   └── lexicon.txt
│   ├── whisper-base/             # ASR 模型
│   └── qwen3-0.8b-q4/           # LLM 模型
└── asound.conf                   # ALSA 配置
```

### 5.2 传输文件

```bash
# 板子 IP（按实际修改）
BOARD_IP=192.168.1.100

# 创建目录
ssh root@${BOARD_IP} "mkdir -p /opt/voice_bot/lib"

# 传可执行文件
scp build-riscv/voice_bot root@${BOARD_IP}:/opt/voice_bot/

# 传 SpacemiT ORT 动态库
# 方式1: 从 SpacemiT ORT 预编译包
scp ~/spacemit-ort/onnxruntime-linux-riscv64-spacemit-2.0.2/lib/*.so* \
    root@${BOARD_IP}:/opt/voice_bot/lib/

# 方式2: 从 build 目录（如果 sherpa-onnx 自动下载了）
scp build-riscv/lib/*.so* root@${BOARD_IP}:/opt/voice_bot/lib/

# 传模型文件（首次）
scp -r models/ root@${BOARD_IP}:/opt/voice_bot/models/
```

### 5.3 板子上验证

```bash
ssh root@${BOARD_IP}

# 确认动态库能找到
cd /opt/voice_bot
ldd ./voice_bot
# 所有 .so 应显示路径，不应有 "not found"

# 如果 ldd 报 libonnxruntime.so not found，检查：
# 1. lib/ 目录下是否有 .so
# 2. RPATH 是否正确
readelf -d ./voice_bot | rg RPATH
# 应看到: $ORIGIN/lib

# 运行
./voice_bot
```

---

## 六、INT8 量化 + SpacemiT ORT 组合（终极加速）

INT8 量化模型 + SpacemiT ORT RVV 加速，预期 4-8x 加速（相比原始 FP32 标量路径）。

### 6.1 下载 INT8 模型

```bash
# kokoro-int8-multi-lang-v1.1 (109MB vs FP32 310MB)
# 从 sherpa-onnx 或 HuggingFace 下载
# 只需把 model.onnx 换成 model.int8.onnx，其他文件不变
```

### 6.2 代码修改

在 TTS 初始化代码中，把模型文件名从 `model.onnx` 改为 `model.int8.onnx`：

```cpp
// 之前
// config.model_config.kokoro.model = "/opt/voice_bot/models/kokoro/model.onnx";

// 改为
config.model_config.kokoro.model = "/opt/voice_bot/models/kokoro/model.int8.onnx";
```

或用 `access()` 做自动回退：

```cpp
const char* model_path = "/opt/voice_bot/models/kokoro/model.int8.onnx";
if (access(model_path, F_OK) != 0) {
    model_path = "/opt/voice_bot/models/kokoro/model.onnx";  // 回退到 FP32
}
config.model_config.kokoro.model = model_path;
```

---

## 七、常见问题排查

### Q1: CMake 找不到 SpacemiT ORT

```
CMake Error: Could not find onnxruntime for SpacemiT
```

**解决**：手动指定路径 `-DSHERPA_ONNX_SPACEMIT_ORT_DIR=...`，或检查 sherpa-onnx 版本是否支持 SpacemiT。

### Q2: 编译报 `cannot find -lonnxruntime`

**原因**：sherpa-onnx 没找到 SpacemiT ORT 的 `.so` 文件。

**解决**：确认 SpacemiT ORT 预编译包已解压，路径正确。检查 `cmake/onnxruntime-linux-riscv64-spacemit.cmake` 中的 `ONNXRUNTIME_LIB_DIR` 变量。

### Q3: 板子上运行报 `libonnxruntime.so: cannot open shared object file`

**原因**：`.so` 没部署到正确位置。

**解决**：
```bash
# 方法1: 放到 voice_bot 同目录的 lib/ 下（RPATH 方式）
mkdir -p /opt/voice_bot/lib && cp *.so* /opt/voice_bot/lib/

# 方法2: 放到系统库路径
cp *.so* /usr/lib/riscv64-linux-gnu/
ldconfig
```

### Q4: 板子上运行报 `spacemit_ep init failed` 或没有加速效果

**排查**：
```bash
# 确认 X60 向量扩展可用
cat /proc/cpuinfo | rg "isa"
# 应看到 rv64gcv 或 rv64imafdcv

# 确认 libspacemit_ep.so 已部署
ls -la /opt/voice_bot/lib/libspacemit_ep.so

# 检查 ORT 日志
export ORT_LOGGING_LEVEL=1  # 0=verbose, 1=info, 2=warning
./voice_bot
# 应看到类似 "SpacemiT EP enabled" 或 "RVV detected" 的日志
```

### Q5: llama.cpp 编译时用了错误的 -march

**原因**：工具链文件和 CMakeLists 的 march 冲突。

**解决**：CMakeLists 不做任何 march 设置（当前版本已正确处理），全部由 `toolchain-riscv.cmake` 控制。如果 llama.cpp 内部覆盖了 march，检查 `GGML_RVV=ON` 是否生效。

---

## 八、完整编译命令速查

```bash
# 1. 下载 SpacemiT ORT（首次）
mkdir -p ~/spacemit-ort && cd ~/spacemit-ort
wget https://github.com/spacemit-com/onnxruntime/releases/download/v2.0.2/onnxruntime-linux-riscv64-spacemit-2.0.2.tar.gz
tar xzf onnxruntime-linux-riscv64-spacemit-2.0.2.tar.gz

# 2. 配置
cd /path/to/voice-bot
rm -rf build-riscv && mkdir build-riscv && cd build-riscv
cmake .. \
    -DCMAKE_TOOLCHAIN_FILE=../toolchain-riscv.cmake \
    -DCMAKE_BUILD_TYPE=Release \
    -DGGML_RVV=ON

# 3. 编译
make -j$(nproc)

# 4. 部署
BOARD_IP=192.168.1.100
ssh root@${BOARD_IP} "mkdir -p /opt/voice_bot/lib"
scp voice_bot root@${BOARD_IP}:/opt/voice_bot/
scp ~/spacemit-ort/onnxruntime-linux-riscv64-spacemit-2.0.2/lib/*.so* \
    root@${BOARD_IP}:/opt/voice_bot/lib/

# 5. 板子上验证
ssh root@${BOARD_IP} "cd /opt/voice_bot && ldd ./voice_bot && ./voice_bot"
```

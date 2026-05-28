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
set(CMAKE_SYSROOT "${SPACEMIT_TOOLCHAIN}/sysroot")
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
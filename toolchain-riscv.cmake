# toolchain-spacemit.cmake
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR riscv64)

set(CMAKE_C_COMPILER   /opt/spacemit/bin/riscv64-unknown-linux-gnu-gcc)
set(CMAKE_CXX_COMPILER /opt/spacemit/bin/riscv64-unknown-linux-gnu-g++)

# 不要手动设置 march/mabi，Spacemit 工具链的默认值就是针对 X60 的
# set(CMAKE_C_FLAGS   "${CMAKE_C_FLAGS} -march=... -mabi=...")
# set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -march=... -mabi=...")

set(CMAKE_FIND_ROOT_PATH /opt/spacemit/sysroot)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)

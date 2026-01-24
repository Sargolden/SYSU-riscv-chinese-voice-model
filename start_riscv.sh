qemu-system-riscv64 \
-machine virt \
-nographic \
-m 2048 \
-smp 2 \
-bios /usr/lib/riscv64-linux-gnu/opensbi/generic/fw_jump.elf \
-kernel /usr/lib/u-boot/qemu-riscv64_smode/uboot.elf \
-device virtio-net-device,netdev=eth0 \
-netdev user,id=eth0,hostfwd=tcp::2222-:22 \
-drive file=ubuntu-22.04.5-preinstalled-server-riscv64+unmatched.img,format=raw,if=virtio

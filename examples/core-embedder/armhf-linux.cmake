# Example GNU armhf toolchain for a Linux build host with the target
# development libraries and QEMU user-mode emulator installed.
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR armv7l)
set(CMAKE_C_COMPILER arm-linux-gnueabihf-gcc)
set(CMAKE_CROSSCOMPILING_EMULATOR qemu-arm;-cpu;cortex-a8)

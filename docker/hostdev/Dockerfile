# Host development image: lifter (Python), native Linux x86-64 debug host, DXVK on lavapipe.
FROM debian:bookworm-slim
RUN apt-get update && apt-get install -y --no-install-recommends clang lld cmake ninja-build gdb make python3 python3-pip ca-certificates file binutils glslang-tools spirv-tools pkg-config git g++ libvulkan-dev mesa-vulkan-drivers vulkan-tools xvfb libx11-dev x11-utils imagemagick xz-utils unzip openjdk-17-jdk-headless && rm -rf /var/lib/apt/lists/*
RUN pip3 install --no-cache-dir --break-system-packages capstone==5.0.9 pefile==2024.8.26 unicorn==2.1.4 numpy

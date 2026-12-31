
***

# 🏗️ CODEOS: Building Guide
This guide covers how to compile CodeOS from source on your host machine, regardless of whether you are using Linux, macOS, or Windows. The build is host-agnostic: the kernel is compiled with `clang` for an explicit target, and generated files are recreated locally.

## ⚙️ Build Configuration
Before running `make`, you must configure your desired architecture and profile.

### 1. Setting Architecture & Profile
Use the `codeos` CLI tool to set your environment:
```sh
# Build the default desktop x86_64 image
./codeos build

# Build the minimal ARM64 image
CODEOS_ARCH=arm64 ./codeos build --profile minimal

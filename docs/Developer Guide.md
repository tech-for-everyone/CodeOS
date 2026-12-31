
# 🚀 CodeOS: The Independent Operating System
**(Main Developer Guide)**

Welcome to the central documentation hub for CodeOS! This guide serves as your primary resource, covering everything from compiling the kernel from source to deploying applications and running the OS in a virtual machine.

CodeOS is a modern, independent OS built from the ground up, featuring a custom kernel, a unified userspace environment, and a robust package management system.

---

## 🗺️ 🧭 Getting Started: The Big Picture

Before diving into the commands, understand what CodeOS is and where it's going. For a deep dive into the philosophy, architecture, and future vision, read the **[Roadmap & Core Concepts](./CODEOS_ROADMAP_AND_CORE.md)**.

### 🌟 Current State & Vision
CodeOS is currently focused on achieving a fully usable, production-ready system. Our roadmap is staged to ensure stability at every step [cite](#webcite-https%3A%2F%2F92dc8471-a605-43f7-9fa2-369b1e529d28).

*   **Goal:** Transition from a "buildable hobby kernel" to a fully usable OS.
*   **Key Focus:** Making the existing browser (OpenWeb) a reliable tool for everyday web navigation.

---

## 🏗️ 🛠️ Building CodeOS (The Host Workflow)

This section covers how to compile the OS from source on your machine. For detailed steps, read **[CODEOS_BUILDING_GUIDE.md](./CODEOS_BUILDING_GUIDE.md)**.

### 1. Configuring the Build
Set your desired architecture and profile:
```sh
# Build the default desktop x86_64 image
./codeos build

# Build the minimal ARM64 image
CODEOS_ARCH=arm64 ./codeos build --profile minimal
````
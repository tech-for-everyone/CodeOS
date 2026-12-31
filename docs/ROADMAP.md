
***

### 📄 2. `CODEOS_ROADMAP_AND_CORE.md` (Architecture & Vision)

This file explains the fundamental concepts of CodeOS.
# 🗺️ CodeOS: Roadmap & Core Concepts

This document defines the philosophy, architecture, and future direction of CodeOS.

## 🌟 Current State & Vision
CodeOS is currently focused on achieving a fully usable, production-ready system. Our roadmap is staged to ensure stability at every step [cite](#webcite-https%3A%2F%2F92dc8471-a605-43f7-9fa2-369b1e529d28).

*   **Goal:** Transition from a "buildable hobby kernel" to a fully usable OS.
*   **Key Focus:** Making the existing browser (OpenWeb) a reliable tool for everyday web navigation.

## ⚙️ Core Architecture
CodeOS is defined by its two primary kernel targets, both sharing a unified userspace contract:

1.  **`x86_64` (Full Kernel):** The default, feature-rich build, designed for desktop use.
2.  **`arm64` (Mobile/Embedded Kernel):** The staged port for mobile and embedded devices, often running the Zircon UI.

Both targets share the same root release identity and verification mechanisms [cite](#webcite-https%3A%2F%2F780bf1a5-e694-4407-a12c-8540a18dce40).

## 🛠️ Development Profiles
You can customize your build experience using configuration profiles. See **[CODEOS_DEVELOPER_GUIDE.md](./CODEOS_DEVELOPER_GUIDE.md)** for a full table, but here is a summary:

| Profile | Use Case | Description |
| :--- | :--- | :--- |
| `desktop` | **Default** | Full x86\_64 desktop experience. |
| `minimal` | CI/Testing | Small, serial-only image for quick builds and CI environments. |
| `developer` | Development | Desktop experience with increased RAM/CPU resources. |
| `server` | Backend/Cloud | Serial console, networking enabled, no graphical desktop. |
| `custom` | Advanced | No defaults — every setting must be explicitly configured. |

**Usage:**
*   `./codeos config` (Guided Wizard)
*   `./codeos config --profile minimal` (Switch profile)
*   `./codeos config --show` (View effective settings)

---
*This file links to:*
*   **[CODEOS_BUILDING_GUIDE.md](./CODEOS_BUILDING_GUIDE.md)**
*   **[CODEOS_APP_DEVELOPMENT.md](./CODEOS_APP_DEVELOPMENT.md)**
*   **[CODEOS_VIRTUALIZATION_GUIDE.md](./CODEOS_VIRTUALIZATION_GUIDE.md)**

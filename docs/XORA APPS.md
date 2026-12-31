
***

### 📄 5. `CODEOS_APP_DEVELOPMENT.md` (Application Lifecycle)

This file details the process of creating, compiling, and packaging userspace applications.


# 📦 CODEOS: Application Development
This guide details the complete lifecycle of a userspace application, from source code to deployable `.xora` archive.

## 📂 App Source Layout
Apps are placed in `pkgs/core/<name>/`. The structure must include:
```text
  pkgs/core/<name>/
  manifest.json    # Package metadata
  src/<name>.c     # The main application source file
```

## 📝 The Manifest (`manifest.json`)

This JSON file defines the package. Key fields include:

- `name` & `version`: Required identifiers.
- `install_path`: Where the binary goes in the root filesystem (e.g., `/bin/hello`).
- `dependencies`: List of required libraries (e.g., `["lib-c", "wm_protocol"]`).
- `source`: The subdirectory containing the source code (default: `"src/"`).

## 🛠️ The Build Workflow (The 4 Steps)

Follow these steps to take a source file and turn it into a deployable package:

1. Write the App: Create the directory and files (e.g., `hello.c`).
2. Register the App: Add the program name to `PROGRAMS` (in `kernel/userspace/Makefile`).
3. Build the Binary: Compile the executable:
    sh
    
    ```
    make -C kernel/userspace hello# Or build all:make -C kernel/userspace all
    ```
    
4. Package as `.xora`: Use the helper script to create the archive:
    sh
    
    ```
    # Option A: Package the built binary (Recommended)python3 scripts/build_xora_apps.py --app hello# Option B: Pack the source directory directlypython3 scripts/xora.py pack pkgs/core/hello --output hello.xora
    ```
    

---

_This file links to:_

- CODEOS_ROADMAP_AND_CORE.md
- CODEOS_PACKAGING_INSTALLATION.md
- [Building](BUILDING.md)
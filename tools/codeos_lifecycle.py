#!/usr/bin/env python3
"""CodeOS lifecycle helpers: configuration, build, run, doctor and install.

This module is the shared core behind the ``codeos`` command and the older
``codeos-cli`` entry point.  It is deliberately standard-library only so it
works on every host that can build CodeOS, including minimal Linux installs,
macOS and Termux.

Design rules
------------
* **Easy by default.**  A profile supplies a complete, working configuration;
  the user never has to edit a file to build, run or install.
* **Deep when asked.**  Every profile value can be overridden, either in
  ``codeos.toml``, through ``CODEOS_*`` environment variables or with CLI
  flags.  Precedence is CLI > environment > file > profile defaults.
* **Nothing destructive is implicit.**  Device writes always go through the
  same safety checks (system disk, mounted volumes, removable flag) and a
  typed confirmation unless ``--yes`` is given.
* **Dry runs are real.**  ``--dry-run`` prints the exact shell command that
  would run, including the environment it would receive.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import shlex
import shutil
import stat
import subprocess
import sys
import tempfile
import textwrap
from pathlib import Path

try:  # Python 3.11+
    import tomllib
except ModuleNotFoundError:  # pragma: no cover - exercised on old Pythons
    tomllib = None

REPO_DIR = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
CONFIG_NAME = "codeos.toml"


class ConfigError(Exception):
    """A configuration value is unknown or invalid."""


# ─────────────────────────────────────────────────────────────────────────────
# Profiles: the "easy" half of the system
# ─────────────────────────────────────────────────────────────────────────────

PROFILES = {
    "desktop": {
        "arch": "x86_64",
        "jobs": "auto",
        "build.rust": True,
        "build.ace": True,
        "build.clean": False,
        "run.memory": "12G",
        "run.cpus": 4,
        "run.display": "gui",
        "run.accel": "auto",
        "run.network": True,
        "run.usb": True,
        "run.skip_build": False,
        "run.disk": "",
        "install.kind": "persistent",
        "install.size_mb": 512,
        "install.boot_size_mb": 128,
        "install.data": True,
        "install.output": "codeos-installed.img",
        "install.boot_timeout": 5,
        "install.serial": True,
        "install.verify": True,
        "install.hostname": "codeos",
        "install.locale": "en_US",
    },
    "minimal": {
        "arch": "x86_64",
        "jobs": "auto",
        "build.rust": False,
        "build.ace": True,
        "build.clean": False,
        "run.memory": "2G",
        "run.cpus": 2,
        "run.display": "serial",
        "run.accel": "auto",
        "run.network": False,
        "run.usb": False,
        "run.skip_build": False,
        "run.disk": "",
        "install.kind": "persistent",
        "install.size_mb": 128,
        "install.boot_size_mb": 96,
        "install.data": False,
        "install.output": "codeos-installed.img",
        "install.boot_timeout": 3,
        "install.serial": True,
        "install.verify": True,
        "install.hostname": "codeos",
        "install.locale": "en_US",
    },
    "developer": {
        "arch": "x86_64",
        "jobs": "auto",
        "build.rust": True,
        "build.ace": True,
        "build.clean": False,
        "run.memory": "16G",
        "run.cpus": 8,
        "run.display": "gui",
        "run.accel": "auto",
        "run.network": True,
        "run.usb": True,
        "run.skip_build": False,
        "run.disk": "",
        "install.kind": "persistent",
        "install.size_mb": 1024,
        "install.boot_size_mb": 128,
        "install.data": True,
        "install.output": "codeos-installed.img",
        "install.boot_timeout": 5,
        "install.serial": True,
        "install.verify": True,
        "install.hostname": "codeos-dev",
        "install.locale": "en_US",
    },
    "server": {
        "arch": "x86_64",
        "jobs": "auto",
        "build.rust": True,
        "build.ace": False,
        "build.clean": False,
        "run.memory": "2G",
        "run.cpus": 2,
        "run.display": "serial",
        "run.accel": "auto",
        "run.network": True,
        "run.usb": False,
        "run.skip_build": False,
        "run.disk": "",
        "install.kind": "persistent",
        "install.size_mb": 256,
        "install.boot_size_mb": 128,
        "install.data": True,
        "install.output": "codeos-installed.img",
        "install.boot_timeout": 3,
        "install.serial": True,
        "install.verify": True,
        "install.hostname": "codeos",
        "install.locale": "en_US",
    },
    # `custom` intentionally has no defaults beyond the schema; every value
    # must come from the file, the environment or the command line.
    "custom": {},
}

PROFILE_NOTES = {
    "desktop": "full x86_64 desktop (recommended)",
    "minimal": "small, serial-only image for old machines and CI",
    "developer": "desktop with more RAM/CPUs for building and testing",
    "server": "serial console, no desktop, networking enabled",
    "custom": "start from explicit values only",
}

# Canonical keys, their type and a validator.  Keeping the schema in one place
# is what lets `codeos config --show`, validation and the docs stay honest.
SCHEMA = {
    "profile": ("choice", tuple(PROFILES)),
    "arch": ("choice", ("x86_64", "arm64")),
    "jobs": ("jobs", None),
    "build.rust": ("bool", None),
    "build.ace": ("bool", None),
    "build.clean": ("bool", None),
    "run.memory": ("memory", None),
    "run.cpus": ("int", (1, 256)),
    "run.display": ("choice", ("gui", "serial")),
    "run.accel": ("choice", ("auto", "kvm", "tcg")),
    "run.network": ("bool", None),
    "run.usb": ("bool", None),
    "run.skip_build": ("bool", None),
    "run.disk": ("path", None),
    "install.kind": ("choice", ("persistent", "live")),
    "install.size_mb": ("int", (64, 1000000)),
    "install.boot_size_mb": ("int", (48, 8192)),
    "install.data": ("bool", None),
    "install.output": ("path", None),
    "install.boot_timeout": ("int", (0, 600)),
    "install.serial": ("bool", None),
    "install.verify": ("bool", None),
    "install.hostname": ("hostname", None),
    "install.locale": ("str", None),
}

KEY_ALIASES = {
    "memory": "run.memory",
    "ram": "run.memory",
    "cpus": "run.cpus",
    "cpu": "run.cpus",
    "display": "run.display",
    "accel": "run.accel",
    "network": "run.network",
    "net": "run.network",
    "usb": "run.usb",
    "rust": "build.rust",
    "ace": "build.ace",
    "jobs": "jobs",
    "arch": "arch",
    "profile": "profile",
    "disk": "run.disk",
    "size": "install.size_mb",
    "output": "install.output",
    "hostname": "install.hostname",
    "locale": "install.locale",
    "data": "install.data",
    "serial": "install.serial",
    "timeout": "install.boot_timeout",
    "verify": "install.verify",
    "kind": "install.kind",
    "clean": "build.clean",
}

ENV_KEYS = {
    "CODEOS_PROFILE": "profile",
    "CODEOS_ARCH": "arch",
    "CODEOS_JOBS": "jobs",
    "CODEOS_MEMORY": "run.memory",
    "CODEOS_CPUS": "run.cpus",
    "CODEOS_DISPLAY": "run.display",
    "CODEOS_ACCEL": "run.accel",
    "CODEOS_NETWORK": "run.network",
    "CODEOS_USB": "run.usb",
    "CODEOS_RUST": "build.rust",
    "CODEOS_ACE": "build.ace",
    "CODEOS_DISK": "run.disk",
}

BOOL_WORDS = {
    "1": True, "true": True, "yes": True, "on": True,
    "0": False, "false": False, "no": False, "off": False,
}


def canonical_key(key):
    key = key.strip()
    return KEY_ALIASES.get(key, key)


def validate(key, value):
    """Coerce and validate one value, returning the canonical Python type."""
    if key not in SCHEMA:
        raise ConfigError(
            "unknown configuration key %r\nKnown keys: %s"
            % (key, ", ".join(sorted(SCHEMA)))
        )
    kind, extra = SCHEMA[key]
    if kind == "bool":
        if isinstance(value, bool):
            return value
        word = str(value).strip().lower()
        if word not in BOOL_WORDS:
            raise ConfigError("%s expects true/false (got %r)" % (key, value))
        return BOOL_WORDS[word]
    if kind == "int":
        try:
            number = int(str(value), 10)
        except ValueError:
            raise ConfigError("%s expects an integer (got %r)" % (key, value))
        low, high = extra
        if not low <= number <= high:
            raise ConfigError("%s must be between %d and %d" % (key, low, high))
        return number
    if kind == "jobs":
        word = str(value).strip().lower()
        if word in ("auto", "", "0"):
            return "auto"
        try:
            number = int(word, 10)
        except ValueError:
            raise ConfigError("jobs expects 'auto' or a positive integer")
        if number < 1 or number > 512:
            raise ConfigError("jobs must be between 1 and 512")
        return number
    if kind == "memory":
        word = str(value).strip().upper()
        if not re.fullmatch(r"[1-9][0-9]*[MGT]", word):
            raise ConfigError("memory expects a size such as 2G, 12G or 512M")
        return word
    if kind == "choice":
        word = str(value).strip().lower()
        aliases = {
            "x86-64": "x86_64", "amd64": "x86_64", "x64": "x86_64",
            "aarch64": "arm64", "arm": "arm64",
        }
        word = aliases.get(word, word)
        if word not in extra:
            raise ConfigError("%s must be one of: %s" % (key, ", ".join(extra)))
        return word
    if kind == "hostname":
        word = str(value).strip().lower()
        if not re.fullmatch(r"[a-z0-9]([a-z0-9-]*[a-z0-9])?", word):
            raise ConfigError(
                "hostname may contain lowercase letters, digits and inner '-'"
            )
        return word
    if kind == "path":
        return str(value).strip()
    if kind == "str":
        word = str(value).strip()
        if not word:
            raise ConfigError("%s may not be empty" % key)
        return word
    raise ConfigError("internal error: unhandled schema kind %r" % kind)


def _flatten(mapping, prefix=""):
    for key, value in mapping.items():
        full = "%s.%s" % (prefix, key) if prefix else str(key)
        if isinstance(value, dict):
            for item in _flatten(value, full):
                yield item
        else:
            yield full, value


def _parse_toml_fallback(text):
    """Minimal TOML reader for the subset CodeOS writes.

    Python 3.11+ uses ``tomllib``.  This fallback keeps the CLI usable on
    older hosts (and on Termux) without pulling in a dependency.  It handles
    sections, comments, quoted strings and booleans/integers.
    """
    data = {}
    section = data
    for raw in text.splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        if line.startswith("[") and line.endswith("]"):
            name = line[1:-1].strip()
            if not name:
                raise ConfigError("empty TOML section")
            section = data
            for part in name.split("."):
                section = section.setdefault(part, {})
            continue
        if "=" not in line:
            raise ConfigError("cannot parse line: %s" % raw)
        key, value = line.split("=", 1)
        key = key.strip().strip('"')
        value = value.split(" #", 1)[0].strip()
        if value.startswith('"') and value.endswith('"'):
            value = value[1:-1]
        elif value.lower() in BOOL_WORDS:
            value = BOOL_WORDS[value.lower()]
        else:
            try:
                value = int(value, 10)
            except ValueError:
                pass
        section[key] = value
    return data


def read_toml(path):
    if not os.path.exists(path):
        return {}
    with open(path, "r", encoding="utf-8") as handle:
        text = handle.read()
    if tomllib is not None:
        try:
            return tomllib.loads(text)
        except Exception as exc:
            raise ConfigError("%s: %s" % (path, exc))
    return _parse_toml_fallback(text)


def _toml_value(value):
    if isinstance(value, bool):
        return "true" if value else "false"
    if isinstance(value, int):
        return str(value)
    return '"%s"' % str(value).replace('"', '\\"')


def format_toml(values, header=None):
    """Render flat dotted keys back into readable sectioned TOML."""
    top = []
    groups = {}
    for key in sorted(values):
        if "." not in key:
            top.append(key)
        else:
            section, leaf = key.split(".", 1)
            groups.setdefault(section, {})[leaf] = values[key]

    lines = []
    if header:
        for line in header.strip().splitlines():
            lines.append("# " + line if line else "#")
        lines.append("")
    for key in top:
        lines.append("%s = %s" % (key, _toml_value(values[key])))
    for section in sorted(groups):
        if lines:
            lines.append("")
        lines.append("[%s]" % section)
        for leaf in sorted(groups[section]):
            lines.append("%s = %s" % (leaf, _toml_value(groups[section][leaf])))
    return "\n".join(lines).rstrip() + "\n"


class Config:
    """A CodeOS configuration with profile defaults and explicit overrides."""

    def __init__(self, repo=REPO_DIR, path=None, environ=None):
        self.repo = os.path.abspath(repo)
        self.environ = dict(os.environ if environ is None else environ)
        self.path = path or self.environ.get("CODEOS_CONFIG") or os.path.join(
            self.repo, CONFIG_NAME
        )
        self.values = {}
        self.load()

    def load(self):
        raw = read_toml(self.path)
        flat = dict(_flatten(raw))
        # Accept a top-level [codeos] wrapper as well as bare keys.
        if "codeos" in raw and isinstance(raw["codeos"], dict):
            flat.update(_flatten(raw["codeos"]))
        self.values = {
            canonical_key(key): value for key, value in flat.items()
        }
        for key, value in list(self.values.items()):
            self.values[key] = validate(key, value)
        profile = self.values.get("profile", "desktop")
        if profile not in PROFILES:
            raise ConfigError(
                "unknown profile %r (choose from %s)"
                % (profile, ", ".join(PROFILES))
            )

    @property
    def profile(self):
        return self.values.get("profile", "desktop")

    def resolve(self, cli=None):
        cli = cli or {}
        profile = (self.environ.get("CODEOS_PROFILE")
                   or self.values.get("profile", "desktop"))
        if cli.get("profile"):
            profile = cli["profile"]
        profile = validate("profile", profile)
        effective = dict(PROFILES[profile])
        effective["profile"] = profile
        for key, value in self.values.items():
            if key != "profile":
                effective[key] = value
        for env_name, key in ENV_KEYS.items():
            if env_name in self.environ:
                effective[key] = validate(key, self.environ[env_name])
        for key, value in cli.items():
            if key != "profile" and value is not None:
                effective[key] = validate(key, value)
        missing = [key for key in SCHEMA if key != "profile" and key not in effective]
        if missing:
            raise ConfigError(
                "profile %r needs explicit values for: %s\n"
                "Set them with `codeos config --set key=value` or pick a "
                "profile that supplies defaults." % (profile, ", ".join(missing))
            )
        if effective.get("jobs") == "auto":
            effective["jobs"] = max(1, os.cpu_count() or 1)
        return effective

    def save(self, updates=None, force=False):
        values = dict(self.values)
        if updates:
            for key, value in updates.items():
                key = canonical_key(key)
                values[key] = validate(key, value)
        if not os.path.exists(self.path) and not force:
            # still write: this is the explicit "save my config" action
            pass
        text = format_toml(
            values,
            header=(
                "CodeOS configuration\n"
                "Generated by `codeos config`. Profile defaults apply to any\n"
                "key not listed here; set a key to pin it explicitly."
            ),
        )
        parent = os.path.dirname(os.path.abspath(self.path))
        if parent:
            os.makedirs(parent, exist_ok=True)
        temp = self.path + ".tmp"
        with open(temp, "w", encoding="utf-8") as handle:
            handle.write(text)
        os.replace(temp, self.path)
        self.values = values
        return self.path


# ─────────────────────────────────────────────────────────────────────────────
# Host discovery and commands
# ─────────────────────────────────────────────────────────────────────────────

def repo_version(repo=REPO_DIR):
    values = {}
    path = os.path.join(repo, "version")
    try:
        with open(path, "r", encoding="utf-8") as handle:
            for line in handle:
                if "=" in line and not line.lstrip().startswith("#"):
                    key, value = line.split("=", 1)
                    values[key.strip()] = value.strip().strip('"')
    except OSError:
        pass
    return values.get("CODEOS_VERSION", "dev"), values.get("CODEOS_CODENAME", "")


def _run(command, **kwargs):
    return subprocess.run(command, **kwargs)


def _print_command(command, env=None):
    prefix = ""
    if env:
        changes = {
            key: value for key, value in env.items()
            if os.environ.get(key) != str(value)
        }
        if changes:
            prefix = " ".join(
                "%s=%s" % (key, shlex.quote(str(value)))
                for key, value in sorted(changes.items())
            ) + " "
    print("    " + prefix + shlex.join(str(part) for part in command))


def build_env(config):
    env = dict(os.environ)
    env["ARCH"] = config["arch"]
    env["JOBS"] = str(config["jobs"])
    env["USE_RUST"] = "1" if config["build.rust"] else "0"
    env["ACE_BUILD"] = "1" if config["build.ace"] else "0"
    if config["arch"] == "arm64":
        env.setdefault("ARM64_UI", "codeos")
    return env


def build_command(config, repo=REPO_DIR):
    jobs = ["-j", str(config["jobs"])]
    if config["arch"] == "arm64":
        return ["make", "-C", os.path.join(repo, "kernel"), "ARCH=arm64"] + jobs + ["all"]
    return ["make"] + jobs + ["kernel", "codeos-1.0.iso"]


def clean_command(repo=REPO_DIR):
    return ["make", "-C", repo, "clean"]


def run_command(config, repo=REPO_DIR):
    """Build the run.sh invocation.  run.sh owns the QEMU arguments."""
    command = [
        os.path.join(repo, "run.sh"),
        "-a", config["arch"],
        "-m", config["run.memory"],
        "-c", str(config["run.cpus"]),
    ]
    if config["run.display"] == "serial":
        command.append("-n")
    if config["run.skip_build"]:
        command.append("-s")
    if config["arch"] == "arm64" and config.get("arm64_ui") == "zircon":
        command.append("-z")
    return command


def run_env(config):
    env = {}
    env["CODEOS_ACCEL"] = config["run.accel"]
    env["CODEOS_NETWORK"] = "1" if config["run.network"] else "0"
    env["CODEOS_USB"] = "1" if config["run.usb"] else "0"
    env["CODEOS_ARCH"] = config["arch"]
    if config.get("run.disk"):
        env["CODEOS_DISK"] = os.path.expanduser(config["run.disk"])
    return env


# ─────────────────────────────────────────────────────────────────────────────
# Doctor
# ─────────────────────────────────────────────────────────────────────────────

PACKAGE_MANAGERS = {
    "pacman": {
        "base": "base-devel git make clang lld python rust xorriso mtools parted e2fsprogs qemu-system-x86",
        "arm64": "base-devel git make clang lld python rust xorriso mtools parted e2fsprogs qemu-system-aarch64",
        "command": ["sudo", "pacman", "-S", "--needed", "--noconfirm"],
    },
    "apt-get": {
        "base": "build-essential git make clang lld python3 cargo xorriso mtools parted e2fsprogs qemu-system-x86",
        "arm64": "build-essential git make clang lld python3 cargo xorriso mtools parted e2fsprogs qemu-system-arm",
        "command": ["sudo", "apt-get", "install", "-y"],
    },
    "dnf": {
        "base": "gcc gcc-c++ make clang lld python3 cargo xorriso mtools parted e2fsprogs qemu-system-x86",
        "arm64": "gcc gcc-c++ make clang lld python3 cargo xorriso mtools parted e2fsprogs qemu-system-aarch64",
        "command": ["sudo", "dnf", "install", "-y"],
    },
    "zypper": {
        "base": "gcc gcc-c++ make clang lld python3 cargo xorriso mtools parted e2fsprogs qemu-x86",
        "arm64": "gcc gcc-c++ make clang lld python3 cargo xorriso mtools parted e2fsprogs qemu-arm",
        "command": ["sudo", "zypper", "install", "-y"],
    },
    "apk": {
        "base": "build-base git make clang lld python3 cargo xorriso mtools parted e2fsprogs qemu-system-x86_64",
        "arm64": "build-base git make clang lld python3 cargo xorriso mtools parted e2fsprogs qemu-system-aarch64",
        "command": ["sudo", "apk", "add"],
    },
}

REQUIRED_TOOLS = [
    ("make", "build"),
    ("clang", "build"),
    ("clang++", "build"),
    ("g++", "build"),
    ("python3", "build"),
    ("xorriso", "build"),
]

INSTALL_TOOLS = [
    ("parted", "persistent install"),
    ("mformat", "persistent install"),
    ("mmd", "persistent install"),
    ("mcopy", "persistent install"),
    ("dd", "USB writes"),
]

OPTIONAL_TOOLS = [
    ("cargo", "Rust OpenWeb/Windowland backend"),
    ("qemu-system-x86_64", "x86_64 boot"),
    ("qemu-system-aarch64", "arm64 boot"),
    ("dtc", "Raspberry Pi device trees"),
]


def detect_package_manager():
    for name in ("pacman", "apt-get", "dnf", "zypper", "apk"):
        if shutil.which(name):
            return name
    return None


def _linker_ok(arch):
    if arch == "arm64":
        return bool(shutil.which("ld.lld") or shutil.which("ld"))
    helper = os.path.join(REPO_DIR, "scripts", "find_x86_64_ld.sh")
    if os.path.isfile(helper):
        try:
            result = subprocess.run(
                ["bash", helper], capture_output=True, text=True, timeout=20
            )
            return result.returncode == 0 and bool(result.stdout.strip())
        except (OSError, subprocess.SubprocessError):
            pass
    return bool(shutil.which("ld.lld") or shutil.which("x86_64-elf-ld"))


def doctor_rows(arch="x86_64"):
    rows = []

    def add(name, purpose, required, present):
        rows.append(
            {
                "name": name,
                "purpose": purpose,
                "required": required,
                "present": bool(present),
            }
        )

    for name, purpose in REQUIRED_TOOLS:
        add(name, purpose, True, shutil.which(name))
    add("linker", "kernel link (ld.lld or x86_64-elf-ld)", True, _linker_ok(arch))
    for name, purpose in INSTALL_TOOLS:
        add(name, purpose, True, shutil.which(name))
    add(
        "mke2fs",
        "persistent data partition (recommended)",
        False,
        shutil.which("mke2fs") or shutil.which("mkfs.ext2"),
    )
    for name, purpose in OPTIONAL_TOOLS:
        if name.startswith("qemu-") and not name.endswith(arch):
            required = False
        else:
            required = name == "qemu-system-%s" % (
                "aarch64" if arch == "arm64" else "x86_64"
            )
        add(name, purpose, required, shutil.which(name))
    return rows


def install_hint(arch="x86_64"):
    manager = detect_package_manager()
    if manager is None:
        return None
    spec = PACKAGE_MANAGERS[manager]
    packages = spec["base"] if arch == "x86_64" else spec["arm64"]
    return spec["command"] + packages.split()


def print_doctor(arch="x86_64", fix=False):
    rows = doctor_rows(arch)
    missing_required = [row for row in rows if row["required"] and not row["present"]]
    missing_any = [row for row in rows if not row["present"]]

    print("CodeOS host check")
    print("=" * 64)
    for row in rows:
        if row["present"]:
            status = "ok"
        elif row["required"]:
            status = "MISSING"
        else:
            status = "optional"
        print("  [%-8s] %-22s %s" % (status, row["name"], row["purpose"]))

    hint = install_hint(arch)
    if missing_any:
        print()
        if hint:
            print("Install the host tools with:")
            print("    " + shlex.join(hint))
        else:
            print("No supported package manager detected.")
            print("Install: make, clang, a C++ compiler, python3, xorriso,")
            print("mtools, parted, e2fsprogs and QEMU for your platform.")
        if missing_required:
            print()
            print("Required tools are still missing; `codeos build` will fail.")
        else:
            print()
            print("Only optional tools are missing; the default build can proceed.")

    if fix and missing_any:
        if not hint:
            return 1
        print()
        print("Running: " + shlex.join(hint))
        return subprocess.run(hint).returncode
    return 1 if missing_required else 0


# ─────────────────────────────────────────────────────────────────────────────
# Device discovery and safety
# ─────────────────────────────────────────────────────────────────────────────

def list_devices():
    """Return a list of whole block devices with the metadata we can get."""
    devices = []
    if shutil.which("lsblk"):
        try:
            result = subprocess.run(
                ["lsblk", "-J", "-dpno", "NAME,SIZE,MODEL,RM,TRAN,TYPE"],
                capture_output=True, text=True, timeout=20,
            )
            if result.returncode == 0:
                data = json.loads(result.stdout or "{}")
                for item in data.get("blockdevices", []):
                    name = item.get("name")
                    if not name:
                        continue
                    devices.append(
                        {
                            "path": name,
                            "size": item.get("size") or "?",
                            "model": (item.get("model") or "").strip(),
                            "removable": item.get("rm") in (True, "1", 1),
                            "transport": (item.get("tran") or "").strip(),
                            "type": item.get("type") or "disk",
                        }
                    )
                return devices
        except (OSError, subprocess.SubprocessError, ValueError):
            pass
    # Portable fallback: /dev/sd* and /dev/nvme*n* whole disks.
    for entry in sorted(os.listdir("/dev")):
        if re.fullmatch(r"sd[a-z]+|nvme[0-9]+n[0-9]+|mmcblk[0-9]+", entry):
            path = "/dev/" + entry
            size = "?"
            try:
                if shutil.which("blockdev"):
                    out = subprocess.run(
                        ["blockdev", "--getsize64", path],
                        capture_output=True, text=True, timeout=5,
                    )
                    if out.returncode == 0 and out.stdout.strip().isdigit():
                        size = _human_size(int(out.stdout.strip()))
            except (OSError, subprocess.SubprocessError):
                pass
            devices.append(
                {
                    "path": path,
                    "size": size,
                    "model": "",
                    "removable": False,
                    "transport": "",
                    "type": "disk",
                }
            )
    return devices


def _human_size(number):
    for unit in ("B", "K", "M", "G", "T"):
        if number < 1024 or unit == "T":
            return "%d%s" % (number, unit) if unit == "B" else "%.1f%s" % (number, unit)
        number /= 1024.0
    return str(number)


def _base_device(path):
    name = os.path.basename(os.path.realpath(path))
    match = re.match(r"(nvme[0-9]+n[0-9]+|mmcblk[0-9]+)(p[0-9]+)?$", name)
    if match:
        return "/dev/" + match.group(1)
    match = re.match(r"(sd[a-z]+|vd[a-z]+|hd[a-z]+)([0-9]+)?$", name)
    if match:
        return "/dev/" + match.group(1)
    return "/dev/" + name


def system_device():
    """Best-effort whole-disk device that hosts the running root filesystem."""
    candidates = []
    if shutil.which("findmnt"):
        try:
            result = subprocess.run(
                ["findmnt", "-no", "SOURCE", "/"],
                capture_output=True, text=True, timeout=10,
            )
            if result.returncode == 0 and result.stdout.strip():
                candidates.append(result.stdout.strip())
        except (OSError, subprocess.SubprocessError):
            pass
    try:
        with open("/proc/mounts", "r", encoding="utf-8") as handle:
            for line in handle:
                fields = line.split()
                if len(fields) >= 2 and fields[1] == "/":
                    candidates.append(fields[0])
    except OSError:
        pass
    for candidate in candidates:
        if candidate.startswith("/dev/"):
            return _base_device(candidate)
    return None


def mounted_on(device):
    """Return mountpoints for the device or any of its partitions."""
    base = _base_device(device)
    mounts = []
    try:
        with open("/proc/mounts", "r", encoding="utf-8") as handle:
            for line in handle:
                fields = line.split()
                if len(fields) >= 2 and fields[0].startswith("/dev/"):
                    if _base_device(fields[0]) == base:
                        mounts.append(fields[1])
    except OSError:
        pass
    if shutil.which("lsblk"):
        try:
            result = subprocess.run(
                ["lsblk", "-J", "-o", "NAME,MOUNTPOINT", base],
                capture_output=True, text=True, timeout=10,
            )
            if result.returncode == 0:
                data = json.loads(result.stdout or "{}")
                for item in data.get("blockdevices", []):
                    for child in item.get("children") or []:
                        mount = child.get("mountpoint")
                        if mount:
                            mounts.append(mount)
        except (OSError, subprocess.SubprocessError, ValueError):
            pass
    return sorted(set(mounts))


def device_problems(device, force=False):
    """Return reasons why writing this device from the friendly CLI is unsafe."""
    problems = []
    path = os.path.realpath(device)
    if not os.path.exists(path):
        return ["%s does not exist" % device]
    try:
        mode = os.stat(path).st_mode
    except OSError as exc:
        return ["cannot stat %s: %s" % (device, exc)]
    if not stat.S_ISBLK(mode):
        return ["%s is not a block device" % device]
    sysdev = system_device()
    if sysdev and _base_device(path) == sysdev:
        problems.append(
            "%s hosts the running system; refusing even with --force" % path
        )
    mounts = mounted_on(path)
    if mounts:
        problems.append(
            "%s has mounted volumes (%s); unmount them first"
            % (path, ", ".join(mounts))
        )
    return problems


def is_removable(device):
    name = os.path.basename(_base_device(device))
    path = "/sys/block/%s/removable" % name
    try:
        with open(path, "r", encoding="utf-8") as handle:
            return handle.read().strip() == "1"
    except OSError:
        return False


def describe_device(device):
    base = _base_device(device)
    model = ""
    size = "?"
    for item in list_devices():
        if os.path.realpath(item["path"]) == os.path.realpath(base):
            model = item["model"]
            size = item["size"]
            break
    return "%s  %s  %s%s" % (
        base,
        size,
        model or "unknown model",
        "  (removable)" if is_removable(base) else "",
    )


def pick_device(devices):
    if not devices:
        return None
    print("Attached disks:")
    for index, item in enumerate(devices, 1):
        flags = "removable" if item["removable"] else "fixed"
        print(
            "  %2d) %-16s %-8s %-20s %s"
            % (index, item["path"], item["size"], item["model"][:20], flags)
        )
    try:
        reply = input("Choose a disk number (or press Enter to cancel): ").strip()
    except EOFError:
        return None
    if not reply:
        return None
    try:
        return devices[int(reply) - 1]["path"]
    except (ValueError, IndexError):
        print("Not a valid choice.")
        return None


def confirm_device(device, yes=False, force=False):
    print()
    print("Target: " + describe_device(device))
    if not is_removable(device) and not force:
        print("This disk is not marked removable. Pass --force if you are sure.")
        return False
    if yes:
        return True
    print("ALL DATA ON THIS DEVICE WILL BE DESTROYED.")
    try:
        reply = input("Type %s to continue: " % device).strip()
    except EOFError:
        return False
    return reply == device


# ─────────────────────────────────────────────────────────────────────────────
# Output helpers
# ─────────────────────────────────────────────────────────────────────────────

def color(text, name, stream=None):
    stream = stream or sys.stdout
    if not getattr(stream, "isatty", lambda: False)():
        return text
    codes = {
        "red": "\033[31m", "green": "\033[32m", "yellow": "\033[33m",
        "cyan": "\033[36m", "bold": "\033[1m", "dim": "\033[2m",
    }
    return codes.get(name, "") + text + "\033[0m"


def info(message):
    print(color("==> ", "cyan") + message)


def ok(message):
    print(color("OK: ", "green") + message)


def warn(message):
    print(color("warning: ", "yellow") + message, file=sys.stderr)


def fail(message):
    print(color("error: ", "red") + message, file=sys.stderr)


# ─────────────────────────────────────────────────────────────────────────────
# Command implementations (also used by tools/codeos_cli.py)
# ─────────────────────────────────────────────────────────────────────────────

def cmd_status(args, config):
    cfg = config.resolve()
    version, codename = repo_version(config.repo)
    print(color("CodeOS", "bold") + " " + version + (" (" + codename + ")" if codename else ""))
    print("=" * 64)
    print("  Config      : %s" % config.path)
    print("  Profile     : %s  (%s)" % (cfg["profile"], PROFILE_NOTES.get(cfg["profile"], "")))
    print("  Architecture: %s" % cfg["arch"])
    print("  Build       : rust=%s ace=%s jobs=%s" % (
        _onoff(cfg["build.rust"]), _onoff(cfg["build.ace"]), cfg["jobs"]))
    print("  Run         : %s display, %s RAM, %s CPUs, accel=%s" % (
        cfg["run.display"], cfg["run.memory"], cfg["run.cpus"], cfg["run.accel"]))
    print("  Install     : %s, %d MiB%s" % (
        cfg["install.kind"], cfg["install.size_mb"],
        ", data partition" if cfg["install.data"] else ""))

    artifacts = [
        ("kernel binary", os.path.join(config.repo, "kernel", "codeos-1-kernel.bin")),
        ("ISO", os.path.join(config.repo, "kernel", "codeos-1.0.iso")),
        ("data disk", os.path.join(config.repo, "kernel", "disk.img")),
        ("installed image", os.path.join(config.repo, cfg["install.output"])),
    ]
    print()
    print("Artifacts:")
    for label, path in artifacts:
        if os.path.isfile(path):
            size = _human_size(os.path.getsize(path))
            print("  [x] %-16s %s (%s)" % (label, os.path.relpath(path, config.repo), size))
        else:
            print("  [ ] %-16s %s" % (label, os.path.relpath(path, config.repo)))

    print()
    print("Host:")
    print("  KVM         : %s" % ("available" if os.path.exists("/dev/kvm") else "not available"))
    print("  QEMU x86_64 : %s" % (shutil.which("qemu-system-x86_64") or "not found"))
    print("  Package mgr : %s" % (detect_package_manager() or "not detected"))
    zircon = os.path.join(config.repo, "Zircon", "scripts", "test_move_on.py")
    print("  Zircon      : %s" % ("initialized" if os.path.exists(zircon) else "not checked out"))
    print()
    print("Next: " + color("codeos build", "cyan") + "  then  " +
          color("codeos run", "cyan") + "  or  " + color("codeos install usb", "cyan"))
    return 0


def _onoff(value):
    return "on" if value else "off"


def cmd_doctor(args, config):
    arch = args.arch or config.resolve().get("arch", "x86_64")
    return print_doctor(arch, fix=getattr(args, "fix", False))


def cmd_config(args, config):
    updates = {}
    if args.reset:
        if os.path.exists(config.path):
            os.remove(config.path)
        ok("Removed %s" % config.path)
        config.values = {}
        config.load()
    if args.profile:
        if args.profile not in PROFILES:
            fail("unknown profile %r (choose from %s)" % (args.profile, ", ".join(PROFILES)))
            return 2
        updates["profile"] = args.profile
    for item in args.set or []:
        if "=" not in item:
            fail("--set expects key=value, got %r" % item)
            return 2
        key, value = item.split("=", 1)
        updates[canonical_key(key)] = value
    if updates:
        try:
            path = config.save(updates)
        except ConfigError as exc:
            fail(str(exc))
            return 2
        ok("Wrote %s" % path)

    if args.wizard or (not args.show and not updates and not args.reset
                       and sys.stdin.isatty() and sys.stdout.isatty()):
        return run_wizard(config)

    if args.show or not updates:
        cfg = config.resolve()
        print("# Effective configuration: %s" % config.path)
        print(format_toml({key: cfg[key] for key in SCHEMA if key in cfg}))
        print("# Profile: %s — change with: codeos config --profile %s" % (
            cfg["profile"], "minimal"))
    return 0


def run_wizard(config):
    cfg = config.resolve()
    print()
    print(color("CodeOS guided setup", "bold"))
    print("Press Enter to accept the value in [brackets].")
    print()
    print("Profiles:")
    for index, (name, profile) in enumerate(PROFILES.items(), 1):
        marker = "*" if name == cfg["profile"] else " "
        print("  %d) %s %-10s %s" % (index, marker, name, PROFILE_NOTES[name]))
    choice = _ask("Profile [%s]: " % cfg["profile"], default=cfg["profile"])
    if choice.isdigit():
        names = list(PROFILES)
        try:
            choice = names[int(choice) - 1]
        except IndexError:
            choice = cfg["profile"]
    if choice not in PROFILES:
        warn("unknown profile; keeping %s" % cfg["profile"])
        choice = cfg["profile"]

    updates = {"profile": choice}
    defaults = PROFILES[choice]
    print()
    arch = _ask("Architecture (x86_64/arm64) [%s]: " % defaults.get("arch", "x86_64"),
                default=defaults.get("arch", "x86_64"))
    updates["arch"] = arch
    display = _ask("Display (gui/serial) [%s]: " % defaults.get("run.display", "gui"),
                   default=defaults.get("run.display", "gui"))
    updates["run.display"] = display

    print()
    advanced = _ask("Customize memory, CPUs, Rust, ACE and install size? [y/N]: ",
                    default="n").lower()
    if advanced in ("y", "yes"):
        updates["run.memory"] = _ask(
            "RAM [%s]: " % defaults.get("run.memory", "4G"),
            default=defaults.get("run.memory", "4G"))
        updates["run.cpus"] = _ask(
            "CPUs [%s]: " % defaults.get("run.cpus", "4"),
            default=str(defaults.get("run.cpus", "4")))
        updates["build.rust"] = _ask(
            "Rust backend? [%s]: " % ("Y/n" if defaults.get("build.rust", True) else "y/N"),
            default="y" if defaults.get("build.rust", True) else "n")
        updates["build.ace"] = _ask(
            "ArkUI/ACE UI? [%s]: " % ("Y/n" if defaults.get("build.ace", True) else "y/N"),
            default="y" if defaults.get("build.ace", True) else "n")
        updates["install.size_mb"] = _ask(
            "Install image size in MiB [%s]: " % defaults.get("install.size_mb", "512"),
            default=str(defaults.get("install.size_mb", "512")))
        updates["install.data"] = _ask(
            "Create a persistent data partition? [Y/n]: ", default="y")

    try:
        path = config.save(updates)
    except ConfigError as exc:
        fail(str(exc))
        return 2
    ok("Saved %s" % path)
    print()
    print("Build and boot it with:")
    print("    ./codeos build")
    print("    ./codeos run")
    print("Create a bootable USB with:")
    print("    ./codeos install usb")
    return 0


def _ask(prompt, default=""):
    try:
        reply = input(prompt).strip()
    except EOFError:
        reply = ""
    return reply or default


def cmd_build(args, config):
    cfg = config.resolve(_cli_build_overrides(args))
    if cfg["build.clean"] or getattr(args, "clean", False):
        info("Cleaning build artifacts")
        command = clean_command(config.repo)
        if args.dry_run:
            _print_command(command)
        else:
            if _run(command, cwd=config.repo).returncode != 0:
                fail("clean failed")
                return 1
    command = build_command(cfg, config.repo)
    env = build_env(cfg)
    info("Building CodeOS %s for %s with %s jobs" % (
        repo_version(config.repo)[0], cfg["arch"], cfg["jobs"]))
    if args.dry_run:
        _print_command(command, env)
        return 0
    result = _run(command, cwd=config.repo, env=env)
    if result.returncode != 0:
        fail("build failed (see the output above)")
        return result.returncode
    ok("Build complete")
    if cfg["arch"] == "x86_64":
        print("  ISO : kernel/codeos-1.0.iso")
        print("  Boot: ./codeos run")
    else:
        print("  ELF : kernel/codeos-1-kernel-arm64.bin")
        print("  Boot: ./codeos run --arch arm64")
    return 0


def _cli_build_overrides(args):
    overrides = {}
    if getattr(args, "profile", None):
        overrides["profile"] = args.profile
    if getattr(args, "arch", None):
        overrides["arch"] = args.arch
    if getattr(args, "jobs", None):
        overrides["jobs"] = args.jobs
    if getattr(args, "rust", None) is not None:
        overrides["build.rust"] = args.rust
    if getattr(args, "ace", None) is not None:
        overrides["build.ace"] = args.ace
    return overrides


def cmd_run(args, config):
    overrides = _cli_build_overrides(args)
    if getattr(args, "memory", None):
        overrides["run.memory"] = args.memory
    if getattr(args, "cpus", None):
        overrides["run.cpus"] = args.cpus
    if getattr(args, "display", None):
        overrides["run.display"] = args.display
    if getattr(args, "accel", None):
        overrides["run.accel"] = args.accel
    if getattr(args, "no_build", False):
        overrides["run.skip_build"] = True
    cfg = config.resolve(overrides)
    command = run_command(cfg, config.repo)
    env = dict(os.environ)
    env.update(run_env(cfg))
    info("Booting CodeOS (%s, %s, %s)" % (cfg["arch"], cfg["run.memory"], cfg["run.display"]))
    if args.dry_run:
        _print_command(command, run_env(cfg))
        return 0
    return _run(command, cwd=config.repo, env=env).returncode


def cmd_checks(args, config):
    command = ["make", "-j", str(config.resolve()["jobs"]), "check"]
    if args.dry_run:
        _print_command(command)
        return 0
    return _run(command, cwd=config.repo).returncode


def _install_env(cfg):
    env = {}
    env["CODEOS_BOOT_TIMEOUT"] = str(cfg["install.boot_timeout"])
    env["CODEOS_SERIAL"] = "1" if cfg["install.serial"] else "0"
    env["CODEOS_DATA"] = "1" if cfg["install.data"] else "0"
    env["CODEOS_BOOT_MB"] = str(cfg["install.boot_size_mb"])
    env["CODEOS_HOSTNAME"] = cfg["install.hostname"]
    env["CODEOS_LOCALE"] = cfg["install.locale"]
    env["CODEOS_VERIFY"] = "1" if cfg["install.verify"] else "0"
    return env


def _install_script(config):
    return os.path.join(config.repo, "scripts", "install-codesos.sh")


def _ensure_iso(config, cfg, dry_run):
    iso = os.path.join(config.repo, "kernel", "codeos-1.0.iso")
    if os.path.isfile(iso):
        return iso
    if dry_run:
        print("    # ISO missing; would run codeos build first")
        return iso
    info("ISO missing; building it first")
    result = _run(build_command(cfg, config.repo), cwd=config.repo, env=build_env(cfg))
    if result.returncode != 0 or not os.path.isfile(iso):
        fail("could not build the ISO")
        return None
    return iso


def cmd_install(args, config):
    overrides = {}
    if getattr(args, "profile", None):
        overrides["profile"] = args.profile
    if getattr(args, "size", None):
        overrides["install.size_mb"] = args.size
    if getattr(args, "output", None):
        overrides["install.output"] = args.output
    if getattr(args, "kind", None):
        overrides["install.kind"] = args.kind
    if getattr(args, "data", None) is not None:
        overrides["install.data"] = args.data
    cfg = config.resolve(overrides)
    target = args.target

    if target == "list":
        devices = list_devices()
        if not devices:
            print("No whole block devices found.")
            return 0
        print("Attached disks:")
        for item in devices:
            problems = device_problems(item["path"])
            flags = []
            if item["removable"]:
                flags.append("removable")
            if problems:
                flags.append("IN USE")
            print("  %-16s %-8s %-24s %s" % (
                item["path"], item["size"], item["model"][:24],
                " ".join(flags) or "ok"))
        return 0

    if target in (None, "image", "file"):
        return _install_image(args, config, cfg)

    if target in ("usb", "disk", "device"):
        return _install_device(args, config, cfg, target)

    fail("unknown install target %r (use image, usb, disk or list)" % target)
    return 2


def _install_image(args, config, cfg):
    output = cfg["install.output"]
    if not os.path.isabs(output):
        output = os.path.join(config.repo, output)
    command = ["bash", _install_script(config), "make-image",
               str(cfg["install.size_mb"]), output]
    env = dict(os.environ)
    env.update(_install_env(cfg))
    info("Creating a bootable disk image (%d MiB%s)" % (
        cfg["install.size_mb"],
        ", data partition" if cfg["install.data"] else ""))
    if args.dry_run:
        _print_command(command, _install_env(cfg))
        return 0
    if os.path.exists(output) and not args.yes:
        try:
            reply = input("%s exists; overwrite? [y/N]: " % output).strip().lower()
        except EOFError:
            reply = ""
        if reply not in ("y", "yes"):
            print("Cancelled.")
            return 1
    result = _run(command, cwd=config.repo, env=env)
    if result.returncode != 0:
        fail("image creation failed")
        return result.returncode
    ok("Image ready: %s" % output)
    print("  Boot it in QEMU: make -C kernel run-installed")
    print("  Or directly: qemu-system-x86_64 -drive file=%s,format=raw,if=ide -boot c" % output)
    print("  Write it to a USB stick: codeos install usb /dev/sdX")
    return 0


def _install_device(args, config, cfg, kind):
    if kind == "usb" and getattr(args, "live", False):
        cfg["install.kind"] = "live"
    device = args.device
    if not device and sys.stdin.isatty():
        devices = list_devices()
        device = pick_device(devices)
    if not device:
        fail("no target device. Run `codeos install list`, then `codeos install usb /dev/sdX`")
        return 2

    problems = device_problems(device)
    if problems:
        for problem in problems:
            fail(problem)
        return 2
    if not is_removable(device) and not args.force:
        fail("%s is not marked removable; pass --force only if you are sure" % device)
        return 2
    if not confirm_device(device, yes=args.yes, force=args.force):
        print("Cancelled.")
        return 1

    if cfg["install.kind"] == "live" or getattr(args, "live", False):
        iso = _ensure_iso(config, cfg, args.dry_run)
        if not iso and not args.dry_run:
            return 1
        command = ["dd", "if=%s" % (iso or "kernel/codeos-1.0.iso"),
                   "of=%s" % device, "bs=4M", "conv=fsync", "status=progress"]
        info("Writing the live ISO to %s (read-only live system)" % device)
        if args.dry_run:
            _print_command(command)
            return 0
        result = _run(command)
        if result.returncode == 0 and shutil.which("sync"):
            _run(["sync"])
        if result.returncode != 0:
            fail("USB write failed")
            return result.returncode
        ok("Live USB ready. Reboot and select %s in the firmware boot menu." % device)
        return 0

    command = ["bash", _install_script(config), "install", device, "--force"]
    env = dict(os.environ)
    env.update(_install_env(cfg))
    info("Installing a persistent CodeOS to %s" % device)
    if args.dry_run:
        _print_command(command, _install_env(cfg))
        return 0
    result = _run(command, cwd=config.repo, env=env)
    if result.returncode != 0:
        fail("installation failed")
        return result.returncode
    ok("CodeOS installed to %s" % device)
    print("  Reboot and select %s in the firmware boot menu." % device)
    return 0


def cmd_setup(args, config):
    cfg = config.resolve({"profile": args.profile} if args.profile else None)
    print_doctor(cfg["arch"], fix=getattr(args, "fix", False))
    if getattr(args, "fix", False) and args.yes:
        # print_doctor already ran the package manager; continue regardless.
        pass
    if not os.path.exists(config.path):
        config.save({"profile": cfg["profile"]})
        ok("Created %s (profile: %s)" % (config.path, cfg["profile"]))
    if getattr(args, "no_build", False):
        print("Skipping build. Start it later with: ./codeos build")
        return 0
    return cmd_build(args, config)


def cmd_welcome(args, config):
    version, codename = repo_version(config.repo)
    print()
    print(color("  CodeOS %s%s" % (version, " — " + codename if codename else ""), "bold"))
    print("  A from-scratch desktop OS you can build, boot and install.")
    print()
    print("  First time here?")
    print("    1. " + color("./codeos doctor", "cyan") + "   check host tools")
    print("    2. " + color("./codeos run", "cyan") + "      build and boot in QEMU")
    print("    3. " + color("./codeos install usb", "cyan") + "  write a bootable USB")
    print()
    print("  Want a guided config?  " + color("./codeos config", "cyan"))
    print("  See everything?        " + color("./codeos status", "cyan") + " and " +
          color("./codeos config --show", "cyan"))
    return 0


# ─────────────────────────────────────────────────────────────────────────────
# Argument wiring
# ─────────────────────────────────────────────────────────────────────────────

def add_lifecycle_subcommands(subparsers):
    """Register the lifecycle commands on an existing argparse parser."""
    p = subparsers.add_parser("status", help="Show configuration, artifacts and host status")
    p.set_defaults(func=cmd_status)

    p = subparsers.add_parser("welcome", help="Show the short getting-started guide")
    p.set_defaults(func=cmd_welcome)

    p = subparsers.add_parser("doctor", help="Check host build/run/install tools")
    p.add_argument("--arch", choices=["x86_64", "arm64"], help="Architecture to check")
    p.add_argument("--fix", action="store_true", help="Run the detected package manager")
    p.set_defaults(func=cmd_doctor)

    p = subparsers.add_parser("config", help="Show, edit or generate codeos.toml")
    p.add_argument("--show", action="store_true", help="Print effective configuration")
    p.add_argument("--wizard", action="store_true", help="Interactive guided setup")
    p.add_argument("--profile", choices=list(PROFILES), help="Select a profile")
    p.add_argument("--set", action="append", metavar="KEY=VALUE",
                   help="Set a value (repeatable), e.g. --set memory=8G")
    p.add_argument("--reset", action="store_true", help="Delete codeos.toml")
    p.set_defaults(func=cmd_config)

    p = subparsers.add_parser("build", help="Build the kernel and bootable image")
    p.add_argument("--arch", choices=["x86_64", "arm64"])
    p.add_argument("--jobs", type=int, help="Parallel build jobs")
    p.add_argument("--profile", choices=list(PROFILES), help="Use a profile for this build")
    p.add_argument("--rust", dest="rust", action="store_true", default=None)
    p.add_argument("--no-rust", dest="rust", action="store_false")
    p.add_argument("--ace", dest="ace", action="store_true", default=None)
    p.add_argument("--no-ace", dest="ace", action="store_false")
    p.add_argument("--clean", action="store_true", help="Clean first")
    p.add_argument("--dry-run", action="store_true", help="Print the command only")
    p.set_defaults(func=cmd_build)

    p = subparsers.add_parser("run", help="Boot CodeOS in QEMU")
    p.add_argument("--arch", choices=["x86_64", "arm64"])
    p.add_argument("--profile", choices=list(PROFILES), help="Use a profile for this run")
    p.add_argument("--memory", "-m", help="Guest RAM, e.g. 4G")
    p.add_argument("--cpus", "-c", type=int, help="Guest CPUs")
    p.add_argument("--display", choices=["gui", "serial"])
    p.add_argument("--accel", choices=["auto", "kvm", "tcg"])
    p.add_argument("--no-build", "-s", action="store_true", help="Boot the existing image")
    p.add_argument("--dry-run", action="store_true", help="Print the command only")
    p.set_defaults(func=cmd_run)

    p = subparsers.add_parser("install", help="Create an image or write a USB/disk")
    p.add_argument("target", nargs="?", help="image (default), usb, disk or list")
    p.add_argument("device", nargs="?", help="Block device, e.g. /dev/sdb")
    p.add_argument("--profile", choices=list(PROFILES), help="Use a profile for this install")
    p.add_argument("--size", type=int, help="Image size in MiB")
    p.add_argument("--output", help="Image path")
    p.add_argument("--kind", choices=["persistent", "live"], help="Install flavour")
    p.add_argument("--data", dest="data", action="store_true", default=None,
                   help="Create a persistent data partition")
    p.add_argument("--no-data", dest="data", action="store_false")
    p.add_argument("--live", action="store_true", help="Write the read-only live ISO")
    p.add_argument("--force", action="store_true", help="Allow a fixed (non-removable) disk")
    p.add_argument("--yes", "-y", action="store_true", help="Skip the typed confirmation")
    p.add_argument("--dry-run", action="store_true", help="Print the command only")
    p.set_defaults(func=cmd_install)

    p = subparsers.add_parser("check", help="Run the host-side test suite (make check)")
    p.add_argument("--dry-run", action="store_true")
    p.set_defaults(func=cmd_checks)

    p = subparsers.add_parser("setup", help="Check tools, create a config and build")
    p.add_argument("--profile", choices=list(PROFILES), default=None)
    p.add_argument("--yes", "-y", action="store_true", help="Accept prompts")
    p.add_argument("--fix", action="store_true", help="Install missing host packages")
    p.add_argument("--no-build", action="store_true")
    p.add_argument("--dry-run", action="store_true")
    p.set_defaults(func=cmd_setup)

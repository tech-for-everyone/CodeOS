#!/usr/bin/env bash
#
# CodeOS installer — install the OS to a bootable disk (partitioned HDD image
# or a real block device).  Unlike the live ISO (read-only CD boot), this writes
# a persistent install booted straight from the BIOS boot order.
#
# The kernel is self-contained (rootfs is embedded at build time via
# initramfs_files.c), so the boot partition only needs:
#   /boot/codeos-1-kernel.bin   (the multiboot2 kernel)
#   /boot/limine.conf           (Limine boot menu)
#   /limine-bios.sys            (Limine BIOS stage 2/3)
# The MBR bootstrap is written by `limine-deploy bios-install`.
#
# The boot partition is FAT32 (Limine's most reliably readable BIOS driver).
# Population uses mtools, so the image path needs no root or mount.  An
# optional ext2 data partition (MBR type 0x83) is the writable layer the
# kernel mounts at boot; it carries /etc/hostname and /etc/locale.conf.
#
# Usage:
#   ./scripts/install-codesos.sh make-image [SIZE_MB] [output.img]
#       Build a bootable disk *image* (no root needed).  Boot in QEMU via
#       `make run-installed` or `./codeos run`.
#
#   ./scripts/install-codesos.sh install <device> [--force] [--live]
#       Install onto a real block device (e.g. /dev/sdb).  Needs sudo.
#
#   ./scripts/install-codesos.sh verify <device|image>
#       Re-check an existing install without writing anything.
#
# Configuration (all optional; the `codeos` command sets them for you):
#   CODEOS_DATA=0|1          create the writable ext2 data partition (1)
#   CODEOS_BOOT_MB=128       size of the FAT32 boot partition
#   CODEOS_BOOT_TIMEOUT=5    Limine menu timeout in seconds
#   CODEOS_SERIAL=0|1        enable serial output in Limine (1)
#   CODEOS_HOSTNAME=codeos   value written to /etc/hostname
#   CODEOS_LOCALE=en_US      value written to /etc/locale.conf
#   CODEOS_VERIFY=0|1        verify the written files (1)
#
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SRC_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
KERNEL_DIR="$SRC_ROOT/kernel"
KERNEL_BIN="$KERNEL_DIR/codeos-1-kernel.bin"
BL_DIR="$KERNEL_DIR/bootloader"
LIMINE_DEPLOY="$BL_DIR/limine-deploy"
LIMINE_BIOS_SYS="$BL_DIR/limine-bios.sys"
DATA_SEED="$KERNEL_DIR/disk"

PART_START_SECTOR=2048          # 1 MiB alignment
PART_OFFSET=$((PART_START_SECTOR * 512))
MB=$((1024 * 1024))

# ── Configuration (environment > defaults) ───────────────────────────────
DATA_ENABLED="${CODEOS_DATA:-1}"
BOOT_MB="${CODEOS_BOOT_MB:-128}"
BOOT_TIMEOUT="${CODEOS_BOOT_TIMEOUT:-5}"
SERIAL="${CODEOS_SERIAL:-1}"
HOSTNAME_CFG="${CODEOS_HOSTNAME:-codeos}"
LOCALE_CFG="${CODEOS_LOCALE:-en_US}"
VERIFY="${CODEOS_VERIFY:-1}"

bool() {
  case "$(printf '%s' "${1:-}" | tr '[:upper:]' '[:lower:]')" in
    1|yes|true|on)  echo 1 ;;
    0|no|false|off) echo 0 ;;
    *)              echo 1 ;;
  esac
}
DATA_ENABLED="$(bool "$DATA_ENABLED")"
SERIAL="$(bool "$SERIAL")"
VERIFY="$(bool "$VERIFY")"

if [ -t 1 ]; then
  C_RED=$'\033[31m'; C_GRN=$'\033[32m'; C_YEL=$'\033[33m'; C_BLU=$'\033[34m'; C_RST=$'\033[0m'
else
  C_RED=''; C_GRN=''; C_YEL=''; C_BLU=''; C_RST=''
fi
err()  { printf '%sERROR:%s %s\n' "$C_RED" "$C_RST" "$*" >&2; }
info() { printf '%s==>%s %s\n' "$C_BLU" "$C_RST" "$*"; }
ok()   { printf '%sOK:%s %s\n' "$C_GRN" "$C_RST" "$*"; }
warn() { printf '%sWARNING:%s %s\n' "$C_YEL" "$C_RST" "$*" >&2; }
die()  { err "$*"; exit 1; }

case "$BOOT_MB" in ''|*[!0-9]*) die "CODEOS_BOOT_MB must be a number" ;; esac
[ "$BOOT_MB" -ge 48 ] || die "CODEOS_BOOT_MB must be at least 48"
case "$BOOT_TIMEOUT" in ''|*[!0-9]*) die "CODEOS_BOOT_TIMEOUT must be a number" ;; esac

usage() {
  sed -n '17,40p' "$0" | sed 's/^# \{0,1\}//'
  exit 0
}

require_tools() {
  for t in parted mformat mmd mcopy mdir dd truncate "$LIMINE_DEPLOY"; do
    command -v "$t" >/dev/null 2>&1 || die "required tool not found: $t"
  done
  [ -x "$LIMINE_DEPLOY" ] || die "limine-deploy not executable: $LIMINE_DEPLOY"
  [ -f "$LIMINE_BIOS_SYS" ] || die "limine-bios.sys not found: $LIMINE_BIOS_SYS"
  if [ "$DATA_ENABLED" -eq 1 ]; then
    command -v mke2fs >/dev/null 2>&1 || die "required tool not found: mke2fs"
    command -v debugfs >/dev/null 2>&1 || die "required tool not found: debugfs"
  fi
}

ensure_kernel() {
  if [ ! -x "$KERNEL_BIN" ]; then
    info "Kernel binary missing — building kernel (large build)..."
    make -C "$KERNEL_DIR" all
  fi
  [ -x "$KERNEL_BIN" ] || die "kernel binary not found at $KERNEL_BIN"
}

# Write the limine.conf used on the boot partition.
write_conf() {
  local conf="$1"
  local serial_word="no"
  [ "$SERIAL" -eq 1 ] && serial_word="yes"
  cat > "$conf" <<EOF
timeout: ${BOOT_TIMEOUT}
serial: ${serial_word}
verbose: yes
no_early_emsgs: yes

/CodeOS
    protocol: limine
    kernel_path: boot():/boot/codeos-1-kernel.bin
EOF
}

# Build the directory tree that becomes the writable ext2 layer.
make_data_tree() {
  local tree="$1"
  mkdir -p "$tree/etc"
  if [ -d "$DATA_SEED" ]; then
    cp -R "$DATA_SEED"/. "$tree"/ 2>/dev/null || true
  fi
  mkdir -p "$tree/etc"
  printf '%s\n' "${HOSTNAME_CFG:-codeos}" > "$tree/etc/hostname"
  printf 'LANG=%s\n' "${LOCALE_CFG:-en_US}" > "$tree/etc/locale.conf"
}

# Populate a FAT32 volume identified by an mtools drive spec `$drv`
# (a flat volume image, or a partition device node). Caller mformat'd it.
# Optional `$su` prefixes commands with sudo (for real devices).
fat_populate() {
  local drv="$1" conf="$2"; local su="${3:-}"
  info "   /boot ..."
  mmd    $su -i "$drv" ::/boot
  mcopy  $su -i "$drv" "$KERNEL_BIN" ::/boot/codeos-1-kernel.bin
  mcopy  $su -i "$drv" "$conf"     ::/boot/limine.conf
  mcopy  $su -i "$drv" "$LIMINE_BIOS_SYS" ::/limine-bios.sys
}

verify_fat() {
  local drv="$1"; local su="${2:-}"
  local listing
  listing="$(mdir $su -i "$drv" ::/boot 2>/dev/null)" || return 1
  printf '%s\n' "$listing" | grep -q 'codeos-1-kernel.bin' || return 1
  printf '%s\n' "$listing" | grep -q 'limine.conf' || return 1
  mdir $su -i "$drv" :: 2>/dev/null | grep -q 'limine-bios.sys' || return 1
  return 0
}

check_hostname() {
  local image="$1" offset="$2" size="$3" expected="$4" tmp got
  tmp="$(mktemp)"
  dd if="$image" of="$tmp" bs=512 skip="$((offset / 512))" \
     count="$((size / 512))" status=none 2>/dev/null || true
  got="$(debugfs -R 'cat /etc/hostname' "$tmp" 2>/dev/null | tr -d '\r\n' || true)"
  rm -f "$tmp"
  [ "$got" = "$expected" ]
}

# ──────────────────────────────────────────────────────────────
#  make-image
# ──────────────────────────────────────────────────────────────
cmd_make_image() {
  local size_mb="${1:-512}"
  local out_img="${2:-$SRC_ROOT/codeos-installed.img}"
  local img_bytes boot_bytes data_offset data_bytes
  local fat_img data_img conf tree

  case "$size_mb" in ''|*[!0-9]*) die "image size must be a number of MiB" ;; esac

  ensure_kernel
  require_tools

  img_bytes=$(( size_mb * MB ))
  [ "$img_bytes" -gt $(( PART_OFFSET + 32 * MB )) ] || die "image too small (${size_mb} MiB)"

  boot_bytes=$(( BOOT_MB * MB ))
  data_offset=$(( PART_OFFSET + boot_bytes ))
  data_bytes=$(( img_bytes - data_offset ))

  if [ "$DATA_ENABLED" -eq 1 ] && [ "$data_bytes" -lt $(( 32 * MB )) ]; then
    warn "image is too small for a ${BOOT_MB} MiB boot partition plus data; creating boot-only image"
    DATA_ENABLED=0
  fi
  if [ "$DATA_ENABLED" -eq 0 ]; then
    boot_bytes=$(( img_bytes - PART_OFFSET ))
    data_bytes=0
  fi

  info "kernel size: $(( ($(stat -c %s "$KERNEL_BIN") + MB - 1) / MB )) MiB; image size: ${size_mb} MiB"

  info "Creating blank image $out_img (${size_mb} MiB)..."
  rm -f "$out_img"
  truncate -s 0 "$out_img"
  truncate -s "$img_bytes" "$out_img"

  info "Partitioning (msdos label, 1 MiB-aligned)..."
  parted -s "$out_img" mklabel msdos
  local boot_end_mb=$(( 1 + boot_bytes / MB ))
  parted -s "$out_img" mkpart primary fat32 1MiB "${boot_end_mb}MiB"
  parted -s "$out_img" set 1 boot on
  if [ "$DATA_ENABLED" -eq 1 ]; then
    parted -s "$out_img" mkpart primary ext2 "${boot_end_mb}MiB" 100%
  fi

  fat_img="$(mktemp)"; conf="$(mktemp)"
  truncate -s "$boot_bytes" "$fat_img"
  info "Formatting partition 1 as FAT32 (standalone volume, mtools)..."
  mformat -i "$fat_img" -F -v CODEOS ::
  info "Copying kernel + limine config + stages into the partition..."
  write_conf "$conf"
  fat_populate "$fat_img" "$conf"
  info "Writing the FAT partition into $out_img at 1 MiB offset..."
  dd if="$fat_img" of="$out_img" bs=512 seek=$PART_START_SECTOR conv=notrunc status=none
  rm -f "$fat_img" "$conf"

  if [ "$DATA_ENABLED" -eq 1 ]; then
    data_img="$(mktemp)"; tree="$(mktemp -d)"
    truncate -s "$data_bytes" "$data_img"
    make_data_tree "$tree"
    info "Formatting partition 2 as ext2 and seeding /etc, /scripts..."
    mke2fs -q -F -t ext2 -d "$tree" "$data_img" >/dev/null
    info "Writing the data partition into $out_img at $(( data_offset / MB )) MiB..."
    dd if="$data_img" of="$out_img" bs=512 seek=$(( data_offset / 512 )) conv=notrunc status=none
    rm -rf "$data_img" "$tree"
  fi

  info "Installing Limine BIOS boot (MBR + stages)..."
  limine_deploy_out="$("$LIMINE_DEPLOY" bios-install "$out_img" 2>&1)" || {
    printf '%s\n' "$limine_deploy_out" >&2; die "limine bios-install failed"; }

  if [ "$VERIFY" -eq 1 ]; then
    info "Verifying the written image..."
    mdir -i "$out_img@@$PART_OFFSET" ::/boot >/dev/null 2>&1 \
      || die "boot partition files are missing from $out_img"
    if [ "$DATA_ENABLED" -eq 1 ]; then
      check_hostname "$out_img" "$data_offset" "$data_bytes" "$HOSTNAME_CFG" \
        || die "data partition /etc/hostname does not match '$HOSTNAME_CFG'"
    fi
    if [ "$DATA_ENABLED" -eq 1 ]; then
      ok "Verified boot files and data partition"
    else
      ok "Verified boot files"
    fi
  fi

  ok "Installed image ready: $out_img"
  info "Boot it with:  make run-installed   (or ./codeos install-image --run)"
  info "Write it to a USB stick with:  sudo dd if=$out_img of=/dev/sdX bs=4M status=progress"
}

# ──────────────────────────────────────────────────────────────
#  install <device>
# ──────────────────────────────────────────────────────────────
partition_for_device() {
  local dev="$1" index="${2:-1}"
  case "$dev" in
    /dev/nvme*|/dev/mmcblk*|/dev/loop*) echo "${dev}p${index}" ;;
    *) echo "${dev}${index}" ;;
  esac
}

cmd_install() {
  local dev="$1"; shift
  local force=0 live=0
  while [ $# -gt 0 ]; do
    case "$1" in
      --force) force=1 ;;
      --live)  live=1 ;;
      *) die "unknown option: $1" ;;
    esac
    shift
  done

  [ -b "$dev" ] || die "$dev is not a block device"
  local part; part="$(partition_for_device "$dev" 1)"
  local datapart; datapart="$(partition_for_device "$dev" 2)"

  local removable="1"
  if command -v lsblk >/dev/null 2>&1; then
    removable="$(lsblk -ndo rm "$dev" 2>/dev/null || echo 1)"
  fi
  if [ "$force" -ne 1 ]; then
    case "$dev" in
      /dev/sda|/dev/nvme0n1|/dev/mmcblk0)
        die "$dev looks like a system disk — pass --force to override" ;;
    esac
    if [ "$removable" != "1" ]; then
      die "$dev is not marked removable — pass --force to override (DANGEROUS)"
    fi
    printf '%sWARNING:%s About to destroy ALL data on %s\n' "$C_YEL" "$C_RST" "$dev"
    read -r -p "Type the device path again to confirm: " confirm
    [ "$confirm" = "$dev" ] || die "confirmation mismatch — aborting"
  fi

  if [ "$live" -eq 1 ]; then
    local iso="$KERNEL_DIR/codeos-1.0.iso"
    [ -f "$iso" ] || die "live ISO not built: $iso (run: ./codeos build)"
    info "Writing the read-only live ISO to $dev..."
    sudo dd if="$iso" of="$dev" bs=4M conv=fsync status=progress
    sync
    ok "Live USB ready. Reboot and select $dev in the firmware boot menu."
    return 0
  fi

  ensure_kernel
  require_tools

  local boot_end_mb=$(( 1 + BOOT_MB ))
  info "Partitioning $dev (msdos label, ${BOOT_MB} MiB FAT32 boot$([ "$DATA_ENABLED" -eq 1 ] && echo ' + ext2 data'))..."
  sudo parted -s "$dev" mklabel msdos
  sudo parted -s "$dev" mkpart primary fat32 1MiB "${boot_end_mb}MiB"
  sudo parted -s "$dev" set 1 boot on
  if [ "$DATA_ENABLED" -eq 1 ]; then
    sudo parted -s "$dev" mkpart primary ext2 "${boot_end_mb}MiB" 100%
  fi
  command -v partprobe >/dev/null 2>&1 && sudo partprobe "$dev" 2>/dev/null || true

  local conf; conf="$(mktemp)"
  write_conf "$conf"
  info "Formatting $part as FAT32 (sudo, mtools)..."
  sudo mformat -i "$part" -F -v CODEOS ::
  info "Copying kernel + limine config + stages (sudo)..."
  fat_populate "$part" "$conf" sudo
  rm -f "$conf"

  if [ "$DATA_ENABLED" -eq 1 ]; then
    local tree; tree="$(mktemp -d)"
    make_data_tree "$tree"
    info "Formatting $datapart as ext2 and seeding /etc, /scripts (sudo)..."
    sudo mke2fs -q -F -t ext2 -d "$tree" "$datapart" >/dev/null
    rm -rf "$tree"
  fi

  info "Installing Limine BIOS boot to $dev (sudo)..."
  sudo "$LIMINE_DEPLOY" bios-install "$dev"

  if [ "$VERIFY" -eq 1 ]; then
    info "Verifying the install..."
    verify_fat "$part" sudo || die "boot partition files are missing on $part"
    if [ "$DATA_ENABLED" -eq 1 ]; then
      got="$(sudo debugfs -R 'cat /etc/hostname' "$datapart" 2>/dev/null | tr -d '\r\n' || true)"
      [ "$got" = "$HOSTNAME_CFG" ] \
        || die "data partition /etc/hostname does not match '$HOSTNAME_CFG'"
    fi
    if [ "$DATA_ENABLED" -eq 1 ]; then
      ok "Verified boot files and data partition"
    else
      ok "Verified boot files"
    fi
  fi

  ok "Installation complete. Reboot, select $dev in the BIOS boot order."
}

# ──────────────────────────────────────────────────────────────
#  verify <device|image>
# ──────────────────────────────────────────────────────────────
cmd_verify() {
  local target="$1"
  require_tools
  if [ -b "$target" ]; then
    local part; part="$(partition_for_device "$target" 1)"
    verify_fat "$part" sudo || die "boot partition files are missing on $part"
    if [ "$DATA_ENABLED" -eq 1 ]; then
      local datapart; datapart="$(partition_for_device "$target" 2)"
      local got; got="$(sudo debugfs -R 'cat /etc/hostname' "$datapart" 2>/dev/null | tr -d '\r\n' || true)"
      [ "$got" = "$HOSTNAME_CFG" ] || die "unexpected /etc/hostname '$got'"
    fi
    ok "Verified $target"
  elif [ -f "$target" ]; then
    mdir -i "$target@@$PART_OFFSET" ::/boot >/dev/null 2>&1 \
      || die "boot partition files are missing from $target"
    if [ "$DATA_ENABLED" -eq 1 ]; then
      local data_offset=$(( PART_OFFSET + BOOT_MB * MB ))
      local data_bytes=$(( ($(stat -c %s "$target") - data_offset) ))
      [ "$data_bytes" -gt 0 ] || die "$target has no data partition"
      check_hostname "$target" "$data_offset" "$data_bytes" "$HOSTNAME_CFG" \
        || die "data partition /etc/hostname does not match '$HOSTNAME_CFG'"
    fi
    ok "Verified $target"
  else
    die "$target is neither a block device nor an image file"
  fi
}

main() {
  [ $# -lt 1 ] && usage
  case "$1" in
    make-image) shift; cmd_make_image "${1:-512}" "${2:-$SRC_ROOT/codeos-installed.img}" ;;
    install)
      shift
      [ $# -ge 1 ] || die "install: missing <device>"
      cmd_install "$1" "${@:2}" ;;
    verify)
      shift
      [ $# -ge 1 ] || die "verify: missing <device|image>"
      cmd_verify "$1" ;;
    -h|--help|help) usage ;;
    *) usage ;;
  esac
}

main "$@"

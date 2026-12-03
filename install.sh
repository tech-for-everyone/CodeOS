#!/bin/bash
# Compatibility entry point.
#
# Host dependencies, configuration, the build and the install are all handled
# by ./codeos now; this wrapper exists so `./install.sh` keeps working for
# anyone (or any doc) that still calls it.  Extra arguments are passed through,
# e.g. `./install.sh --no-build`.
set -euo pipefail

SRC="$(cd "$(dirname "$0")" && pwd)"
exec "${SRC}/codeos" setup "$@"

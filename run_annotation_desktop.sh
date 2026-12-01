#!/usr/bin/env bash
set -euo pipefail
source_root="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
if [[ -d "$source_root/.venvs/annotation-desktop" ]]; then
  host_root="$source_root"
else
  host_root="$(cd "$source_root/../.." && pwd)"
fi
xcb_libs="$host_root/.venvs/annotation-desktop/xcb-libs/usr/lib/x86_64-linux-gnu"
if [[ -d "$xcb_libs" ]]; then
  export LD_LIBRARY_PATH="$xcb_libs${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
fi
cd "$source_root"
exec "$host_root/.venvs/annotation-desktop/bin/python" -m tools.annotation_desktop.app

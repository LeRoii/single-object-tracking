#!/bin/sh
# Manual rollback only. Never stop an application based only on its name.
set -eu
root=/app/road3-rc1
app=$root/bin/viewlink_app
[ "$(readlink -f "$0")" = "$root/stop.sh" ] || exit 2
[ "$#" = 0 ] || { echo 'usage: sh stop.sh' >&2; exit 2; }
start_ticks() {
  IFS= read -r line < "$proc/stat" || return 1
  set -- ${line##*) }
  [ "$#" -ge 20 ] || return 1
  printf '%s\n' "${20}"
}
same_instance() {
  [ "$(start_ticks 2>/dev/null)" = "$started" ] &&
    [ "$(readlink "$proc/exe" 2>/dev/null)" = "$app" ]
}
found=0
for proc in /proc/[0-9]*; do
  pid=${proc##*/}
  [ "$pid" != 1 ] || continue
  [ "$(readlink "$proc/exe" 2>/dev/null || :)" = "$app" ] || continue
  started=$(start_ticks 2>/dev/null) || continue
  same_instance || continue
  found=1
  kill -TERM "$pid" || { echo "TERM failed pid=$pid" >&2; exit 1; }
  count=0
  while same_instance && [ "$count" -lt 10 ]; do
    sleep 1
    count=$((count + 1))
  done
  if same_instance; then
    echo "RC1 still active pid=$pid. Do not start another app. Inspect it manually." >&2
    exit 1
  fi
  echo "RC1 exited pid=$pid"
done
if [ "$found" = 0 ]; then echo 'No RC1 process at the expected path. Check host processes before restoring.'; fi

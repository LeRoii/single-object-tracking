#!/bin/sh
# Install next to start-test.sh, in the root of a single test deployment.
set -eu
root=$(CDPATH= cd -P "$(dirname "$0")" && pwd -P)
app=$root/bin/viewlink_app
if [ "$root" = /app ] || [ ! -x "$app" ] || [ ! -d /proc/self ]; then
  echo "Not a test deployment: $root" >&2
  exit 1
fi

# Field 22 is the process start time. The parenthesized name can contain spaces.
start_ticks() {
  IFS= read -r stat_line < "$1/stat" || return 1
  set -- ${stat_line##*) }
  [ "$#" -ge 20 ] || return 1
  printf '%s\n' "${20}"
}

same_instance() {
  [ "$(start_ticks "$proc" 2>/dev/null)" = "$started" ] &&
    [ "$(readlink "$proc/exe" 2>/dev/null)" = "$app" ]
}

stop_instance() {
  for signal in TERM KILL; do
    same_instance || return 0
    if ! kill "-$signal" "$pid" 2>/dev/null; then
      same_instance || return 0
      echo "Cannot send $signal to pid=$pid" >&2
      return 1
    fi
    echo "Sent $signal pid=$pid"
    for delay in 1 2 3; do
      same_instance || return 0
      sleep 1
    done
  done
  if same_instance; then
    echo "Still running after KILL pid=$pid" >&2
    return 1
  fi
  return 0
}

found=0
for proc in /proc/[0-9]*; do
  pid=${proc##*/}
  [ "$pid" != 1 ] || continue
  [ "$(readlink "$proc/exe" 2>/dev/null)" = "$app" ] || continue
  started=$(start_ticks "$proc" 2>/dev/null) || continue
  found=1
  stop_instance
  echo "Stopped pid=$pid"
done
if [ "$found" = 0 ]; then echo "Already stopped: $app"; fi

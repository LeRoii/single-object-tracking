#!/bin/sh
# Run manually before starting this candidate; does not change boot configuration.
set -eu
[ "$(hostname)" = ok3588 ] || exit 1
is_watchdog() {
  [ -r "/proc/$1/cmdline" ] || return 1
  tr '\000' '\n' < "/proc/$1/cmdline" | grep -qx '/app/script/app_watchdog.sh'
}
for proc in /proc/[0-9]*; do
  pid=${proc##*/}
  if is_watchdog "$pid"; then kill -TERM "$pid" 2>/dev/null || true; fi
done
sleep 1
for proc in /proc/[0-9]*; do
  pid=${proc##*/}
  if is_watchdog "$pid"; then kill -KILL "$pid" 2>/dev/null || true; fi
done
app=/app/bin/viewlink_app
for proc in /proc/[0-9]*; do
  if [ "$(readlink "$proc/exe" 2>/dev/null || true)" = "$app" ]; then
    kill -TERM "${proc##*/}" 2>/dev/null || true
  fi
done
sleep 5
for proc in /proc/[0-9]*; do
  if [ "$(readlink "$proc/exe" 2>/dev/null || true)" = "$app" ]; then
    kill -KILL "${proc##*/}" 2>/dev/null || true
  fi
done
echo 'Stock app and its watchdog stopped; boot configuration unchanged.'

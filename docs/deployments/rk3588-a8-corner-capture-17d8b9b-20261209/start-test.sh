#!/bin/sh
set -eu
stage=preflight
trap 'rc=$?; if [ "$rc" -ne 0 ]; then echo "ERROR: start failed at $stage (exit $rc)" >&2; fi' 0
fail() { echo "ERROR: $*" >&2; exit 1; }
check_sha() {
  actual=$(sha256sum "$1" | cut -d' ' -f1)
  [ "$actual" = "$2" ] || fail "SHA256 mismatch: $1 expected=$2 actual=$actual"
}
case "${1:-}" in ''|--check) ;; *) fail 'Usage: start-test.sh [--check]' ;; esac
echo 'Checking corner capture 17d8b9b candidate files and configuration...'
root=/app/nanotrack_rk3588_corner_capture_17d8b9b_20261209
base=$root
config=$root/config
video=$root
app=$root/bin/viewlink_app
corners=${AI_CORNER_CAPTURE:-1}
case "$corners" in 0|1) ;; *) fail "AI_CORNER_CAPTURE must be 0 or 1" ;; esac
limit=${AI_CONTROL_LIMIT:-0}
case "$limit" in 0|1) ;; *) echo 'AI_CONTROL_LIMIT must be 0 or 1' >&2; exit 2 ;; esac
overlap=${AI_CAMERA_OVERLAP:-1}
case "$overlap" in 0|1) ;; *) fail "AI_CAMERA_OVERLAP must be 0 or 1" ;; esac
fast=${AI_CAMERA_FAST_RESIZE:-1}
worker=${AI_CAMERA_WORKER:-1}
case "$fast:$worker" in 0:0|0:1|1:0|1:1) ;; *) fail 'AI_CAMERA_FAST_RESIZE and AI_CAMERA_WORKER must be 0 or 1' ;; esac
camera=${AI_CAMERA_MOTION:-1}
case "$camera" in 0|1) ;; *) fail "AI_CAMERA_MOTION must be 0 or 1" ;; esac
images=${AI_DEBUG_IMAGES:-0}
case "$images" in 0|1) ;; *) fail 'AI_DEBUG_IMAGES must be 0 or 1' ;; esac
[ "$images" = 0 ] || fail "Use AI_CORNER_CAPTURE for this experiment; AI_DEBUG_IMAGES must stay 0"
[ "$corners" = 0 ] || [ "$camera" = 1 ] || fail "Corner comparison requires AI_CAMERA_MOTION=1"
[ "$(hostname)" = ok3588 ] || fail "Unexpected host: $(hostname)"
wait_ready() {
  waited=0
  echo "Waiting for initialization (up to 30 seconds); pid=$pid log=$log"
  while [ "$waited" -lt 30 ]; do
    kill -0 "$pid" 2>/dev/null || fail "Program exited; see $log/stderr.log"
    if grep -q '^MODEL_INIT .*result=0$' "$log/debug/events.log" 2>/dev/null; then
      fail "Model initialization failed; see $log/stderr.log (pid=$pid)"
    fi
    if [ "$(readlink "/proc/$pid/exe" 2>/dev/null || true)" = "$app" ] &&
       grep -q '^DEBUG_READY ' "$log/debug/events.log" 2>/dev/null &&
       grep -q '^MODEL_INIT .*result=1$' "$log/debug/events.log" 2>/dev/null; then
      return 0
    fi
    sleep 1
    waited=$((waited + 1))
  done
  fail "Initialization not confirmed after 30 seconds; pid=$pid may still be running; inspect $log/stderr.log before restarting"
}
# Re-running this script must not create a second process or report a healthy
# instance as a failed launch. --check still enforces the original preflight gate.
if [ "${1:-}" != --check ]; then
  for proc in /proc/[0-9]*; do
    if [ "$(readlink "$proc/exe" 2>/dev/null || true)" = "$app" ]; then
      pid=${proc##*/}
      debug_dir=$(tr '\000' '\n' < "$proc/environ" | sed -n 's/^AI_DEBUG_DIR=//p')
      case "$debug_dir" in "$root"/log/*/debug) ;; *) fail "Candidate pid=$pid is running with an unknown log directory" ;; esac
      current_corners=$(tr '\000' '\n' < "$proc/environ" | sed -n 's/^AI_CORNER_CAPTURE=//p')
      current_limit=$(tr '\000' '\n' < "$proc/environ" | sed -n 's/^AI_CONTROL_LIMIT=//p')
      current_overlap=$(tr '\000' '\n' < "$proc/environ" | sed -n 's/^AI_CAMERA_OVERLAP=//p')
      current_fast=$(tr '\000' '\n' < "$proc/environ" | sed -n 's/^AI_CAMERA_FAST_RESIZE=//p')
      current_worker=$(tr '\000' '\n' < "$proc/environ" | sed -n 's/^AI_CAMERA_WORKER=//p')
      current_camera=$(tr '\000' '\n' < "$proc/environ" | sed -n 's/^AI_CAMERA_MOTION=//p')
      current_images=$(tr '\000' '\n' < "$proc/environ" | sed -n 's/^AI_DEBUG_IMAGES=//p')
      [ "$current_limit" = "$limit" ] && [ "$current_images" = "$images" ] && [ "$current_camera" = "$camera" ] && [ "$current_fast" = "$fast" ] && [ "$current_worker" = "$worker" ] && [ "$current_overlap" = "$overlap" ] && [ "$current_corners" = "$corners" ] ||
        fail "Candidate pid=$pid uses AI_CONTROL_LIMIT=$current_limit AI_DEBUG_IMAGES=$current_images AI_CAMERA_MOTION=$current_camera AI_CAMERA_FAST_RESIZE=$current_fast AI_CAMERA_WORKER=$current_worker AI_CAMERA_OVERLAP=$current_overlap AI_CORNER_CAPTURE=$current_corners; stop it before changing settings"
      log=${debug_dir%/debug}
      stage="existing process readiness; log=$log"
      wait_ready
      echo "ALREADY RUNNING pid=$pid log=$log; no second process started"
      exit 0
    fi
  done
fi
if [ "${1:-}" != --check ] && { pgrep -x viewlink_app >/dev/null || pgrep -f '[/]app/script/app_watchdog.sh' >/dev/null; }; then
  echo 'Another viewlink_app or watchdog is running; stop it first' >&2
  exit 1
fi
check_sha "$app" c21ead0bc44c2cfb8370fad4897685a44c8278123003cb1e5144fbdaa8a391c5
[ -x "$app" ] || fail "Program lacks execute permission: $app (expected mode 755)"
check_sha "$config/production-deployment.conf" d4beb1615d206379d9cc1786a28f7f6736c691c65b1f28db689026272179380d
check_sha "$config/controller.conf" b02c85cd05b4120a688e4045331805d1525b495be41de21b32771dd2bcedbf6b
# Match the final A/B run, using a private writable copy for each launch.
check_sha "$root/systemconf.seed.ini" 48f90901238f46ceaa5dd7f60790ff41e37e33ded4996f25350fe75054b63803
check_sha "$video/with-video-config" e060e6aa0f774ca50a2574a856c38cd1f400f904befe0e551ff02533cd612ec4
[ -x "$video/with-video-config" ] || fail "Video wrapper lacks execute permission: $video/with-video-config"
echo "Corner capture: first 6 seconds / up to 180 frames of first 6 selections; images <=640 MiB; wait 2 seconds after cancel before stopping."
kind=manual
[ "${1:-}" != --check ] || kind=preflight
log=$root/log/$kind-limit-$limit-$(date +%s)-$$
available_kb=$(df -Pk /app | awk 'END {print $4}')
[ "$corners" = 0 ] || [ "$available_kb" -ge 1572864 ] || fail "Need at least 1.5 GiB free for bounded corner images and logs"
[ "$images" = 0 ] || [ "$available_kb" -ge 2097152 ] ||
  fail 'Need at least 2 GiB free on /app for diagnostic images'
[ "$images" = 1 ] || [ "$available_kb" -ge 786432 ] ||
  fail 'Need at least 768 MiB free on /app for logs'
mkdir -p "$log/debug"
stage="input validation; log=$log"
echo "Checking models; AI_CONTROL_LIMIT=$limit; AI_DEBUG_IMAGES=$images; AI_CAMERA_MOTION=$camera; AI_CAMERA_FAST_RESIZE=$fast; AI_CAMERA_WORKER=$worker; AI_CAMERA_OVERLAP=$overlap; AI_CORNER_CAPTURE=$corners; source=17d8b9b; log=$log"
if ! (cd "$base" && sha256sum -c payload.sha256 && sha256sum -c models.sha256) > "$log/input-check.log" 2>&1; then
  cat "$log/input-check.log" >&2
  fail "Input validation failed; see $log/input-check.log"
fi
cp "$root/systemconf.seed.ini" "$log/systemconf.before.ini"
cp "$root/systemconf.seed.ini" "$log/systemconf.ini"
printf 'AI_CONTROL_LIMIT=%s\nAI_DEBUG_IMAGES=%s\nAI_CAMERA_MOTION=%s\nAI_CAMERA_FAST_RESIZE=%s\nAI_CAMERA_WORKER=%s\nAI_CAMERA_OVERLAP=%s\nAI_CORNER_CAPTURE=%s\n' "$limit" "$images" "$camera" "$fast" "$worker" "$overlap" "$corners" > "$log/parameters.txt"
sha256sum "$app" "$config/production-deployment.conf" "$config/controller.conf" \
  "$root/systemconf.seed.ini" > "$log/inputs.sha256"
# The existing launcher bind-mounts logs onto this hardcoded SDK path.
# Its empty mount point may have been removed with historical candidates.
stage="video namespace validation; log=$log"
sdk_log_target=/app/nanotrack_rk3588_4eea404_20261119/log
[ -f /param_data/systemconf.ini ] || fail 'Missing SDK config mount target: /param_data/systemconf.ini'
mkdir -p "$sdk_log_target"
if ! "$video/with-video-config" "$log/systemconf.ini" "$log" -- /bin/true \
    > "$log/video-preflight.log" 2>&1; then
  cat "$log/video-preflight.log" >&2
  fail "Video namespace validation failed; see $log/video-preflight.log"
fi
if [ "${1:-}" = --check ]; then
  echo "CHECK OK; program not started; log=$log"
  exit 0
fi
stage="launch; log=$log"
echo 'Starting viewlink_app...'
cd /app
nohup env XDG_RUNTIME_DIR=/var/run LD_LIBRARY_PATH=/app/lib:/usr/lib AI_CONTROL_LIMIT="$limit" AI_CAMERA_MOTION="$camera" AI_CAMERA_FAST_RESIZE="$fast" AI_CAMERA_WORKER="$worker" AI_CAMERA_OVERLAP="$overlap" AI_CORNER_CAPTURE="$corners" AI_DEBUG_DIR="$log/debug" AI_DEBUG_IMAGES="$images" \
  "$video/with-video-config" "$log/systemconf.ini" "$log" -- "$app" \
  > "$log/stdout.log" 2> "$log/stderr.log" < /dev/null &
pid=$!
echo "$pid" > "$log/pid"
stage="initialization; log=$log"
wait_ready
ls -l "/proc/$pid/fd" > "$log/fd-map.txt"
uname -a > "$log/runtime.txt"
cat /proc/version >> "$log/runtime.txt"
echo "STARTED pid=$pid log=$log"
echo "DEBUG: images=$images (first 8 seconds per click, up to 240 frames); serial log=$log/debug/events.log"
echo 'Wait at least 5 seconds after the final click before stopping.'

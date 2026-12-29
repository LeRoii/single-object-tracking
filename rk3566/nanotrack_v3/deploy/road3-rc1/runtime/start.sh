#!/bin/sh
# The human operator invokes this script. --check never runs viewlink_app.
set -eu
umask 077
root=/app/road3-rc1
app=$root/bin/viewlink_app
wrapper=$root/bin/with-video-config
loader=/lib/ld-linux-aarch64.so.1
inputs=c6583cabad554243715bf04523fcdde29cb08482050877a2f75dc7f90b0bf636
fail() { echo "RC1 STOP: $*" >&2; exit 1; }
[ "$#" -eq 1 ] || fail 'usage: sh start.sh --check | --start'
case "$1" in --check|--start) mode=$1 ;; *) fail 'choose --check or --start' ;; esac
[ "$(id -u)" = 0 ] && [ "$(uname -m)" = aarch64 ] || fail 'need the A8 device and root'
tr '\000' '\n' < /proc/device-tree/compatible | grep -qx 'rockchip,rk3588' ||
  fail 'RK3588 identification failed'
[ "$(readlink -f "$0")" = "$root/start.sh" ] || fail 'wrong release directory'
cd "$root"
[ "$(pwd -P)" = "$root" ] || fail 'release directory is a symlink'
[ -x "$app" ] && [ -x "$wrapper" ] && [ -x "$loader" ] || fail 'missing executable'
[ -s VERSION ] && [ -s SHA256SUMS ] && [ -s dependencies.sha256 ] || fail 'incomplete package'
grep -qx 'candidate=Road3-RC1' VERSION || fail 'wrong candidate'
grep -qx "inputs_sha256=$inputs" VERSION || fail 'wrong input version'
for dir in bin config lib models; do
  [ -d "$dir" ] && [ ! -L "$dir" ] || fail "missing or redirected $dir"
done
links=$(find bin config lib models -type l -print) || fail 'cannot inspect files'
[ -z "$links" ] || fail 'unexpected symlink'
[ "$(sha256sum config/inputs.sha256 | cut -d' ' -f1)" = "$inputs" ] || fail 'wrong inputs'
sha256sum -c SHA256SUMS >/dev/null || fail 'package checksum failure'
sha256sum -c config/inputs.sha256 >/dev/null || fail 'model/config checksum failure'
sha256sum -c dependencies.sha256 >/dev/null || fail 'device dependency mismatch'
for file in lib/* lib/.[!.]* lib/..?*; do
  [ -e "$file" ] || continue
  [ -f "$file" ] && grep -Fqx "$(sha256sum "$file")" SHA256SUMS || fail "unlisted $file"
done
[ -r /param_data/systemconf.ini ] && [ -s /param_data/systemconf.ini ] || fail 'missing current video config'
[ ! -L runs ] && [ ! -L log ] && [ ! -L private ] || fail 'refuse redirected log directory'
for media in /mnt/sdcard /run/media/mmcblk1p1 /run/media/sdcard /update; do
  for file in "$media"/*.rknn "$media"/*_classes.txt "$media"/*.[zZ][pP][kK] \
              "$media"/S303M32.bin "$media"/ip_bak.txt "$media"/app.zip "$media"/app/newversion; do
    [ ! -e "$file" ] || fail "remove update media or resolve pending update: $file"
  done
done
# No daemon or watchdog is stopped by this script.
no_concurrent_app() {
  for proc in /proc/[0-9]*; do
    [ -r "$proc/comm" ] || continue
    name=$(cat "$proc/comm" 2>/dev/null) || continue
    case "$name" in viewlink_app|app_watchdog*) fail "already active: $name $proc" ;; esac
    target=$(readlink "$proc/exe" 2>/dev/null || :)
    case "$target" in */viewlink_app|*/with-video-config) fail "active: $target $proc" ;; esac
    case "$name" in *sh|busybox)
      if tr '\000' '\n' 2>/dev/null < "$proc/cmdline" | grep -Eq '(^|/)app_watchdog\.sh$'; then
        fail "active watchdog $proc"
      fi ;;
    esac
  done
}
mkdir -p runs log private
chmod 700 private runs
[ -d runs ] && [ -d log ] || fail 'cannot create log directories'
mkdir runs/.launching 2>/dev/null || fail 'another preflight/start or stale runs/.launching'
trap 'rmdir runs/.launching' EXIT
trap 'exit 1' HUP INT TERM
if [ "$mode" = --start ]; then no_concurrent_app; fi
run_id=$(date +%s)-$$
dest=$root/runs/$run_id
mkdir "$dest"
echo "LOG=$dest"
sha256sum /param_data/systemconf.ini > "$dest/video-before.sha256"
private=$root/private/$run_id.ini
[ ! -e "$private" ] && [ ! -L "$private" ] || fail 'private file already exists'
cp /param_data/systemconf.ini "$private"
chmod 600 "$private"
cmp -s /param_data/systemconf.ini "$private" || fail 'config changed during copy'
uname -a > "$dest/runtime.txt"
cat VERSION >> "$dest/runtime.txt"
sha256sum SHA256SUMS dependencies.sha256 >> "$dest/runtime.txt"
if [ -r /sys/kernel/debug/rknpu/version ]; then
  cat /sys/kernel/debug/rknpu/version >> "$dest/runtime.txt" || :
fi
if [ -f /app/bin/viewlink_app ]; then
  sha256sum /app/bin/viewlink_app > "$dest/stock-before.sha256"
fi
df -Pk "$root" > "$dest/space.txt"
[ "$(awk 'END{print $4}' "$dest/space.txt")" -ge 786432 ] ||
  fail 'need at least 768 MiB free for this short logging session'
# Load only the checked app libraries and the device runtime. No inherited test flags.
unset LD_PRELOAD LD_AUDIT AI_DEBUG_DIR
export LD_LIBRARY_PATH="$root/lib:/app/lib:/usr/lib" XDG_RUNTIME_DIR=/var/run
export AI_CONTROL_LIMIT=0 AI_CAMERA_MOTION=0 AI_CAMERA_FUSED_PREPROCESS=0 AI_CAMERA_OVERLAP=0
export AI_CAMERA_FAST_RESIZE=0 AI_CAMERA_WORKER=0 AI_CORNER_CAPTURE=0 AI_DEBUG_IMAGES=0
export AI_DETECTOR_BIG_CORES=1 AI_DETECTOR_TIMING=0
env | grep -E '^(AI_(CONTROL_LIMIT|CAMERA_MOTION|CAMERA_FUSED_PREPROCESS|CAMERA_OVERLAP|CAMERA_FAST_RESIZE|CAMERA_WORKER|CORNER_CAPTURE|DEBUG_IMAGES|DETECTOR_BIG_CORES|DETECTOR_TIMING)|LD_LIBRARY_PATH|XDG_RUNTIME_DIR)=' \
  > "$dest/flags.txt"
"$loader" --list "$app" > "$dest/loader.txt" 2>&1 || fail "check $dest/loader.txt"
grep -q 'not found' "$dest/loader.txt" && fail 'missing library'
awk '$2=="=>" && $3 ~ /^\// {print $3} $1 ~ /^\// {print $1}' "$dest/loader.txt" > "$dest/runtime-paths.txt"
while IFS= read -r library; do
  [ -r "$library" ] || fail "unreadable library $library"
  actual=$(sha256sum "$library") || fail "cannot hash $library"
  echo "$actual" >> "$dest/runtime-libs.sha256"
  # Match any pre-declared device library to the actual loader result.
  # The resolution order can otherwise select a stale /app/lib copy.
  base=${library##*/}
  expected=$(awk -v name="$base" '{n=split($2,p,"/"); if (p[n]==name) print $0}' dependencies.sha256)
  [ -z "$expected" ] || [ "$actual" = "$expected" ] || fail "unexpected dependency: $library"
  case "$library" in "$root"/lib/*)
    grep -Fqx "${actual%% *}  lib/$base" SHA256SUMS || fail "wrong packaged library $base" ;;
  esac
done < "$dest/runtime-paths.txt"
for file in lib/*; do
  [ -f "$file" ] || continue
  grep -Fqx "$root/$file" "$dest/runtime-paths.txt" || fail "unused or shadowed $file"
done
rknn=$(awk '$1=="librknnrt.so" && $2=="=>" {print $3}' "$dest/loader.txt")
[ -r "$rknn" ] || fail 'unresolved RKNN runtime'
digest=$(sha256sum "$rknn" | cut -d' ' -f1)
grep -qx "runtime_sha256=$digest" VERSION || fail 'unexpected resolved librknnrt'
"$wrapper" --check "$run_id" > "$dest/namespace.log" 2>&1 || fail "check $dest/namespace.log"
sha256sum -c "$dest/video-before.sha256" >/dev/null || fail 'active SDK configuration changed'
if [ "$mode" = --check ]; then
  echo 'CHECK OK. Application not started.'
  exit 0
fi
no_concurrent_app
nohup "$wrapper" --start "$run_id" > "$dest/stdout.log" 2> "$dest/stderr.log" </dev/null &
pid=$!
printf '%s\n' "$pid" > "$dest/pid"
echo "RC1 pid=$pid"
ready="AI_READY candidate=Road3-RC1 inputs_sha256=$inputs config=$root/config/production-deployment.conf csv=$root/log/frames.csv controller=$root/config/controller.conf manifest=$root/models/detector/detector-manifest.json road3_staged=1 road3_vehicle_tight_output=1 camera=0 control_limit=0 detector=YOLOv8n-640-INT8 classes=person,rider,vehicle"
waited=0
while [ "$waited" -lt 30 ]; do
  kill -0 "$pid" 2>/dev/null || fail "process exited; see $dest/stderr.log"
  if grep -Fq 'AI_TRACKER operation=tracker_detector_init error=' "$dest/stderr.log"; then
    fail "model initialization failed; stop RC1 before retry, pid=$pid"
  fi
  if [ "$(readlink "/proc/$pid/exe" 2>/dev/null || :)" = "$app" ] &&
     [ -s "$dest/frames.csv" ] && grep -Fqx "$ready" "$dest/stderr.log"; then
    exe_digest=$(sha256sum "/proc/$pid/exe" | cut -d' ' -f1)
    grep -qx "program_sha256=$exe_digest" VERSION || fail "unexpected running program pid=$pid"
    printf 'running_program_sha256=%s\n' "$exe_digest" >> "$dest/runtime.txt"
    echo "RC1 AI_READY pid=$pid log=$dest. Verify live video and control manually."
    exit 0
  fi
  sleep 1
  waited=$((waited + 1))
done
fail "initialization unconfirmed; pid=$pid may still be running; inspect and stop RC1 before retry"

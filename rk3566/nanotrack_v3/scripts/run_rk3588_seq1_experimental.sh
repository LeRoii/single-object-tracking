#!/usr/bin/env bash
set -euo pipefail

usage() {
  printf 'Usage: %s\n' "$(basename "$0")"
  printf 'Run the seq1 experimental interactive build with official NanoTrack weights.\n'
  printf 'Set NT_DISPLAY to override display :0. Edit config/interactive.conf to change the video.\n'
  printf 'Saves frame records and logs in runs/trial-*; video recording is disabled.\n'
}

if [[ "${1:-}" == --help || "${1:-}" == -h ]]; then
  usage
  exit 0
fi
if (( $# != 0 )); then
  usage >&2
  exit 2
fi

root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
program="$root/bin/nanotrack_v3"
base_config="$root/config/interactive.conf"
trial_profile="$root/config/rk3588-seq1-local-recovery.conf"
official_models=/home/neardi/Project/SOT/nt-ten-target-33f34ba/assets/models

for path in "$program" "$base_config" "$trial_profile" "$official_models/manifest.json"; do
  if [[ ! -f "$path" ]]; then
    printf 'Missing required file: %s\n' "$path" >&2
    exit 1
  fi
done
if [[ ! -x "$program" ]]; then
  printf 'Program is not executable: %s\n' "$program" >&2
  exit 1
fi

mkdir -p "$root/runs"
run_dir="$(mktemp -d "$root/runs/trial-$(date +%Y%m%d-%H%M%S)-XXXX")"
run_config="$run_dir/interactive.conf"
sed -e "s|^controller_config=.*|controller_config=$trial_profile|" \
    -e "s|^model_dir=.*|model_dir=$official_models|" \
    "$base_config" > "$run_config"
if ! grep -qx "controller_config=$trial_profile" "$run_config" ||
   ! grep -qx "model_dir=$official_models" "$run_config"; then
  printf 'Missing controller_config or model_dir in %s\n' "$base_config" >&2
  exit 1
fi
sha256sum "$program" "$run_config" "$trial_profile" \
  "$official_models/manifest.json" > "$run_dir/inputs.sha256"
if [[ -f "$root/source-commit.txt" ]]; then
  cp "$root/source-commit.txt" "$run_dir/source-commit.txt"
fi

printf 'Experimental profile: %s\n' "$trial_profile"
printf 'Official weights: %s\n' "$official_models"
printf 'Display: %s\nOutput: %s\nVideo recording: disabled\n' \
  "${NT_DISPLAY:-:0}" "$run_dir"
printf 'Press R, click the target, D to switch views, Esc to cancel, Q to quit.\n'
set +e
DISPLAY="${NT_DISPLAY:-:0}" stdbuf -oL -eL "$program" \
  --config "$run_config" --output-video '' \
  --output-boxes "$run_dir/frames.csv" \
  --session-metadata "$run_dir/session.json" 2>&1 | tee "$run_dir/run.log"
pipeline_status=("${PIPESTATUS[@]}")
set -e
printf '%s\n' "${pipeline_status[0]}" > "$run_dir/exit_code"
printf 'Output: %s\nProgram exit: %s\n' "$run_dir" "${pipeline_status[0]}"
if (( pipeline_status[1] != 0 )); then
  exit "${pipeline_status[1]}"
fi
exit "${pipeline_status[0]}"

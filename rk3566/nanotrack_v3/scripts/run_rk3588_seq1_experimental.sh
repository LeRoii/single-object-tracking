#!/usr/bin/env bash
set -euo pipefail

usage() {
  printf 'Usage: %s [--video /absolute/path/to/video] [--async-detector]\n' "$(basename "$0")"
  printf 'Run the experimental interactive build with official NanoTrack weights.\n'
  printf 'Set NT_DISPLAY to override display :0. Default video comes from config/interactive.conf.\n'
  printf 'Saves frame records and logs in runs/trial-*; video recording is disabled.\n'
  printf 'Current-frame synchronous detector is the default; --async-detector compares worker timing.\n'
}

if [[ "${1:-}" == --help || "${1:-}" == -h ]]; then
  usage
  exit 0
fi
video_override=
detector_mode=sync
while (( $# )); do
  case "$1" in
    --video)
      if (( $# < 2 )) || [[ -n "$video_override" ]]; then
        usage >&2
        exit 2
      fi
      video_override=$2
      shift 2 ;;
    --async-detector)
      detector_mode=async
      shift ;;
    *)
      usage >&2
      exit 2 ;;
  esac
done

root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
program="$root/bin/nanotrack_v3"
base_config="$root/config/interactive.conf"
trial_profile="$root/config/rk3588-seq1-tracklet-hold.conf"
official_models=/home/neardi/Project/SOT/nt-ten-target-33f34ba/assets/models
detector_models="$root/models"
detector_model="$detector_models/yolov8n-visdrone9-rk3588-fp16-416.rknn"
detector_manifest="$detector_models/detector-manifest.json"
detector_labels="$detector_models/visdrone9.txt"

for path in "$program" "$base_config" "$trial_profile" "$official_models/manifest.json" \
            "$detector_model" "$detector_manifest" "$detector_labels"; do
  if [[ ! -f "$path" ]]; then
    printf 'Missing required file: %s\n' "$path" >&2
    exit 1
  fi
done
if [[ ! -x "$program" ]]; then
  printf 'Program is not executable: %s\n' "$program" >&2
  exit 1
fi
if [[ -n "$video_override" && ! -f "$video_override" ]]; then
  printf 'Video file does not exist: %s\n' "$video_override" >&2
  exit 1
fi

mkdir -p "$root/runs"
run_dir="$(mktemp -d "$root/runs/trial-$(date +%Y%m%d-%H%M%S)-XXXX")"
run_config="$run_dir/interactive.conf"
while IFS= read -r line || [[ -n "$line" ]]; do
  case "$line" in
    controller_config=*) printf 'controller_config=%s\n' "$trial_profile" ;;
    model_dir=*) printf 'model_dir=%s\n' "$official_models" ;;
    detector_model=*) printf 'detector_model=%s\n' "$detector_model" ;;
    detector_manifest=*) printf 'detector_manifest=%s\n' "$detector_manifest" ;;
    detector_labels=*) printf 'detector_labels=%s\n' "$detector_labels" ;;
    video=*)
      if [[ -n "$video_override" ]]; then
        printf 'video=%s\n' "$video_override"
      else
        printf '%s\n' "$line"
      fi ;;
    *) printf '%s\n' "$line" ;;
  esac
done < "$base_config" > "$run_config"
if ! grep -qx "controller_config=$trial_profile" "$run_config" ||
   ! grep -qx "model_dir=$official_models" "$run_config" ||
   ! grep -q '^video=' "$run_config"; then
  printf 'Missing controller_config, model_dir or video in %s\n' "$base_config" >&2
  exit 1
fi
video_path=$(sed -n 's/^video=//p' "$run_config" | head -n 1)
if [[ ! -f "$video_path" ]]; then
  printf 'Video file does not exist: %s\n' "$video_path" >&2
  exit 1
fi
sha256sum "$program" "$run_config" "$trial_profile" \
  "$official_models/manifest.json" "$detector_model" \
  "$detector_manifest" "$detector_labels" > "$run_dir/inputs.sha256"
if [[ -f "$root/source-commit.txt" ]]; then
  cp "$root/source-commit.txt" "$run_dir/source-commit.txt"
fi

printf 'Experimental profile: %s\n' "$trial_profile"
printf 'Official weights: %s\n' "$official_models"
printf 'Detector model: %s\n' "$detector_model"
printf 'Input video: %s\n' "$video_path"
printf 'Detector timing: %s\n' "$detector_mode"
printf 'Display: %s\nOutput: %s\nVideo recording: disabled\n' \
  "${NT_DISPLAY:-:0}" "$run_dir"
printf 'Press R, click the target, D to switch views, Esc to cancel, Q to quit.\n'
set +e
detector_args=()
if [[ "$detector_mode" == sync ]]; then
  detector_args+=(--synchronous-detector)
fi
DISPLAY="${NT_DISPLAY:-:0}" stdbuf -oL -eL "$program" \
  --config "$run_config" "${detector_args[@]}" --output-video '' \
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

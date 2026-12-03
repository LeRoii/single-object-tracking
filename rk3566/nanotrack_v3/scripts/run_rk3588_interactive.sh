#!/usr/bin/env bash
set -euo pipefail

usage() {
  printf 'Usage: %s [official|g5000]\n' "$(basename "$0")"
  printf 'Set NT_DISPLAY to override the board display (default :0).\n'
  printf 'Saves frames.csv, session.json and run.log; video recording is disabled.\n'
}

if [[ "${1:-}" == --help || "${1:-}" == -h ]]; then
  usage
  exit 0
fi
if (( $# > 1 )); then
  usage >&2
  exit 2
fi

weight="${1:-official}"
if [[ "$weight" != official && "$weight" != g5000 ]]; then
  usage >&2
  exit 2
fi

program_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
program="$program_dir/bin/nanotrack_v3"
config="$program_dir/config/interactive.conf"
g5000_dir=/home/neardi/Project/SOT/nt-gt-weight-compare-b693910/g5000

if [[ ! -x "$program" || ! -f "$config" ]]; then
  printf 'Missing program or config in %s\n' "$program_dir" >&2
  exit 1
fi
if [[ "$weight" == g5000 && ! -f "$g5000_dir/manifest.json" ]]; then
  printf 'Missing g5000 model directory: %s\n' "$g5000_dir" >&2
  exit 1
fi

mkdir -p "$program_dir/runs"
run_dir="$(mktemp -d "$program_dir/runs/manual-${weight}-$(date +%Y%m%d-%H%M%S)-XXXX")"
command=(
  "$program" --config "$config"
  --output-video ""
  --output-boxes "$run_dir/frames.csv"
  --session-metadata "$run_dir/session.json"
)
if [[ "$weight" == g5000 ]]; then
  command+=(--model-dir "$g5000_dir")
fi

printf 'Weight: %s\nDisplay: %s\nOutput: %s\n' "$weight" "${NT_DISPLAY:-:0}" "$run_dir"
printf 'Video recording: disabled\n'
printf 'Press R, then click the target. Press D to switch Display/Debug view; Q quits.\n'
set +e
DISPLAY="${NT_DISPLAY:-:0}" stdbuf -oL -eL "${command[@]}" 2>&1 | tee "$run_dir/run.log"
pipeline_status=("${PIPESTATUS[@]}")
set -e
printf '%s\n' "${pipeline_status[0]}" > "$run_dir/exit_code"
printf 'Output: %s\nProgram exit: %s\n' "$run_dir" "${pipeline_status[0]}"
if (( pipeline_status[1] != 0 )); then
  exit "${pipeline_status[1]}"
fi
exit "${pipeline_status[0]}"

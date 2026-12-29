# NanoTrack V3 Long-term Tracker for RK3566

This project uses the existing three-model NanoTrack V3 RKNN deployment and
adds a timestamp-driven long-term controller around it. The controller keeps an
immutable anchor template and a cautiously updated recent template, predicts
motion, rejects unreliable observations, performs bounded regional recovery,
and exposes an asynchronous detector adapter. Detector arguments are optional;
when they are omitted, the executable uses `NullDetectorAdapter` and requires
no detector model.

The thresholds in `config/visible-default.conf` and
`config/infrared-default.conf` are bring-up defaults with `calibrated=false`.
They are not product thresholds and must be calibrated independently for the
two modalities.

## Recovery for unknown target classes

An `UNKNOWN` target can recover through NanoTrack candidate verification without
detector support. Both `recovery_requires_detector_support` and
`recovery_conflict_requires_detector` apply only to known (`FIXED` or
`ESTABLISHED`) classes. They do not make an UNKNOWN session wait for detector
requests that its class policy cannot issue.

UNKNOWN recovery still requires the configured minimum search age, repeated
reliable observations of one consistent candidate, and the existing geometry
and template checks. Current identity conflicts reject recovery. After competing
evidence expires, fresh tracker confirmations can recover without detector
evidence, even if a conflict occurred earlier. The full-object distance guard
continues to reject distant unsupported lookalikes. Template application must
succeed before the recovered observation is committed. This changes recovery
eligibility only; the response thresholds that enter search remain unchanged.

## Clean-checkout host verification

From this directory, build and test the RKNN-independent logic with:

```bash
python3 -m venv .venv-host
.venv-host/bin/python -m pip install pytest==9.1.1
cmake -S . -B build-host -DBUILD_TESTING=ON -DENABLE_RKNN_RUNTIME=OFF
cmake --build build-host -- -j2
ctest --test-dir build-host --output-on-failure
.venv-host/bin/python -m pytest -q \
  tests/test_model_manifest.py tests/test_detector_manifest.py
```

The generated `models/yolov8n-rk3566-fp16.rknn` is intentionally ignored by
Git. To reproduce it, use RKNN Toolkit2 2.3.2 on an x86-64 conversion host and
the optimized ONNX identity recorded in the manifest:

```bash
python3 -m venv .venv-rknn
.venv-rknn/bin/python -m pip install -r requirements-convert.txt
mkdir -p artifacts/model-source models
curl -fL \
  'https://ftrg.zbox.filez.com/v2/delivery/data/95f00b0fc900458ba134f8b180b3f7a1/examples/yolov8/yolov8n.onnx' \
  -o artifacts/model-source/yolov8n.onnx
printf '%s  %s\n' \
  '0c8716701f471067932b797eeb67c8e5db47c693c2557c881d7679ec12e21bc5' \
  'artifacts/model-source/yolov8n.onnx' | sha256sum -c -
.venv-rknn/bin/python tools/convert_yolov8_rk3566.py \
  --onnx artifacts/model-source/yolov8n.onnx \
  --output models/yolov8n-rk3566-fp16.rknn \
  --manifest models/detector-manifest.json \
  --labels models/coco80.txt \
  --source-url 'https://ftrg.zbox.filez.com/v2/delivery/data/95f00b0fc900458ba134f8b180b3f7a1/examples/yolov8/yolov8n.onnx' \
  --source-repository 'https://github.com/airockchip/rknn_model_zoo' \
  --source-commit 837db8e992815ff8647eadb709f07067f4bc3a71 \
  --output-count 9
```

Alternatively, restore the exact 8,097,993-byte RKNN artifact whose SHA-256 is
`4d53a9b1e12996556294be8e099fe2dc0815d5c9cfdc327edfe350832baf8cf6`.
In either case, run:

```bash
python3 tools/verify_detector_manifest.py \
  --manifest models/detector-manifest.json
```

The verifier checks the model/label hashes and the manifest's declared RK3566
FP16, RGB/NHWC 640x640 and 6/9-output contract. The board runtime separately
queries and validates the RKNN artifact's actual input/output tensor metadata.

## Board build

For RK3588 recent/safe candidate verification, build the committed tree with
`-DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENABLE_RKNN_RUNTIME=ON
-DCMAKE_CXX_FLAGS=-Werror=switch` and the board's RKNN headers and runtime.
Run the complete native CTest suite before running the video. The candidate
uses `config/visible-recent-safe-v1.conf` (`calibrated=false`) and writes
tracking schema v17. Run each target with its own initial ROI and output
directory, then run `scripts/verify_board.sh` with `EXPECTED_RKNN_TARGET=rk3588`
and the repository's `scripts/evaluate_occ_video_1.py` with the matching
`--target-id` and `--scope full`. The verifier checks the JSONL companion
when the session metadata advertises it. For archived v10–v16 runs set
`EXPECTED_TRACKING_SCHEMA` to the recorded version and use the original
evaluator. The [Road3 RK3588 candidate](docs/road3-rk3588.md) additionally
needs `tools/verify_detector_manifest.py` and `tools/rknn_targets.py` next to
the scripts directory. The separate `CHECK_HOST_ONNX=1` mode verifies only
host diagnostics.

The RK3566 native build uses:

```bash
cmake -S . -B build -DBUILD_TESTING=ON -DENABLE_RKNN_RUNTIME=ON \
  -DOpenCV_DIR=/home/cat/ThirdParty/OpenCV4100/lib/cmake/opencv4 \
  -DRKNN_INCLUDE_DIR=/home/cat/ThirdParty/rknpu2_v2.3.2/librknn_api/include \
  -DRKNN_LIBRARY=/home/cat/ThirdParty/rknpu2_v2.3.2/librknn_api/aarch64/librknnrt.so
cmake --build build -- -j2
ctest --test-dir build --output-on-failure
```

Deployments are versioned below the isolated long-term root and never replace
the earlier `/home/cat/Project/SOT/nanotrack_v3` project or an existing release:

```bash
SSH_PORT=10022 SSH_CONTROL_PATH=/tmp/codex_rk_ctrl \
  ./scripts/deploy_board.sh cat@127.0.0.1
# default release:
# /home/cat/Project/SOT/nanotrack_v3_longterm/releases/rk3566-yolov8-detector
```

Set `DEPLOY_RELEASE_NAME` to create a second immutable release. The script
rejects an existing destination instead of updating it in place.

Before the full tracker is run, the detector can be checked independently:

```bash
export DETECTOR_TEST_IMAGE=/absolute/path/to/bus.jpg
test -s "$DETECTOR_TEST_IMAGE"
mkdir -p artifacts
./build/yolo_detector_smoke \
  --model models/yolov8n-rk3566-fp16.rknn \
  --manifest models/detector-manifest.json \
  --labels models/coco80.txt \
  --image "$DETECTOR_TEST_IMAGE" --conf 0.25 --nms 0.45 --class-id -1 \
  --output-image artifacts/yolo-smoke.jpg \
  --output-csv artifacts/yolo-smoke.csv
```

The smoke executable performs manifest, file-hash, target, input, output and
class-contract validation before inference. It writes both an annotated image
and a candidate CSV; an empty candidate list is valid, but missing output
artifacts are not.

## Headless run

Videos and images are deliberately not versioned. Set `TRACKER_TEST_VIDEO` to
an operator-supplied video, verify its identity separately, and choose the
first-frame box for that exact input before running:

```bash
export TRACKER_TEST_VIDEO=/absolute/path/to/input.mp4
test -s "$TRACKER_TEST_VIDEO"
mkdir -p artifacts
./build/nanotrack_v3 \
  --video "$TRACKER_TEST_VIDEO" \
  --bbox 244,161,74,70 \
  --model-dir models \
  --output-video artifacts/output.avi \
  --output-boxes artifacts/bboxes.csv
```

The legacy command remains valid and uses built-in visible-light defaults. A
configuration-explicit run is:

```bash
./build/nanotrack_v3 \
  --video "$TRACKER_TEST_VIDEO" \
  --bbox 244,161,74,70 \
  --model-dir models \
  --sensor visible \
  --controller-config config/visible-default.conf \
  --output-video artifacts/output-long-term.avi \
  --output-boxes artifacts/output-long-term.csv \
  --session-metadata artifacts/output-long-term.metadata.json
```

`--sensor infrared` must be paired with an infrared config. The program fails
if the CLI modality and config modality disagree.

## RK3566 interactive debug run

The interactive mode is intended for a development board with a local desktop,
display, keyboard, and mouse. It requires an OpenCV build with the `highgui`
component and a valid GUI environment such as `DISPLAY=:0`. The headless mode
above is unchanged.

The shipped profile contains the video, NanoTrack model, controller and
detector candidate paths. Start it with one program argument:

```bash
export DISPLAY=:0
./build/nanotrack_v3 --config config/interactive-debug.conf
```

Runtime config files use strict `key=value` syntax. Blank lines and comments
beginning with `#` are ignored. The supported keys correspond to the CLI
options, using underscores instead of hyphens: `video`, `bbox`, `model_dir`,
`output_video`, `output_boxes`, `max_frames`, `start_frame`, `end_frame`,
`output_size`, `interactive`, `sensor`, `controller_config`,
`session_metadata`, `detector_model`, `detector_manifest`, `detector_labels`,
`detector_class_id`, `detector_conf`, and `detector_nms`. `interactive` accepts
only `true` or `false`.

Paths in a config file are resolved relative to that file, so the command does
not depend on the shell's working directory. Explicit CLI values override the
file for one-off experiments, for example:

```bash
./build/nanotrack_v3 --config config/interactive-debug.conf \
  --video /tmp/another-test.mp4 --start-frame 300
```

Unknown or duplicate config keys, malformed values, and partial detector file
sets fail before model startup. Existing CLI-only commands remain supported.

The 2026-11-22 official-weight ten-car candidate has an explicit frozen
controller profile: `config/rk3588-ten-car-identity.conf`. It is byte-identical
to the profile used by source `afb78f3` in the 35 RK3588 runs (SHA-256
`9c1d6c356085291aee1b76a62a3fa5969e596dd2d93b45b484568099467e0c46`).
Select it with `--controller-config config/rk3588-ten-car-identity.conf` and
`--camera-motion true`; file replay additionally used `--replay-fps 30`,
`--detector-class-id 2`, each target's first-frame ground-truth `--bbox`, and
`--output-video ""`. Keep the matching official tracker and VisDrone9 assets
from the board-validation record. Existing defaults are not silently changed.
The older `*-candidate.conf` files describe historical experiments and are not
interchangeable with this tested profile. The 35 runs found no wrong identity
or incorrect recovery under the user's identity-priority review; the original
strict evaluator still has failures. This integration is not pod acceptance
and does not replace an already deployed board executable or launcher.

For headless file-replay diagnostics, `--replay-fps 30` caps frame admission to
30 FPS without changing source video timestamps or skipping frames. Slow frames
do not trigger catch-up bursts. The default, `--replay-fps 0`, remains unpaced;
positive rates from 0.1 to 1000 are accepted, only in headless mode. This CLI-only
option is recorded in session JSON and the startup log. Pipeline latency excludes
the pacing wait. With asynchronous detection, processing faster than the source
frame rate can make detector results arrive several video frames later; compare
rates explicitly rather than using video encoding to slow down a test. Use
`--output-video ""` to disable video recording. A paced replay is diagnostic
evidence, not proof of behavior at other input rates or on a live camera.

The shipped profile omits `bbox`, pauses on its first frame, and waits for a
mouse selection.

On the RK3588 final accepted Debug candidate, the profile is also deployed at
the candidate root. From a terminal opened in the RK3588 graphical desktop
(where `DISPLAY` is already set), run the current accepted binary and
configuration with:

```bash
cd /home/neardi/Project/SOT/occ-candidate-e865c78
./build/nanotrack_v3 --config rk3588-interactive-debug.conf
```

This profile loads the C012 `visible-occlusion-calibrated.conf`, the RK3588
tracker and VisDrone9 detector artifacts, and writes the latest manual Debug
run to `/tmp/rk3588-interactive-debug.avi`, `.csv`, and `.json`. It deliberately
contains no `bbox`: draw the initial ROI with the mouse, then press `Space` to
play. Re-running the command replaces those fixed `/tmp` Debug artifacts. A
headless SSH shell does not inherit the desktop display; use `DISPLAY=:0` before
the executable there if remote GUI startup is required.

The controls are:

- `N` or Right Arrow: decode and process exactly one next frame, then remain
  paused;
- `Space`: toggle continuous playback at the fastest processing rate, using a
  1 ms GUI event wait between frames;
- `R`: pause and select an ROI on the currently displayed source frame;
- `Q` or `Esc`: quit. While the ROI selector is active, `Esc` or `C` cancels
  that selection and returns to the paused player; `Enter` or `Space` confirms
  the drawn ROI.

Interactive mode does not save video, CSV, or metadata by default, so software
MJPEG encoding cannot stall the GUI. Add `--output-video`, `--output-boxes`, or
`--session-metadata` explicitly to save the corresponding artifact. Before the
first ROI is accepted, video navigation does not invoke NanoTrack. The first
accepted ROI initializes the tracker. Pressing `R` again resets the
anchor/recent templates, motion state, recovery state, and detector
confirmation state at the current frame. A reset is printed as an
`INITIALIZED` console line; when outputs are enabled, it does not duplicate the
already-written source frame. The following frame is tracked from the new ROI.

Supplying both `--interactive` and `--bbox X,Y,W,H` initializes immediately at
`--start-frame`, while retaining pause, step, play, and re-selection controls.
Manually selected boxes are explicit operator initialization; detector boxes
remain provisional hypotheses and still cannot directly produce
`control_valid=1`.

The interactive window draws each stage separately. Cyan is the motion
prediction, magenta is the raw detector candidate, orange is the detector
probe actually searched by NanoTrack, blue/yellow are anchor/recent NanoTrack
observations, green is an accepted control box, and red is the
`REJECTED NO_CTRL` status. These overlays are Debug evidence only; seeing a
magenta or orange box never authorizes control. Saved non-interactive output
keeps the existing single-box rendering.

To enable detector-assisted recovery, supply the model, manifest, and labels as
one all-or-none set. The thresholds below are uncalibrated bring-up defaults:

```bash
./build/nanotrack_v3 \
  --video "$TRACKER_TEST_VIDEO" \
  --bbox 244,161,74,70 \
  --model-dir models \
  --detector-model models/yolov8n-rk3566-fp16.rknn \
  --detector-manifest models/detector-manifest.json \
  --detector-labels models/coco80.txt \
  --detector-class-id 0 \
  --detector-conf 0.25 \
  --detector-nms 0.45 \
  --output-video artifacts/output-detector.avi \
  --output-boxes artifacts/output-detector.csv
```

Use class `-1` to retain every detector class. Confidence and NMS values must
be finite and strictly between zero and one. Supplying only part of the three
detector-file set is rejected before model startup.

Detector recovery has two explicit controller modes:

- `detector_target_mode=full_object` is the default for whole persons and
  vehicles. A detector bbox is a provisional target hypothesis, but cannot
  authorize control without agreeing anchor/recent NanoTrack evidence and
  same-candidate 2-of-3 confirmation.
- `detector_target_mode=subtarget` is for a face, vehicle part, or arbitrary
  initial subtarget. The detector bbox is only a search region. Up to
  `detector_subtarget_max_probes` bounded locations are checked while retaining
  the last accepted subtarget width and height.

Before either mode queues a detector candidate, its center distance from the
same-frame motion prediction is divided by the frame diagonal. The result must
be no greater than `detector_candidate_max_center_ratio` (default `0.15`).
Candidates that pass are ordered by distance first and confidence second;
the hard limit is not relaxed in `LOST`. A batch whose otherwise-valid boxes
all fail this gate reports `POSITION_REJECTED`. This strict bring-up policy
prevents large jumps but intentionally sacrifices far-away reacquisition.

Once a candidate produces agreeing NanoTrack evidence, its generated candidate
id is locked for the three-frame confirmation window. Pending candidates and
new detector batches cannot contribute confirmations to that lock.
If one detector batch contains more than one candidate of the candidate's
class, every such hypothesis is marked same-class ambiguous and is prohibited
from entering the lock. This conservative rule prefers continued
`control_valid=false` over an identity switch until target-specific appearance
or ReID evidence is available.

For a retained run, verify source-coordinate boxes, schema-v7 metadata, model
hashes, detector state and output frame count with:

```bash
./scripts/verify_board.sh \
  artifacts/retained-run models EXPECTED_OUTPUT_FRAMES \
  SOURCE_FRAME_WIDTH SOURCE_FRAME_HEIGHT \
  models/yolov8n-rk3566-fp16.rknn \
  models/detector-manifest.json models/coco80.txt
```

`ARTIFACT_DIR` must contain `run.log`, `bboxes.csv`, `output.avi`,
`manifest.json`, and `session-metadata.json`. The width and height arguments
refer to the source/CSV coordinate system, not a downscaled preview video.

## Outputs and safety contract

The schema-v7 CSV contains one row for initialization and one row for each
processed frame. It records:

- monotonic timestamp, controller state, quality, `control_valid`, horizontal
  box, recovery and template actions;
- raw anchor/recent score, penalized peak, PSR, APCE and peak margin;
- template agreement, motion/shape residuals, search scale and hypothesis
  source;
- detector configured/ready/requested state, request and completed-batch frame
  identity, worker/error status, batch age, raw/filtered candidate counts,
  candidate class/confidence selected for NanoTrack verification, and segmented
  detector timing;
- detector target mode, candidate id and region, same-class candidate count and
  ambiguity state, probe index, lock state, and confirmation attempt/hit
  counts;
- the independent motion-predicted box, active detector candidate center
  ratio, and per-batch position-valid/position-rejected counts;
- occlusion-HOLD trigger/remaining count, frozen reference size, observed size
  ratios, and explicit tracker/detector skip flags;
- tracker/runtime latency and full video-pipeline latency (decode, tracking,
  overlay, and encode).

During `OCCLUSION_HOLD`, detector submission is skipped. NanoTrack runs on
search and confirmation probe frames; other coast frames have `tracker_ms=0`,
and that zero is excluded from the
reported mean tracker inference latency. `runtime_ms` and `pipeline_ms` remain
positive. All post-NMS detector diagnostics are shown in interactive Debug:
purple means a valid raw hypothesis with no rejection reason, gray means a
position-, capacity-, stale-, frame-, or HOLD-rejected raw hypothesis,
deep-red text means invalid geometry, and orange is the active NanoTrack
verification probe. `PASS` does not imply `queued=1`, and no raw detector box
can directly authorize `control_valid`.

Only a row with `control_valid=1` may drive a gimbal or downstream control
loop. HOLD may authorize bounded motion prediction; other recovery rows can
contain predicted boxes without control authorization.

Schema 9 logs controller diagnostics directly: `occlusion_reference_source`
identifies the partial/full stable median; reference width/height and
width/height ratios are optional. Suspicion active/start/clear and
`suspicion_frames`, `clean_frames`, `width_shrink_frames`, and
`height_shrink_frames` describe the controller's evidence history. The
`severe`, `gradual`, `template`, `peak_margin`, and `motion_residual`
`occlusion_*_evidence` flags and `occlusion_trigger_reason` are its decisions.
`occlusion_coast_age_frames`, `occlusion_probe_type`,
`occlusion_probe_confirmation_hits/required`, and
`motion_control_authorized` describe the coast output. Session metadata
records the twelve effective adaptive configuration values. The old
`occlusion_trigger_consecutive_unreliable` is retained for provenance and is
not the coast trigger.

In the following metadata keys the common prefix is `occlusion_`:
`probe_interval_frames` is the search cadence; `gradual_dimension_ratio`
is the cumulative size threshold; `gradual_consecutive_frames` counts
shrink steps; `min_reference_samples` sets the minimum stable samples;
`shrink_step_ratio` defines a shrink step; `suspicion_clear_frames` counts
clean frames; `peak_margin_drop` is the peak-margin drop threshold;
`motion_residual_threshold` is the normalized motion residual threshold;
`confirmation_iou`, `confirmation_center_distance`,
`confirmation_max_area_log_change`, and
`confirmation_max_aspect_log_change` set the four cross-frame confirmation
geometry gates. Values come from the effective ControllerConfig.

Those metadata keys are `occlusion_probe_interval_frames`,
`occlusion_gradual_dimension_ratio`, `occlusion_gradual_consecutive_frames`,
`occlusion_min_reference_samples`, `occlusion_shrink_step_ratio`,
`occlusion_suspicion_clear_frames`, `occlusion_peak_margin_drop`,
`occlusion_motion_residual_threshold`, `occlusion_confirmation_iou`,
`occlusion_confirmation_center_distance`,
`occlusion_confirmation_max_area_log_change`, and
`occlusion_confirmation_max_aspect_log_change`. Probe gate fields report
per-template score and motion geometry, template agreement, and cross-frame
IoU/center/area/aspect checks; empty means unevaluated. The rejection reason
and probe/motion boxes are controller output, not new UI decisions.

The CSV prefixes `occlusion_probe_motion_` and `occlusion_probe_` with
`x/y/width/height` are respectively the motion prediction and the selected
probe observation; empty means unavailable. The per-template
`occlusion_probe_anchor/recent_reliable` and
`occlusion_probe_anchor/recent_{score,center,area,aspect}_gate` report each
template's evaluated gates. `occlusion_probe_template_gate` is template
agreement. `occlusion_probe_cross_{iou,center,area,aspect}` and
`occlusion_probe_cross_gate` report the individual and combined cross-frame
checks. `occlusion_probe_rejection` uses priority: `MISSING_TEMPLATE`,
`QUALITY_OR_MOTION_GEOMETRY`, `TEMPLATE_AGREEMENT`, `MISSING_CANDIDATE`,
`CONFIRM_GEOMETRY`, otherwise `NONE`. Gate fields are empty when not
evaluated. Overlay `selected_quality/center/area/aspect` describe the
selected observation, while anchor/recent gate labels are separate.

The structured events `occlusion_suspicion_start/clear`,
`occlusion_coast_enter/tick/exit`, `occlusion_probe_search/confirm/rejected`
and `occlusion_reacquired` include frame, age, reference and ratios,
suspicion/shrink/clean counters, remaining budget, evidence flags, trigger
reason, probe type/hits/gates/rejection, motion/probe/control boxes and control
authorization when available. They consume controller/runtime output; the
reacquisition frame retains its pre-reset reference and reason.

The trigger frame is age 1; ages 1–12 are inclusive. With default interval 5,
SEARCH occurs at ages 5 and 10, and a successful search schedules CONFIRM on
the next processed frame (ages 6 or 11). Green `CTRL MOTION COAST` is a
bounded motion prediction, not a current-frame visual observation. Search and
confirm boxes are non-green observations until confirmation. Detector
candidates never directly authorize control. The defaults are uncalibrated
(`calibrated=false`); real-video calibration and board acceptance remain
separate.

If `--session-metadata` is omitted, metadata is written next to the CSV as
`OUTPUT.csv.metadata.json`. It records the model manifest fingerprint, RKNN
API/driver versions, timing fallback, threshold identity, calibration marker,
and latency summary. Schema-v7 metadata also records the detector target mode,
`detector_candidate_max_center_ratio`,
and has a detector section containing
artifact paths and SHA-256 identities, tensor descriptions, detector RKNN
API/driver versions, thresholds, `calibrated=false`, and request/completion/
rejection/error counters. Disabled runs retain that section with
`enabled=false` and zero counters so runs remain directly comparable.

The final console summary separates tracker latency, controller runtime latency,
and video-pipeline latency. `runtime_fps` excludes video I/O and rendering;
`end_to_end_fps` is derived from the per-frame pipeline measurement that includes
decode, tracking, overlay, and encode. Only measurements obtained on the actual
RK3566 board are board-performance evidence.

## Detector integration point

Implement `DetectorAdapter` from `include/detector_adapter.hpp`. Requests carry
`frame_id`, monotonic timestamp, ROI, and a maximum of three candidates.
In `full_object` mode a returned bbox can be a provisional target hypothesis;
in `subtarget` mode it is only a search region and cannot replace subtarget
geometry. In both modes the controller requires agreeing anchor/recent
NanoTrack verification plus same-candidate 2-of-3 confirmation. Results older
than 150 ms or not tied to a known request are rejected.

## Verified scope and known limitations

The current RK3566 evidence is documented in
`docs/detector-board-verification.md`. The board-native build, unit tests,
official-image inference, detector-enabled video inference, detector-disabled
regression and a 1267-second run completed with bounded one-request/one-result
queue behavior. These results do not establish product-quality long-term
recovery:

- the generic COCO detector, confidence/NMS values and controller thresholds
  remain uncalibrated;
- the tested person and car videos did not recover the target after the main
  long-term loss, even though detector candidates reached NanoTrack
  verification;
- same-class ambiguity has no ReID or target-specific appearance retrieval, so
  ambiguous detector batches are deliberately prevented from locking and may
  increase recovery delay or prevent recovery;
- the FP16 model is a function-first artifact, not an optimized INT8 release;
- the 1267-second run returned repeatedly to about 149 MB RSS, but periodic
  peaks rose to 446 MB and VmHWM reached 477 MB, so the video writer/buffering
  path still needs memory investigation;
- measured FPS values are observations without a performance pass threshold.

Only schema-v7 rows with `control_valid=1` are valid control outputs. Detector
confidence never directly authorizes control.

The remaining data, calibration, board, and optional ReID work is tracked in
`docs/detector-recapture-todo.md`.

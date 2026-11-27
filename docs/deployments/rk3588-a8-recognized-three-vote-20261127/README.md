# RK3588 A8 recognized-target three-vote candidate

This isolated candidate uses committed source `codex/rk3588-recognized-display@fe7aa10bce7080955321c6102a83b8045a53b5f0` on the `main@a2cdefa609ef3fd6bbcbf937f2d8eccb51377741` base. It is not a coordinator-approved production handoff or a pod-accepted release.

## Behavior

- Recognized targets require three **distinct** failed response metrics before the ordinary response-quality path enters `SUSPECTED`. Absolute and relative failure of the same metric count once. APCE still has the single-metric acute-dip path. The original raw-score floor, geometry checks and detector guard behavior remain.
- A recognized target in `SUSPECTED` keeps the detector-derived center offset in the displayed box. The provisional displayed center moves at most 15% of the larger box dimension per frame. The first three `TRACKING` frames after recovery blend from the current displayed position. The tracker/control box `rect[0]` is unchanged.
- The A8 host library and serial protocol are unchanged; `AI_CONTROL_LIMIT=0` and `AI_DEBUG_IMAGES=0` remain the launcher defaults.

## Build and package identity

- A8 host library `A8_libs/libviewlink.a`: SHA-256 `fec1c4326051446a90890132b03834d89ba9763a73237f34adcb09904032c040`.
- Build input tar `artifacts/recognized-three-vote-a8-20261127/input.tar`: SHA-256 `4e78a369bda502355503820913c643dffd3653c2b7df344e84442d0eafb04a2d`.
- WSL build command: `flock -n /tmp/codex-a8-build.lock bash /home/wjm/a8-recognized-three-vote-fe7aa10-20261127/input/build-wsl.sh`. Build log `/home/wjm/a8-recognized-three-vote-fe7aa10-20261127/build.log`: SHA-256 `b518b952eaffde4c1f1e1d9ecfba3aa07f0c84e1984abc777529107c86d2073f`. WSL original files were restored; their restoration manifest SHA-256 remains `f11dd9db0c784c63aa5e08215aae0f577d02d478f6e4a0b7aef2b211f827b40e`.
- AArch64 program `artifacts/recognized-three-vote-a8-20261127/viewlink_app`: SHA-256 `5c5d6bfdc3716f906374c0c15bf1f30bd9650d654be0f555c94de733d635bb26`.
- Deployment tar `artifacts/recognized-three-vote-a8-20261127/deploy.tar`: SHA-256 `0739a32623f549943b5fcb7b5900c9fc1b4f7bf53de3dbd3900b8decad739123`. Its payload and seven model hashes pass `sha256sum -c` locally. The unchanged model manifest is `models.sha256` SHA-256 `1ff2ad62b3ac7090bc650ff66d677b19a6d5249b89da4c6007abd71caabf5508`.

## Manual pod test

The package was installed on `192.168.2.119` in the separate directory `/app/nanotrack_rk3588_recognized_three_vote_fe7aa10_20261127/` at `2026-11-27T11:23:00+08:00`. The transferred tar SHA-256 was `0739a32623f549943b5fcb7b5900c9fc1b4f7bf53de3dbd3900b8decad739123`. On the pod, both `sha256sum -c payload.sha256` and `sha256sum -c models.sha256` passed. `sh start-test.sh --check` returned `CHECK OK; program not started`, with preflight logs under `/app/nanotrack_rk3588_recognized_three_vote_fe7aa10_20261127/log/preflight-limit-0-3708-26929/`. `input-check.log` SHA-256 was `a3d1e7d91d1d2c30c9a11deb99984d2e9e6030e88b4e0f240ebcba79adb924aa`; `video-preflight.log` SHA-256 was `fc8149040e8142ecfa77009b4c459c9ce1933e72165658a7c34d462a67782632`. No `viewlink_app` process was running at the final check. The original `/app/bin/viewlink_app` SHA-256 remained `46325de3d9ba8a5850af48b91c0189ee52a993e233c59858578099efc94a1e70`.

The pod SSH host key differed from the WSL machine's older record. A fresh ED25519 key with fingerprint `SHA256:ukCnmiyhU3GFmsFCdm99JvNqe7dh+rFD0xlKiyGTt7w` was pinned in an isolated known-hosts file; the host identified as `ok3588`, and its original and previous candidate executable hashes matched the prior records before transfer. The older WSL known-hosts file was not changed.

The installed package can be checked again without starting the program:

```sh
cd /app/nanotrack_rk3588_recognized_three_vote_fe7aa10_20261127
sha256sum -c payload.sha256
sha256sum -c models.sha256
sh start-test.sh --check
```

The user starts and stops the candidate manually after the existing app and watchdog have been stopped:

```sh
sh /app/nanotrack_rk3588_recognized_three_vote_fe7aa10_20261127/start-test.sh
sh /app/nanotrack_rk3588_recognized_three_vote_fe7aa10_20261127/stop-test.sh
```

Host tests passed 25/25. There is no new development-board run or pod visual acceptance for this source; pod execution and click testing await the user.

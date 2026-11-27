# RK3588 A8 recognized-target detector display candidate

This isolated candidate is built from `codex/rk3588-recognized-display@fdf6ba2ee510ddf75736c35caaa661b75687de2e` (base `main@a2cdefa609ef3fd6bbcbf937f2d8eccb51377741`). It is not a coordinator-approved production handoff or a visually accepted pod release.

## Behavior

For a recognized target, the clipped detector box supplies the display center and size at initialization and after a confirmed detector update. The existing class, geometry, ambiguity and two-hit confirmation gates remain. The existing three-frame median, deadband and size-step limits smooth the display. `rect[0]` and servo control are unchanged. The A8 AI adapter now passes the initialization display box to `rect[1]` and `rect_show`; `rect[0]` remains the clicked control box. The A8 host library is unchanged.

## Identity

- A8 host library: `A8_libs/libviewlink.a` SHA-256 `fec1c4326051446a90890132b03834d89ba9763a73237f34adcb09904032c040`.
- Cross-compiled AArch64 executable: `artifacts/recognized-display-a8-20261127/viewlink_app` SHA-256 `f3671802b6b3f428ac12c54e36a177670789fc6db82e29ce319af347449838e6`.
- Deployment tar: `artifacts/recognized-display-a8-20261127/deploy.tar` SHA-256 `f9e2afc10d8039f329a36564f4b333ee7492d5f27ccd9a2170711bb8c6d5ff3d`.
- Build input tar SHA-256 `dd5dc088ba9a5992477678e5cb4d94b6ccd09637466aa93338e9262d94951a9f`; build log SHA-256 `da5f8836dee5e0397757d2935963d6e71bd21c5566aeb880426a8ad43a8d3ea8`.
- `controller.conf` SHA-256 `e2ad5128093875d52ae5ea8776e7ebc388f0e81dc6954b8d83ff3e3a8659be96`; models manifest SHA-256 `1ff2ad62b3ac7090bc650ff66d677b19a6d5249b89da4c6007abd71caabf5508`.
- `payload.sha256` covers installed package files. The model hashes are in `models.sha256`. Large artifacts are ignored by Git and retained in the local `artifacts/recognized-display-a8-20261127/` directory and WSL staging path `/home/wjm/a8-recognized-display-fdf6ba2-20261127/`.

## Pod test

Installed at `/app/nanotrack_rk3588_recognized_display_fdf6ba2_20261127/` on `192.168.2.119`. The pod's existing `/app/bin/viewlink_app` remains unchanged. Package and all seven model hashes were checked on the pod. `sh start-test.sh --check` passed, creating log `/app/nanotrack_rk3588_recognized_display_fdf6ba2_20261127/log/preflight-limit-0-979-7851/`; it did not start the program.

The user starts the candidate manually after stopping any currently running `viewlink_app` or watchdog:

```sh
sh /app/nanotrack_rk3588_recognized_display_fdf6ba2_20261127/start-test.sh
```

Stop this candidate with:

```sh
sh /app/nanotrack_rk3588_recognized_display_fdf6ba2_20261127/stop-test.sh
```

`AI_CONTROL_LIMIT=0` and `AI_DEBUG_IMAGES=0` are defaults. The start script prints the per-run log path and waits for model initialization. Pod screen appearance and tracking stability await the user's click test.

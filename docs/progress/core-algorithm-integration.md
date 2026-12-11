# 核心算法集成与源码交付

时间：2026-12-11T21:29:16+08:00。
分支 `codex/core-continuity-main`；工作树 `/home/u20/.codex/worktrees/core-continuity-main/single-object-tracking`。
基线 `main@2456e2876713e7b39a6991eab378b48d1bdeec2b`，已创建 annotated tag `v0` 指向该基线。
本条记录随实现提交；结果提交可由 `git log -1 -- docs/progress/core-algorithm-integration.md` 获取。

## 范围与使用

用户明确授权把核心算法合入 main，并排除 protected 回放及消融实验。
仅提取 `886f8ea35b7c1d528477ace72030104e6bcdd3dc` 的连续响应裁剪/暂定控制逻辑，以及 `b6ff892de0dc9018ceaf87e39bac96631036f370` 的连续响应重锚尺寸修正及对应单元测试。
- Recent 响应下降但相邻空间几何连续时，保留下一帧视觉裁剪；暂定期间冻结可信运动和模板学习、输出 control_valid=false；显式遮挡和空间跳变仍拒绝。
- 满足时间连续响应恢复及 Recent/Safe 一致条件后重锚；Safe 可能复用 Recent，不能视作两个独立模型确认。
- 仅在连续响应重锚时可采用当前已确认尺寸，普通跟踪与一般重捕尺寸限制保留。
- 提供 `rk3566/nanotrack_v3/config/visible-core-continuity.conf`，在基线 `rk3588-seq1-tracklet-hold.conf` 上仅增加三项启用配置：连续性开启、深度响应下降容许时长 1000 ms、重锚原始尺寸开启。超时后仍需响应底线与几何支持，1000 ms 不是整个暂定状态的硬超时。
- 现有启动配置的 `controller_config` 指向这份新文件即可启用；旧配置和默认参数保留旧行为。不要把控制器配置当作程序的完整运行配置。
- detector 原始框/显示框功能、模型和 main 交互界面保持基线状态。模板更新、框平滑未使用实验中的关闭配置。

没有合入 x86 ONNX 适配、protected/primary/shadow 回放、基准前端、同步检测实验、detector 消融开关、普通 Recent 遮挡诊断、分类器训练或显示框诊断日志。没有合并实验分支历史。

## 验证

实际执行：
```sh
cmake -S rk3566/nanotrack_v3 -B /tmp/nt-core-continuity-main-build -DBUILD_TESTING=ON -DENABLE_RKNN_RUNTIME=OFF -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/nt-core-continuity-main-build -j4
ctest --test-dir /tmp/nt-core-continuity-main-build --output-on-failure
```
构建成功，CTest 25/25 PASS；覆盖响应下降时控制无效、冻结与裁剪保持、连续恢复重锚、尺寸修正、遮挡否决、空间跳变和持续低响应转搜索，以及新配置解析。`git diff --check` 通过。

- `rk3566/nanotrack_v3/config/visible-core-continuity.conf` SHA-256 `431629859934322233948c020c10ab43b9a49aff8f28b0e2b562df5eb3990776`
- `/tmp/nt-core-continuity-main-build/test_long_term_controller` SHA-256 `cb3461404add8ef7d0ce06013565cfcc2713c8e0964722d43a6d818d35d98fe9`
- `/tmp/nt-core-continuity-main-build/test_controller_support` SHA-256 `6581b6bd5f38d9f1ce393ba716b7ba56a933bd4f6f1ae9f7794490e6705dee5e`
- `/tmp/nt-core-continuity-ctest.log` SHA-256 `91b9633fb786272fbe3ed0cf929cc74de540576a8e19fc1e28802834f702ce8f`

## 交付边界与 Handoff

这是用户授权的 main 核心源码集成。输入模型未修改，无新模型/板端二进制产出。本次主机测试不是 RKNN 推理、板端回放或吊舱验收。新配置保留旧模板更新和平滑设置，因此不能引用实验分支 seq1 的 1.673 px 作为本版实测性能；本版本尚未完整视频回放。已知完全遮挡误接受和 detector 框不完整的问题没有在此次集成中解决。
后续板端验证任务应绑定本次结果提交、新配置哈希及实际模型/程序哈希，执行原生构建和 seq1/遮挡回归。协调契约的生产 handoff 不由本任务改写。尚未 push，未修改 Debug 或已有实验分支。

## 2026-12-11T21:57:32+08:00 RK3588 A8 吊舱隔离安装候选

- 分支 `codex/core-continuity-main`，工作树 `/home/u20/.codex/worktrees/core-continuity-main/single-object-tracking`；源码基线 `main@2f1d5c4f45b969f4c709d6aa8afcc3ab0cc48aa7`。本记录与其提交一起由 `git log -1 -- docs/progress/core-algorithm-integration.md` 定位，未修改算法源码。
- 用户提供 WSL Windows 地址 `192.168.1.101`；WSL SSH 主机指纹 `SHA256:dvq49WcjaG+J3+Da4EG7a3SAWy7RvtBihiySYI1/Edw` 与旧记录相同，登录主机 `plzy`。吊舱 `root@192.168.2.119` 指纹 `SHA256:ukCnmiyhU3GFmsFCdm99JvNqe7dh+rFD0xlKiyGTt7w`，`hostname=ok3588`、`uname -m=aarch64`。SSH 密码由用户提供，未写入工件或日志。
- 本机输入包 `/home/u20/single-object-tracking/artifacts/pod-main-2f1d5c4-20261211/input.tar.gz` SHA-256 `716c6173c6f887b8c11c44b04f1d19edaffb5dd5e1a15faa4b0e04711e17ab68`，含此源码提交的生产头/源文件、A8 adapter、配置及现有 RK3588 模型；WSL 实际 `sha256sum -c input/inputs.sha256` 全通过。基于 WSL `/home/wjm/viewpro_gimbal_zp/rk3566/gimbal_tracker` 的隔离副本 `/home/wjm/pod-main-2f1d5c4-20261211/sdk`，用 `BUILD_JOBS=4 ./run.sh --platform A8 --no-install` 编译成功。WSL A8 库 `/home/wjm/viewpro_gimbal_zp/rk3566/gimbal_tracker/A8_libs/libviewlink.a` SHA-256 `fec1c4326051446a90890132b03834d89ba9763a73237f34adcb09904032c040`。编译日志 `/home/wjm/pod-main-2f1d5c4-20261211/build.log` SHA-256 `483a2f3e069f1e859b32993199dfde4dda6e113d1a69e04c064a26687b6c0430`。生成 AArch64 `viewlink_app` SHA-256 `d22838e37e1356096cda779834285a86d407644582225404ef3f607b22af43bf`；本机副本在同工件根 `payload/bin/viewlink_app`。
- 本机最终安装包 `/home/u20/single-object-tracking/artifacts/pod-main-2f1d5c4-20261211/deploy.tar.gz` SHA-256 `403608c9f10fb0f0c40655679ad87051d18e837bbfef5e9bd4a49b215e249adf`，WSL 同哈希，Windows 备份 `C:\Users\pinling\Downloads\nanotrack-main-2f1d5c4-deploy-v2.tar.gz` 同哈希。旧同名无 v2 包的哈希不同，不用于此版本。controller 配置 SHA-256 `431629859934322233948c020c10ab43b9a49aff8f28b0e2b562df5eb3990776`；detector 与 NanoTrack 模型原文件来自已保存的 RK3588 交付包，逐项哈希见安装包 `models.sha256`。启动脚本使用吊舱现存 `/app/nanotrack_rk3588_fused4_20261209/with-video-config`，其 SHA-256 `e060e6aa0f774ca50a2574a856c38cd1f400f904befe0e551ff02533cd612ec4`。
- 实际通过 WSL 密码 SSH 将安装包放到吊舱 `/tmp/nanotrack-main-2f1d5c4-deploy.tar.gz`，先核对归档 SHA-256 和 gzip，再解压到新 staging、执行 `sha256sum -c payload.sha256` 与 `sha256sum -c models.sha256`，全项通过后原子改名到 `/app/nanotrack_rk3588_main_2f1d5c4_20261211`。新程序、配置哈希与上述一致，原 `/app/bin/viewlink_app` SHA-256 `46325de3d9ba8a5850af48b91c0189ee52a993e233c59858578099efc94a1e70` 保持不变。`LD_LIBRARY_PATH=/app/lib:/usr/lib ldd` 未见缺失动态库。
- 安装时原厂 `/app/bin/viewlink_app` 与 `/app/script/app_watchdog.sh` 正在运行；新程序没有启动。运行 `sh /app/nanotrack_rk3588_main_2f1d5c4_20261211/start-test.sh --check` 按设计返回 1：`Another viewlink_app or watchdog is running`，因此视频命名空间预检和模型加载仍未执行。只有人工完成旧程序/看门狗切换后，才能再次执行 `--check`，通过后用 `AI_CONTROL_LIMIT=0 sh /app/nanotrack_rk3588_main_2f1d5c4_20261211/start-test.sh` 启动；停止脚本同目录 `stop-test.sh`。
- 证据边界：完成的是 A8 交叉编译、吊舱静态安装、哈希和动态库核对；未执行该候选的 RKNN 模型加载/推理、视频回调、吊舱跟踪或人工效果验收。最新板端 handoff `available=false` 未改变；协调者需单独审查并记录。下一步由人在适当时机切换正式程序，先运行候选 `--check` 并保留输出，再按上条启动并回传日志与视频。

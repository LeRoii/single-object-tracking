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

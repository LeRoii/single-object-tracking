# A8 相机位移适配源码候选

基于 `main@69edd22b6e23ee42466729a013d58fae9d7da3df`，沿用已记录的 A8
`native-lib_impl.cpp` 接口实现，将 `PhaseCameraMotion` 的初始参考和逐帧位移
传入 `LongTermRuntime`。这是独立源码候选；历史部署目录中的源码和工件不改写。

## 接口语义

- `STATE_INIT_TRACK` 初始化成功返回 `true`，表示命令执行成功。
- `STATE_DO_TRACK` 仅按完成帧的 `tracking_phase` 返回：`TRACKING/SUSPECTED`
  为 `true`，`SEARCHING` 为 `false`。初始化验证标志、内部 `control_valid`
  不额外改变宿主返回值。异常、无效输入和取消仍返回 `false`。
- `initialization_seed_unverified` 保留核心现有语义，并通过 `AI_CAMERA` 日志
  输出；适配层不据此清空、固定或移动 `rect[0]`。初始化日志另有
  `seed_unverified` 和 `init_ack`，区分建立模板与接口握手。
- `rect[0]` 沿用真实跟踪框输出；可选旧限幅保持独立，默认 `AI_CONTROL_LIMIT=0`。
  检测显示框、宿主库、串口协议和核心质量/几何门槛不改。
- 宿主初始化后可能覆盖返回框的既有限制仍存在；本候选不保证初始化阶段制动，
  也不将 `false` 解释成立即停止伺服。

## 相机输入

加载的 controller 配置需开启 `tracking_instance_guide_enabled=true`，适配层
才启用相机估计；`AI_CAMERA_MOTION=0` 可关闭供对照，默认开启，环境值只接受 0/1。
三个已集成功能的参考配置是 `config/rk3588-ten-car-identity.conf`。

初始化对当前 BGR 图建立参考。后续从相邻图像估计累计二维平移，按原图像素尺度
传给 runtime；仅持有缩小的灰度参考，不保存或异步持有宿主图像指针。
取消、切换红外、无效输入或回调异常清除时间连续性。新点选重建参考；
超过 `motion_max_dt_ms`、时间倒退/重复或分辨率变化的样本标为无效并重建参考，
不跨中断推算位移。纹理不足、相关失败由现有相位相关实现标为无效。
独立实例提示失效后的恢复策略仍遵循核心实现，不强行恢复关联。

`AI_CAMERA` 每帧输出 enabled、valid、epoch、累计 dx/dy、相关响应、相位相关
耗时、失效原因、初始化验证标志、实际返回值及 guide 的应用/早读/源帧年龄。
`elapsed_ms` 只计相位相关 update，初始化/中断重建参考时为 0，不代表完整回调耗时。
原 frames.csv schema 未改。该方法仍有大前景、视差、旋转和变焦的局限。

## 主机测试

需要主机 OpenCV，以及从实际 SDK 保留的 `native-lib.h` 和 `rknn_api.h`：

```sh
cmake -S rk3566/nanotrack_v3 -B /tmp/nt-a8-camera-host \
  -DENABLE_RKNN_RUNTIME=OFF -DBUILD_TESTING=ON -DBUILD_A8_ADAPTER_TESTS=ON \
  -DA8_SDK_INCLUDE_DIR=/path/to/a8/include \
  -DRKNN_INCLUDE_DIR=/path/to/rknn/include
cmake --build /tmp/nt-a8-camera-host -j4
ctest --test-dir /tmp/nt-a8-camera-host --output-on-failure
```

`test_a8_adapter` 编译实际 C 回调，注入 tracker/detector 测试实现，连接真实
controller/runtime 和 OpenCV。未调用的 RKNN 模型加载函数由链接器剔除；
不加载模型、不访问 NPU。覆盖位移方向与尺度、参考帧所有权、中断、重新点选、
取消、红外切换、回调异常、UNKNOWN、控制框和返回值组合。26/26 主机测试通过
不等价于真实模型运行、板端实时性或吊舱验收。

## 后续 A8 构建接线

将本目录的 `native-lib_impl.cpp` 作为 AI 接口编译源，并优先包含本目录的
`camera_input.hpp`、`host_tracking_status.hpp`、`control_error_limiter.hpp`；
核心 include/source 必须来自同一提交。继续使用 SDK 的 `native-lib.h`，
连接既有 OpenCV core/imgproc 和 RK3588 runtime/算法依赖。不要同时编译旧版
`native-lib_impl.cpp`。本目录不包含或替换 `libviewlink.a`。

源文件中预留独立候选配置/日志根目录
`/app/nanotrack_rk3588_a8_camera_seed_20261129/`，尚未创建。生成实际交付包前须
统一配置、日志及模型路径，核对 SDK/库身份，完成对应构建和验证。
本轮未交叉编译生产程序、未安装、未启动吊舱程序，也未自动合入 main。

## 相机耗时优化候选（2026-12-08）

`AI_CAMERA_FAST_RESIZE=1` 默认使用 3840×2160 BGR 的精确 12×12 面积平均实现，
保留所有像素及原有舍入、灰度转换、相位相关窗口和有效性门限。其他尺寸/类型
沿用 OpenCV AREA；设为 0 可对照原路径。没有隔帧配准或沿用旧位移。

`AI_CAMERA_WORKER=1` 默认将相机计算放在一个专用线程，RK3588 上只给这个线程
设置 CPU4–7 亲和性。调用线程等待本帧计算完成，宿主线程的亲和性不变；不排队、
不在返回后借用输入缓冲。若亲和性设置失败则沿用继承的限制，并在日志中报告
错误，不能据此声称实时性达标。设为 0 使用原同步调用线程。

`AI_CAMERA` 追加 `resize_ms`、`gray_ms`、`prepare_ms`、`phase_ms`、
`fast_resize`、`cpu`、`cv_threads`、`worker`、`worker_cpu`、`affinity_error`、
`dispatch_ms`。elapsed_ms 覆盖相机内部总工作，dispatch_ms 还包含任务派发与等待；
两者都不包含 NanoTrack。重建参考也报告实际缩图耗时，不再记作零。
这是文本诊断字段的向后兼容追加；tracking CSV schema 17 未改变。

`AI_CAMERA_OVERLAP=1` 默认在 RGB→BGR 转换前提交当前 RGB 帧的相机任务，
颜色转换完成后等待配准结果，再进入跟踪核心。灰度公式按 RGB 通道顺序计算，
与原先先转 BGR 再缩图/灰度结果一致。异常、取消和析构均等待在途工作结束；
不跨回调借用输入、不排队。设为 0 恢复颜色转换后同步提交相机任务，便于对照。
AI_CAMERA 追加 overlap 字段，dispatch_ms 为提交到取回的墙钟时间，包含与颜色
转换重叠的部分，不能再与颜色转换耗时直接相加。

精确4K缩图将上下两半输出行分给相机线程和一个辅助线程；两者均在大核上计算，
全部像素与原面积平均保持一致。辅助线程只在4K优化路径首次使用时创建，任务
完成后才返回，不影响相位相关的时序或累计位移。非4K输入仍用原OpenCV路径。

## 整幅合并预处理候选（2026-12-09）

`AI_CAMERA_FUSED_PREPROCESS=1`默认选择已验证的streamed四线程算子，一次读取
完整RGB同时生成原尺寸BGR及320x180整幅AREA小图，再执行原灰度与相位相关。
小图位移始终按原始图像尺寸换算；取消、断帧、重新点选、异常的连续性处理不变。
`frame_preprocessor.hpp`与`camera_fused_preprocess.hpp`必须和其余源文件同提交。

设为0即可恢复上节原同帧重叠路径，相机补偿仍开启。禁用相机/worker/fast resize
或输入不是3840x2160时自动使用旧路径。OVERLAP仅控制旧路径，不能用它单独关闭
合并处理。新路径不跨帧复用输入，不改变完整BGR像素、返回值或伺服框。

`AI_CAMERA preprocess_schema=1`增加`fused_requested/used/workers/ms`、
`preprocessing_ms`和`fused_affinity_error`。比较两条路径应看`preprocessing_ms`
及外层`callback_us`，因为合并路径缩图计入`fused_ms`，不在相机`elapsed_ms`内。
跟踪CSV仍为17。该候选已交叉编译并独立安装但尚未人工运行；精确路径、配置、
测试及哈希见`docs/deployments/rk3588-a8-fused4-20261209/`，不自动构成生产验收。

## A8 检测线程调度与计时

`AI_DETECTOR_BIG_CORES=1` 为 A8 默认值。检测线程启动时请求 RK3588 CPU 4–7，
宿主回调线程、调度策略和优先级保持原样。设为 0 则继承宿主线程的 CPU 范围。
设置失败时保留原有调度，检查 `AI_DET_WORKER` 的 `affinity_error`。
通用适配器默认不设置亲和性。

设置了 `AI_DEBUG_DIR` 时默认启用分段计时，可用 `AI_DETECTOR_TIMING=0` 关闭或
用 `AI_DETECTOR_TIMING=1` 显式开启。按同一运行目录的 frame 关联 stderr 和 CSV。

- `AI_DET_SUBMIT` 记录发起异步请求的线程、复制字节数和锁获取、复制、发布、
  通知各阶段的墙钟耗时。notify_ms 包含唤醒时调用线程可能被抢占的时间。
- `AI_DET_INFER` 记录工作线程所在 CPU、推理路径的墙钟和线程 CPU 时间及各阶段耗时。
  两种时间之差也包含设备等待和阻塞，不能全部归为调度等待。
- `AI_DET_FRAME` 记录提交帧的运行时分段。before_tracker_ms 包含规划及跟踪前提交，
  remaining_ms 包含跟踪后的控制器计算及可能的后续提交。skipped=1 时全部运行时间
  计入 remaining_ms。后台推理可与回调并行，不要将推理耗时与回调耗时相加。

对照测试只切换 AI_DETECTOR_BIG_CORES，两组使用同一模型、控制器配置、相机开关和
计时选项。核对实际工作线程 CPU、检测请求率、检测结果帧龄、回调 P95、连续跟踪 FPS
及重捕获表现。更早返回的检测结果可能改变后续帧的决策。

## 停止独立测试程序

打包时将本目录的 `stop-test.sh` 复制到测试包根目录，与 `start-test.sh` 并列，
随后生成 `payload.sha256`。在测试目录运行 `sh ./stop-test.sh`。
脚本仅匹配同目录下的 `bin/viewlink_app`，不按进程名停止其他版本。
先请求 TERM，3 秒仍未退出时，重新核对 PID、进程启动时间和可执行文件路径，
一致才发 KILL。强制退出可能丢失尚未写出的日志。请在结束跟踪后操作。

# A8 四线程合并预处理候选

本次只接入精确合并预处理，不改变完整BGR算法输入、320x180整幅配准输入、相位相关门槛、跟踪/控制框/返回值。基线23199755d7fda819900405faf4369748f61c6e2a，消费已实测独立算子e0786bd3059304b78613c14c977dac100422ec38。源代码将原算子迁至include/camera_fused_preprocess.hpp，独立实验仍通过别名使用同一实现；生产固定streamed、4线程。

## 人工启动与对照

```sh
sh /app/nanotrack_rk3588_fused4_20261209/stop-stock.sh
sh /app/nanotrack_rk3588_fused4_20261209/start-test.sh
```

结束后：

```sh
sh /app/nanotrack_rk3588_fused4_20261209/stop-test.sh
```

关闭合并预处理作原路径对照（先停当前候选）：

```sh
AI_CAMERA_FUSED_PREPROCESS=0 sh /app/nanotrack_rk3588_fused4_20261209/start-test.sh
```

`AI_CAMERA_FUSED_PREPROCESS` 默认1。为0时回到原同帧相机配准/颜色转换重叠路径；相机补偿仍开启。默认FAST_RESIZE/WORKER/OVERLAP/CAMERA为1，CONTROL_LIMIT/DEBUG_IMAGES/CORNER_CAPTURE为0。相机关闭、工作线程关闭、fast resize关闭或非3840x2160时自动使用旧路径。OVERLAP只控制旧路径；合并路径为四线程同帧转换+缩图，随后原整幅相位相关，无跨帧流水或滞后数据。输入中断、取消、重新点选、异常、分辨率变化仍保持原连续性规则。

程序默认不保存图像，保留原callback/串口观测日志和跟踪CSV。建议同一目标分别测试10秒以上，记录回中/转向/遮挡表现；本候选仅静态预检和合成单测通过不代表已达到30FPS或跟踪验收。

## 日志约定

跟踪CSV仍schema17。`AI_CAMERA`文本追加`preprocess_schema=1`：

- `fused_requested`：请求启用；`fused_used`：当前帧实际使用；`fused_workers`：4或0。
- `fused_ms`：完整RGB->BGR、整幅AREA及四线程派发/等待。
- `preprocessing_ms`：从预处理开始到颜色转换和相机配准全部结束，是两条路径的可比总时间。
- `fused_affinity_error`：任一合并线程绑定失败记1。
- 合并时`elapsed_ms/dispatch_ms`只覆盖后续相机阶段，`resize_ms`近零，因为缩图已计在`fused_ms`；不能直接与旧模式`elapsed_ms`比较总收益。`overlap=0`表示没有使用旧并行路径，不代表没有四线程。
- `events.log`中的`callback_us`及回调起点仍用于实际总耗时和调用频率；完整回调含跟踪/NPU，与独立算子测试分开统计。

测试命令、源码、库/模型/程序/配置/包哈希、设备环境和静态预检见deployment.json。本次不覆盖/app/bin/viewlink_app，不改自启动，未启动/停止应用；人工测试后才能判定实际效果。

# A8 相机第二版优化独立候选

源码 `ad507104acac99313f650db02ecd7b4055bc40b2`，算法基线 main `3eef0b5`。精确面积平均分两路计算，并将当前帧配准与 RGB→BGR 转换重叠；仍等待本帧完成，不跨帧复用旧结果。控制器门槛、模型、宿主库及返回值语义保持原样。

用户确认此前重启为手动操作后，独立相机单测通过；45 次同图变换比较位移、response、有效性差异为零。相机单独计算含派发均值 7.44 ms；与颜色转换重叠时联合区间均值 9.87 ms。两者计时边界不同，不代表重叠变慢或完整回调已达到30FPS。上一版实测约25FPS。本版用户手动测试3段共552次跟踪回调，实测26.28～26.49FPS，完整回调均值29.85ms，相邻调用约37.9ms；尚未达30FPS。配准均有效、全部TRACKING/UNKNOWN，无超过100ms输入间隔。用户确认结束后手动停止。UNKNOWN未启用实例关联提示，因此本轮不验证可识别目标的补偿收益。详细统计见manual-7512-timing.json。

## 手动测试

静态预检通过。先停止原程序和看护，再启动候选：

```sh
sh /app/nanotrack_rk3588_camera_overlap_ad50710_20261208/stop-stock.sh
sh /app/nanotrack_rk3588_camera_overlap_ad50710_20261208/start-test.sh
```

点选目标跟踪约10秒后取消，保存本次 `log/manual-*`。停止候选：

```sh
sh /app/nanotrack_rk3588_camera_overlap_ad50710_20261208/stop-test.sh
```

默认相机补偿、精确缩图、专用线程、同帧重叠开启；算法限幅和存图关闭。`AI_CAMERA_OVERLAP=0` 仅关闭重叠；原配准路径对照需同时设置 `AI_CAMERA_FAST_RESIZE=0 AI_CAMERA_WORKER=0 AI_CAMERA_OVERLAP=0`，配准仍开启。不要将关闭重叠等同于上一版单路缩图。

输入、程序、配置、模型和测试日志身份见 deployment.json。未合main/推送，不构成正式生产交付或人工效果验收。

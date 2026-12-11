# RK3588 相机配准优化候选 0db81a8

已独立安装，未自动启动。主机26/26及吊舱相机组件测试通过；完整回调频率待用户点选验证。

```sh
sh /app/nanotrack_rk3588_camera_fast_0db81a8_20261208/stop-stock.sh
sh /app/nanotrack_rk3588_camera_fast_0db81a8_20261208/start-test.sh
```

停止：

```sh
sh /app/nanotrack_rk3588_camera_fast_0db81a8_20261208/stop-test.sh
```

停止候选后，恢复原缩图和原执行线程供对照（仍保留相机补偿）：

```sh
AI_CAMERA_FAST_RESIZE=0 AI_CAMERA_WORKER=0 sh /app/nanotrack_rk3588_camera_fast_0db81a8_20261208/start-test.sh
```

默认限幅关闭、存图关闭，相机补偿/精确缩图/工作线程开启。不会修改宿主库、宿主线程亲和性、控制框、返回值、模型或质量门。

source/main、程序、库、配置、模型和日志SHA见deployment.json；组件测时和等效性见docs/experiments/rk3588-a8-camera-performance-20261208/performance.json。使用已提交0db81a8源码归档，A8构建副本只改配置路径到本候选目录、CSV路径到已有私有日志挂载目标、AI_READY身份；输入cpp哈希已记录。build-wsl.sh使用隔离SDK与旧库，不替换原构建结果。

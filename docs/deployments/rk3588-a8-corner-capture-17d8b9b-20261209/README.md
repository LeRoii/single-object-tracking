# A8 四角裁剪取证候选

源码17d8b9b，基于第二版相机优化ad50710/记录48b5743。默认AI_CORNER_CAPTURE=1，控制限幅0，整幅相机计算保持开启；八种裁剪配准在取回图像后离线分析，不把结果用于控制。

## 启动和测试

已通过主机28/28、吊舱独立合成图存图单测，以及程序/模型哈希和启动静态预检。候选未启动，原程序保持运行。用户执行：

```sh
sh /app/nanotrack_rk3588_corner_capture_17d8b9b_20261209/stop-stock.sh
sh /app/nanotrack_rk3588_corner_capture_17d8b9b_20261209/start-test.sh
```

分别点选左、右、上、下边缘的静止目标，每次跟踪约10秒再取消，中间按需恢复相似初始画面。每次点选前6秒最多180帧，最多6次点选；图像总上限640MiB（六段最大约574MiB）。第7次起不再存图，若需要更多需停止后重新启动一个新日志目录。

最后取消后等2秒，再停止：

```sh
sh /app/nanotrack_rk3588_corner_capture_17d8b9b_20261209/stop-test.sh
```

图像位于启动输出日志目录的debug/corners/，PGM无损带独立时间标头；capture.csv记录时间/帧号/配准参考/复制和后台耗时。输出位移来自原整幅配准，不能仅凭crop门通过认定仍有共同内容。布局和离线命令见 [实验说明](../../experiments/rk3588-a8-corner-capture-20261209/README.md)。程序/库/配置/模型/日志完整身份见deployment.json。

若要同程序不存图对照，在停止后用 `AI_CORNER_CAPTURE=0 sh /app/nanotrack_rk3588_corner_capture_17d8b9b_20261209/start-test.sh`。该开关不关闭整幅配准。存图有复制和后台IO开销，必须根据真实日志判定频率与漏存，不能承诺与26.4FPS基线一致。

本候选仅供人工取证测试，未合main/推送或批准生产交付。

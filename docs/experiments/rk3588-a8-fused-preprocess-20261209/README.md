# 整幅预处理合并与线程实验（未接入 A8）

基线 a32ab135c4b31c5646c563d785eee5323ab61ca7。只增加独立工具和测试，未改跟踪程序、A8适配层、算法输入格式、配准门槛或控制逻辑。

`tools/preprocess_experiment/fused.hpp` 将 3840x2160 RGB8 -> BGR8 与 12x12 AREA 缩图合并为一次源图扫描。每个工作线程独占输出行带；首版使用23 KiB纵向累加缓存，第二版ARM改为48x12像素分块、18个SIMD寄存器累加，减少中间缓存读写；NEON deinterleave 后同时交换颜色并累加，完整144像素求均值及浮点舍入与旧实现一致。输出完整BGR图和320x180 RGB图；灰度及整幅相位相关保持原运算。非4K回退原OpenCV操作。1..4个持久线程只在ARM上绑定4..7大核，调用线程亲和性不改，所有任务同步结束后才归还源缓冲。

## 比较方式

| case | 方式 |
|---|---|
| 0 | 当前 CameraInput.prepare_rgb + 调用线程 OpenCV RGB2BGR + finish_rgb |
| 1 | 相机路径不变，将 OpenCV RGB2BGR 移至独立大核线程，同帧等待两者 |
| 2..5 | 合并处理1..4大核线程，完成后大核运行原 PhaseCameraMotion |

合并版本把生成的小RGB图交给原 PhaseCameraMotion，因此会额外执行一次同尺寸resize；这项微小开销仍计时，没有为了测试剔除。位移按12倍还原到原图坐标。调用线程在RK3588模拟原日志CPU2；OpenCV线程池在绑定之前预热，8线程。线程允许4..7之间迁移，不宣称独占硬件核心。

每轮60个计时帧，前6帧预热；三轮。输入为用户此前明确允许上传的2:38单帧，视口2216x1248放大到3840x2160，P6历史载荷为BGR。输入SHA256 `19244ab89bc7dae0c1db9d03b9257af0be8d8c0cd46d1489eb12e0d7caa548d6`。在内存中对同一帧做正负平移，**不是原生4K视频或真实运动回放**。每帧轮换六种方案执行顺序。完整输入生成、读取、逐像素校验和CSV写入均在测量区间外；完整4K BGR写出、线程派发/等待、缩图、灰度、整幅配准均计入总耗时。各方案之间没有并发计时。颜色与相机有重叠，不能把两项耗时相加。

每帧比较完整BGR、RGB小图及CV32F灰度；配准valid/epoch必须相同，累计位移误差<=1e-8原图像素，response误差<=1e-10。单测额外覆盖随机/常量/极值/全部0..36720累加值、带stride源图、输入和padding保留、重复缓冲使用、非4K回退、别名拒绝、线程亲和性。ARM单测必须实跑，主机不能代表NEON路径。

主机：`cmake --build /tmp/nt-a8-latest-20261208-host --target test_fused_preprocess benchmark_fused_preprocess -j4`；CTest `fused_preprocess|a8_adapter|camera_search_motion`。

独立交叉编译：沿用A8 SDK工具链/静态OpenCV3.4.15，`-std=c++17 -O2 -Wall -Wextra`，链接opencv_imgproc/opencv_core/ade/ittnotify/tegra_hal/pthread/dl/z；不链接宿主libviewlink或RKNN，不产生viewlink_app。

吊舱：只在/tmp上传独立可执行和已获授权的同一帧，先运行单测，再运行 `benchmark input.ppm 60 3 8`。不得启动或停止跟踪程序；本实验不证明完整回调达到30FPS或跟踪效果。最终源码、二进制、原始日志、环境及测量值见 results.json。


## 保留选择

第二版寄存器分块只改善1/2线程，3/4线程反而慢于首版。最终工具默认`streamed`（首版逐行累加），保留`tiled`作为可复现实验；benchmark最后一个可选参数选择内核。两版都逐像素一致，不能因减少理论内存读写就推断更快。最终单测遍历两种内核及四种线程数。

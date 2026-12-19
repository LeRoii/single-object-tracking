# RK3588 离线十车回放复现记录

本轮只覆盖用户授权的离线算法验证。未连接相机、串口和伺服，未替换业务文件或修改自启动。程序仅接受固定视频、初始框和控制器。文件输入的解码、跟踪和异步检测都在吊舱上执行。精度和时延分布在主机按原始日志复算。实验使用同一份代码，不能等同于 A8 真机在线输入、控制闭环或人工验收。

## 来源

- 分支 `codex/detector-road3-rk3588`，程序源 `2f4ea7b843784f4aee3763da3c2c51852dc6b2c7`。工作树 `/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking`。运行步骤从该工作树的 `rk3566/nanotrack_v3/tools` 开始。
- `R=/home/u20/single-object-tracking`，`A=$R/artifacts/detector-road3-rk3588-20261218`，`V=$A/road3-v4`，`F=$A/road3-v5`，`P=$R/.venvs/yolov8-visdrone/bin/python`。保留的 F 是证据目录。重建时另选新 F，禁止复用结果名。
- `$R/data/occ_video_1/1.mp4`，1920×1080，271 帧。初始化框从 `$A/vehicle-v1/trace.jsonl` 前十条以 `road3.concurrent.seed_file` 重建，逐字节比对 `$A/async-seeds.txt`。跟踪期间没有真值更新。评测器重新加载 `full_object_estimates_v1`，比较原始标注哈希和完整轨迹。版本固定于此次十车对照。
- NanoTrack 取自 `$R/artifacts/rk3588-debug-deploy/nanotrack`。控制器来自 `$R/artifacts/pod-main-5e24d55-20261215/payload/config/controller.conf`，沿用并发测试所锁的 150 ms 过期时间。这份实验配置不更改公共契约。
- AArch64 Linux 5.10.66，`forlinx,ok3588 rockchip,rk3588`，OpenCV 4.5.1，RKNN API 1.6.0 (9a7b5d24c@2023-12-13T17:31:11)，驱动 0.7.2。设备缺少原生编译环境，本次在 WSL 现有 SDK 编译独立 C++ 诊断程序，未执行生产构建。[构建命令和主机回归](../../../docs/progress/detector-training.md)见 16:15 的记录。传输后将 71 个头文件及编译输入与 Git 工作树逐个核对。
- 视频只在启动时做哈希校验。逐目标新建 LongTermRuntime，共用模型实例和检测线程，每个目标结束后排空请求。检测窗口为 416×416，传给新版网络的输入为 640×640。串行运行 old、v8、flat，每组一次，不预热，不丢帧。NanoTrack 三个上下文均请求 NPU 核 1，检测器请求核 0。每次运行核验四个 `rknn_set_core_mask` 返回值和检测线程 CPU 亲和性。

## 复现命令

主机准备文件和复核（track 为下表对应的已编译程序）。

```bash
mkdir -p "$F/payload/nano"
cp "$R/artifacts/rk3588-debug-deploy/nanotrack/"{*.rknn,manifest.json} "$F/payload/nano/"
cp "$R/artifacts/pod-main-5e24d55-20261215/payload/config/controller.conf" "$F/payload/"
cp "$R/data/occ_video_1/1.mp4" "$A/async-seeds.txt" "$F/payload/"
cp -r "$V/pod/payload/old" "$F/payload/"
cp -r "$V/pod/payload/balanced" "$F/payload/flat"
"$P" -m road3.track_bundle --source "$V/pod/payload/balanced" --out "$F/payload/v8"
"$P" -m road3.track_bundle --source "$V/pod/payload/balanced" --out "$F/payload/v8" --check-only
(
  cd "$F/payload"
  sha256sum nano/* old/* controller.conf 1.mp4 async-seeds.txt > INPUTS
  sha256sum track v8/* flat/* > TRACKSUMS
)
```

设备只在独立 tmpfs 目录执行以下算法命令。运行前核对了设备身份、进程路径与启动时刻、温度和哈希。用户允许暂停原业务，本轮通过进程挂起隔离负载，保留原看门狗和退出恢复保护。这里不提供控制设备业务的脚本。

```bash
set -e
sha256sum -c INPUTS
sha256sum -c TRACKSUMS
for m in old v8 flat; do
  timeout 175 nice -n 8 taskset -c 4-7 ./track 1.mp4 async-seeds.txt nano controller.conf \
    "$m"/*.rknn "$m"/detector-manifest.json "$m"/*.txt 1 --offline-30hz \
    > "$m.stdout" 2> "$m.stderr"
  sha256sum "$m.stdout" "$m.stderr"
done
```

主机保留 stdout 和 stderr 到 `$F/logs` 并与设备校验。新生成报告时去掉 `--check-only`，随后复算时带上。

```bash
for m in old v8 flat; do
  "$P" -m road3.tracking_eval --stdout "$F/logs/$m.stdout" --stderr "$F/logs/$m.stderr" \
    --root "$R/data/occ_video_1" --vehicle "$A/vehicle-v1" --binary "$F/payload/track" \
    --bundle "$F/payload/$m" --tracker "$F/payload/nano" --out "$F/$m.json" --check-only
done
```

```bash
"$P" -m road3.tracking_pairs --root "$R/data/occ_video_1" --vehicle "$A/vehicle-v1" --run "$F" --out "$F/pairs.json"
"$P" -m road3.tracking_pairs --root "$R/data/occ_video_1" --vehicle "$A/vehicle-v1" --run "$F" --out "$F/pairs.json" --check-only
"$P" -m road3.tracking_video --root "$R/data/occ_video_1" --vehicle "$A/vehicle-v1" --run "$F" --out "$F/tracking-comparison.mp4"
ffprobe -v error -count_frames -select_streams v:0 -show_entries stream=width,height,avg_frame_rate,duration,nb_read_frames "$F/tracking-comparison.mp4"
```

三栏回放按 car_001 至 car_010 顺序拼接，每辆车 271 帧，30 fps，1312×624，共 2710 帧，90.333 秒。原始素材是从输入视频提取的 `$A/vehicle-v1/images` 裁窗，逐帧核验 SHA。各栏都以同一参考窗口显示算法日志中的全图坐标，窗口取前次实测中心，遮挡时保持。它只用于观察，实际检测器接收的搜索窗口由各自算法产生。白色为初始化框，青色为完全可见实测框，黄色为接受的跟踪框，紫色为未接受的输出框，红色为全遮或出画时仍接受的框。不显示估计真值。不把画面中的搜索预测框、检测候选和控制框混用。时间 00:23.2 可看 car_003 重新出现，01:11.6 可看 car_008 片尾，01:26.7 可看 car_010 全遮。

## 审计

`pod5.log` 给出原应用 PID 1539 由 S 进入 T，约 276 秒回放后恢复 S。看门狗 PID 1540 保持，NPU 核 2 负载由 53% 降至 0% 再恢复为 53%。设备日期未用作证据时钟，时延按单调时钟计算。临时目录 `/tmp/road3-track.g2S2MLqh` 的 26 个文件在核对主机留存后已清理，随后关闭专用 SSH 连接。`retained.sha256` 按设备目录命名，主机模型和视频在 payload 下，日志在 logs 下，预检用的 decode 在 F 下。设备清理后没有更改自启动或模型目录。没有人工确认画面、伺服或业务验收。

三组 `--check-only` 已核对运行时、帧顺序、完整请求和返回链、分核、输入身份、清单、标注和逐帧评分。配对脚本另核对三组配置对应的清单 SHA、日志和每组报告。两组 INT8 的实际输入均为 INT8、640×640、NHWC，六个输出，旧版为 FP16 九个输出。控制器与历史公共契约中的 `52a3722e...` 不同，程序按当前离线并发实验锁定 `838a463b...`，不能将本次数据作为该历史配置的复测。主机 C++ Debug 34/34、Python 314 项通过。另以 `cmake -S road3_host -B "$F/cli" -DCMAKE_BUILD_TYPE=Release -DROAD3_HOST_CLI=ON && cmake --build "$F/cli" -j4` 构建 CLI、回放和并发入口，编译器仍有候选结构体缺省成员和可选框可能未初始化的警告。主机程序未用于生成设备结果。

下列 SHA-256 相对 F。设备动态库 `/usr/lib/librknnrt.so` 为 `9c5e43179e83f82b3ec1f2c2f9b520559af23ab76327aca63500db30d63d6910`。

```text
9fa253b0f99fd6e8016ea6fc4599adf8e7d719c3f115d02ed8ac2e91276508ea  payload/INPUTS
6e2d6fdeb347d383a82bbf1f05a7511502f0dc5a19803335ab58518d977fdb0a  payload/TRACKSUMS
4da379f54093d79f02775e90bfea33ebee0837c6fc73a324499279b4c57807c5  payload/nano/head.rknn
3599d7339ee4e3a8062e130549fdc868c29a1eeb3549745380f144e7fd985261  payload/nano/manifest.json
d3cb0e3879df6a1272adb59bf501324f1f8f55b58309d3c4da4a731b600973ee  payload/nano/search_backbone.rknn
eaf7f80f134d4ba5016b2c33620a631111a4143d5f4fdcea744ddc77bf137d55  payload/nano/template_backbone.rknn
ac2b536c3a46761138ecc67a2be865890b8bc0bbe2fb7195c2bb8b12d34049c9  payload/old/detector-manifest.json
41942118d0d70371171f9cf215f5047a6e1ba253f5ae2cd612864085d0617992  payload/old/visdrone9.txt
8d35dc59ef004bb97c0d24982e0d54c6196a18cb301856506f923ebf6b59c85c  payload/old/yolov8n-visdrone9-rk3588-fp16.rknn
937925f75a5e7eb41802789fe12359909a2f5b8294bac0b11b5fb37179af7858  payload/flat/detector-manifest.json
37b48e585e178586b4e9f7dab93832d054013876551ffa03268e4efc668edcf0  payload/flat/detector-rk3588-int8.rknn
77e1505bb2fb3104e25b43ae98d01bbfa15cab8d32d87a90360c4b96c6663df2  payload/flat/road3.txt
82bd69ae3bc0fce63252fe75af608af074abca6b0fe05579879fc631f3814254  payload/v8/detector-manifest.json
37b48e585e178586b4e9f7dab93832d054013876551ffa03268e4efc668edcf0  payload/v8/detector-rk3588-int8.rknn
77e1505bb2fb3104e25b43ae98d01bbfa15cab8d32d87a90360c4b96c6663df2  payload/v8/road3.txt
8884c97e9618e16ca15dddcf7f7493c8069d71515dee00ca66affddd88c532c6  payload/track
eb319be66c7b5ae32a02025954ecc6a0f99fb860108f8d2ad4eda509f4c42c7d  payload/1.mp4
52fed467a4b9d4bd2a60e6fc285c3b6a255911ed1664fac322c3942f2e4c752b  payload/async-seeds.txt
838a463b974da06e3040c6e9f60f6995de9c8fa1a4446bf6ae9fdd6759514d38  payload/controller.conf
310eea021580cfde3000d290bbc8c1c1134915eeb7a6a92b609ecf4731b67bca  logs/flat.stderr
3ddb280568c7a81930a36577f738826d31f83aa35c38eb4a79f55619009a1c49  logs/flat.stdout
30dbf1eeed32071a28b650b2e483adaf18a2b2d0d8711c8b5ccf484aa11b86a2  logs/old.stderr
ffa440a40ec5f50a252ff6e923565a52efb6b6c8528037db5407f67c3ba2a10a  logs/old.stdout
1da6216d051e2d06e163ac5d91d3dec931bfdb625ea6c85eaa5c087aa5881079  logs/v8.stderr
56180693e396a99a82de25b0ef68c344b4e63660a9d3d8b90cca52fa71ccf61d  logs/v8.stdout
865ad4237cb37671f0b1c9f6209e79709e057f70eae1f2f0819fefcf8c0f7e17  old.json
3e6e404358adfee6bfd324562a4e2cda2e303e9c2daa422845c91b8b6f847496  v8.json
5a949a24d7a4053e418a7153bb49c802f2159695542b954d3badd5ebbd701ae5  flat.json
b063f20e699182ca489871307bf6be0e2eabe7fd479001e9a0bfa9ac28afaabe  pairs.json
17374ea41da0552cc9383215ef95754602de3b71949c6390a3cfd851a8866878  tracking-comparison.mp4
c5f17b2872d829c3fd08d4ec68017831afa81920af17836275965f9a6fc21280  pod5.log
272672c9381a5f54c628d600006938e3e475ff41f603f8599ddac1d14495857c  cleanup.log
9e09b986c36a2ddc75d64eafd46c94d0a63cc8d6fd315009a3283dd03a332424  SOURCES
377cbd93c17fa574c54631312fa2c153d10786279dec7310ef137b9b754974fe  retained.sha256
03dfd2fa385e1b7dc88736aa43c5e2f8d08300b05227abeaf0ebf30683f0dcd4  ../vehicle-v1/identity.json
d7bd27b9757386b3e145b739aa79bb27341f766e0e0a2e4f3c3319b6154d3ece  ../vehicle-v1/trace.jsonl
81546283013d010f8887de2be1c77fb71ed19cc1e4fe016ef55beb962ed8b2f3  host/test_long_term_controller
6040d4a100e5b419aeeee505b07e96b219cbbcf488de7b9ce159f3f545415bfd  host/test_a8_adapter
f0db1f37b7fd574d81bf72859ebbb5af7fe5b23409ea54a190df86ebbcea90dc  host/test_recovery_candidates
a9e9679b42795faeda1ad9f00aa49cd5bc7b6e4be73310384d099b751317ebde  host/test_yolov8_postprocess
c7aeb9bb58b54ef9557d390fc29e38735b11e7e2f5bd52ee4479bd965a7ae24f  cli/road3_host_cli
2695cdc4bf102139c3968793a0964ebd36efe11fc0aad1663411a60b1d9fba1f  cli/road3_host_replay
a650318f79d9cc87ed7981cd30ad5f874a1556780293f67388fc75feab3bb037  cli/road3_async_benchmark
12c8a8b65f5021fe1219de9809cdd910c6969f785189297bfb4cafc590c49cd0  decode
```

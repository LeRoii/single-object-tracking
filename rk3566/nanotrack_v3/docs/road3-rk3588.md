# RK3588 可见光局部三分类检测器

当前是候选训练工作流。保留 `person=0`、`rider=1`、`vehicle=2`，不可加载旧九类模型后把 bicycle 的 ID 1 直接当骑行者。输入是人机点选、跟踪复核或丢失重捕所需的局部图像。典型调用为从 3840×2160 裁 416×416，RGB、114 补边、除以 255，再进 640 或 512 网络。源坐标中目标短边 32–160 像素优先。

## 训练数据约定

- 人包括站立、行走、跑步、坐着及推车的人。自行车、电瓶车、摩托、敞开骑乘三轮上的人及同车乘客与车合成一个框。空车不输出。轿车、客货车、工程车及封闭三轮归车辆，车内乘员不另框。不能确定的对象保持未知。
- VisDrone 原始类别 2 是候选坐姿人体。几何条件检查水平位置、重叠、上下关系和尺度，多个可行配对冲突时排除。MOT 还要求相邻采样中两条轨迹持续关联并满足相对位移约束。无乘员证据的两轮车、模糊配对、类别 0/11、过小的边缘碎片在训练及自动验证图里遮罩，已保留目标优先。中性遮罩可能形成捷径，单靠自动验证不能推出场景表现。
- 仅当原标注、独立检测和姿态证据满足相应条件才纳入 LaSOT、UAV123 和 UAVDT。跟踪框只用作候选，画面中额外目标要遮罩，重叠严重则放弃。辅助模型不能保证找全，残余漏标需要单独检查。困难负样本在原标注检查后增加检测加姿态二次过滤。初版明确命中的独立空车样本稀少。
- VisDrone DET/MOT 共用去掉 uav 和前导零的父视频号。旧 DET 训练出现过的编号一律不进人工评测。验证来源与训练来源编号冲突时隔离。其余训练来源按固定哈希分出 proxy，逐图 SHA-256、分组与原图路径检查跨集合泄漏。视频号不能证明异名的同场景完全互斥。
- 训练图与 proxy 使用自动标签。校准集和冻结评测集都保留未遮罩的完整像素，自动建议仅供逐帧复核。冻结集在人工逐图审查、实例覆盖及清单锁定前禁止当作真值。非训练阶段的集成和板端证据只允许使用统一的 `data/occ_video_1`，不引入人工评测 ROI 或现场保留视频。

## 可复现的独立环境

使用专用工件目录。以下 `A` 指本次运行的根路径，复跑请改为新的空路径。所有输入与输出（含训练日志、缓存、临时环境和模型）保留在 Git 外。运行前确认本地数据集和模型 SHA-256。

```bash
R=/home/u20/single-object-tracking
W=/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking
A=/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218
P=$R/.venvs/yolov8-visdrone/bin/python
mkdir -p "$A/weights" "$A/wheels" "$A/settings/Ultralytics"
"$P" -m pip download --no-deps --dest "$A/wheels" ultralytics==8.3.228 polars==1.31.0
"$P" -m pip install --no-deps --no-index --target "$A/packages" "$A"/wheels/*.whl
ln -s /usr/share/fonts/truetype/dejavu/DejaVuSans.ttf "$A/settings/Ultralytics/Arial.ttf"
export PYTHONPATH="$A/packages:$W/rk3566/nanotrack_v3/tools"
export YOLO_OFFLINE=true YOLO_AUTOINSTALL=false YOLO_CONFIG_DIR="$A/settings"
export MPLCONFIGDIR="$A/mpl" PYTHONDONTWRITEBYTECODE=1 OMP_NUM_THREADS=2 OPENBLAS_NUM_THREADS=1 POLARS_MAX_THREADS=2
cd "$A/weights"
```

## 第一次筛选的配对检查

`A`、`W`、`R`、`P`、`RK`、`OLD` 使用上文定义。`data-v1` 自动验证中的 323 张图片遮过部分像素。以下步骤从原图重取同样的窗口，保留有效目标和忽略区，只改变输入像素。未遮罩样本必须与原编码一致。重新编码、漏标及忽略区仍可能影响误报。此处的 proxy 只用于研发。

```bash
"$P" -m road3.unmasked --dataset "$A/data-v1" --out "$A/unmasked"
"$P" -m road3.predict --root "$A/unmasked" --split proxy --legacy --model "$OLD" --out "$A/predictions/legacy-unmasked"
"$P" -m road3.occ --root "$R/data/occ_video_1" --model "$OLD" --legacy --out "$A/occ/legacy"
TAG=yolov8n_screen-640
"$P" -m road3.export --weights "$A/runs/yolov8n_screen/weights/best.pt" --dataset "$A/data-v1" --side 640 --count 64 --out "$A/onnx/$TAG"
"$P" -m road3.predict --root "$A/data-v1" --split proxy --model "$A/onnx/$TAG/detector.onnx" --out "$A/predictions/$TAG"
"$P" -m road3.predict --root "$A/unmasked" --split proxy --model "$A/onnx/$TAG/detector.onnx" --out "$A/predictions/$TAG-unmasked"
"$P" -m road3.occ --root "$R/data/occ_video_1" --model "$A/onnx/$TAG/detector.onnx" --out "$A/occ/$TAG"
PYTHONPATH="$W/rk3566/nanotrack_v3/tools" MKL_NUM_THREADS=2 "$RK" -u -m road3.convert --source "$A/onnx/$TAG" --dataset "$A/data-v1" --out "$A/rknn/$TAG-fp16" --simulate 480 --source-commit 862e410b3a9a0aa05755eb9362bfcbe33d5caaa8 --training-commit c98397a6a7df523158ca5f639dd20e736aa74343
"$A/host-debug/test_detector_profile" "$A/rknn/$TAG-fp16/detector-manifest.json"
"$P" -m road3.evaluate --root "$A/data-v1" --split proxy --legacy "$A/predictions/legacy-proxy" --candidate "$A/predictions/$TAG" --out "$A/predictions/$TAG-metrics.json"
"$P" -m road3.evaluate --root "$A/data-v1" --split proxy --legacy "$A/predictions/legacy-proxy" --candidate "$A/rknn/$TAG-fp16/simulator" --out "$A/predictions/$TAG-fp16-metrics.json"
"$P" -m road3.evaluate --root "$A/unmasked" --split proxy --legacy "$A/predictions/legacy-unmasked" --candidate "$A/predictions/$TAG-unmasked" --out "$A/predictions/$TAG-unmasked-metrics.json"
```

在统一的 `occ_video_1`，仅考察给定裁剪的 car_001 车辆检测上限。首帧以该帧中心初始化，其后裁剪使用上一可见标注中心。在 169–181 帧保持最后可见中心并排除估计框。文件帧号从 0 开始。每帧命中条件为至少一个车辆候选与目标 IoU≥0.5。保留所有候选及坐标，不根据它们跟随。其他车辆无完整真值，不统计这里的误报、跟踪、重捕或控制。`rois.txt` 独立于推理结果，可用于板端定序检测耗时对照。

权重来自 [Ultralytics v8.3.0 发布页](https://github.com/ultralytics/assets/releases/tag/v8.3.0)，按文件名从该版本下载并核验。旧 YOLOv8n 采用已归档的公开初始权重。环境使用 torch 2.4.0+cu121、torchvision 0.19.0、numpy 1.26.4 和 Python 3.10。目录优先级隔离原 Rockchip Ultralytics 分支。

| 文件 | SHA-256 |
| --- | --- |
| `$A/wheels/ultralytics-8.3.228-py3-none-any.whl` | `eb90fb08567c15a797b0f0dfe66281af2a0766b40c8db056ddbb699119306cb6` |
| `$A/wheels/polars-1.31.0-cp39-abi3-manylinux_2_17_x86_64.manylinux2014_x86_64.whl` | `ada7940ed92bea65d5500ae7ac1f599798149df8faa5a6db150327c9ddbee4f1` |
| `$A/weights/yolo11s.pt` | `85a76fe86dd8afe384648546b56a7a78580c7cb7b404fc595f97969322d502d5` |
| `$A/weights/yolo11n.pt` | `0ebbc80d4a7680d14987a577cd21342b65ecfd94632bd9a8da63ae6417644ee1` |
| `$A/weights/yolo11m.pt` | `d5ffc1a674953a08e11a8d21e022781b1b23a19b730afc309290bd9fb5305b95` |
| `$A/weights/yolo11m-pose.pt` | `29b17eaf3a3117cbea906090dbedf9159f7c6a49db58ec8b99ed2dfde1cf6eb2` |
| `$R/artifacts/yolov8-visdrone9/source/yolov8n.pt` | `f59b3d833e2ff32e194b5bb8e08d211dc7c5bdf144b90d2c8412c47ccfc83b36` |

## 数据构建和训练

```bash
"$P" -u -m road3.supplement --data /home/u20/dataset --det "$A/weights/yolo11m.pt" --pose "$A/weights/yolo11m-pose.pt" --out "$A/supplement"
"$P" -u -m road3.dataset --data /home/u20/dataset --det "$A/weights/yolo11m.pt" --pose "$A/weights/yolo11m-pose.pt" --supplement "$A/supplement" --out "$A/data-v1"
"$P" -m road3.prepare_review --data /home/u20/dataset --dataset "$A/data-v1" --out "$A/review-v1"
"$P" -u -m road3.train --data "$A/data-v1" --out "$A/runs/yolov8n_screen" --model "$R/artifacts/yolov8-visdrone9/source/yolov8n.pt"
```

每个实验输出路径必须独立，保存 `inputs.json`、`args.yaml`、`results.csv`、`train.log`、权重及完成后的 `completed.json`。AMP 预检使用工作目录下的 `yolo11n.pt`。预热后名义 batch 16，最后 15 轮关闭 Mosaic，保留 EMA。训练器按自动 proxy 的 mAP50–95 写 best。业务选型另用人工标定集的误报约束和召回，不能把训练器 best 自动提升为交付模型。

## 人工复核和评测

在上面的独立环境运行以下命令，打开 [本机复核界面](http://127.0.0.1:8768)。远程开发时可用 SSH 端口转发到同一环回端口，服务不对外监听。

```bash
"$P" -m road3.review --root "$A/review-v1"
```

图片索引使用分集内的 1 起始序号。初始框是数据集自动建议，无跟踪结果。紫色虚线是不确定区域建议，保存时不会自动加入忽略。需逐一检查标签和框、补齐所有可见目标。难判区域可单独标为忽略，不要用大面积忽略回避漏检。能判别的空车、推车和交通背景只勾相应场景，仍按类别口径补框。分类和框均确认后勾选整图已核对。存疑不计入可锁定数量。修订按图写入 `revisions`，不更改预标文件。实际复核完成后，停止界面再运行以下命令。

```bash
"$P" -m road3.review --root "$A/review-v1" --lock calibration
"$P" -m road3.review --root "$A/review-v1" --lock frozen
```

锁定要求全量已审核、冻结每类至少 100 框，并覆盖空车、推车、多人同乘、车流交会、遮挡和困难背景。有缺项时需重新取样和复核。按新路径生成新的版本，保留已冻结历史。系统做逐条校验和哈希绑定，不代替人工身份认证。

### 对照协议

下例为自动 proxy 研发对照。经人工确认的 `calibration`、`frozen` 改用 `$A/review-v1` 及对应 split，各自生成独立预测目录。每次测量保留完整 `predictions.json`、`raw.jsonl`、报告及模型。每个新输出路径只写一次。

```bash
OLD="$R/artifacts/yolov8-visdrone9/export/yolov8n-visdrone9-rkopt.onnx"
"$P" -m road3.predict --root "$A/data-v1" --split proxy --legacy --model "$OLD" --out "$A/predictions/legacy-proxy"
"$P" -m road3.evaluate --root "$A/data-v1" --split proxy --legacy "$A/predictions/legacy-proxy" --out "$A/predictions/legacy-proxy/metrics.json"
```

原模型先按原类别做 NMS。用固定几何打分把 ID 0 人体与 1/5/8 的自行车、敞开三轮及摩托合成一个骑行者，取最弱置信度，排除一人多车歧义。其余 2/3/4/6/7 合为车，同类再去重。关联和类别合并仅访问预测。此过程会漏掉只检出一部分的骑行者。三类模型直接使用原生分类。共同使用每网格最高分、裁剪到 ROI、按类 NMS 0.45。主对照阈值 0.25，按置信度排序一对一匹配，类别正确且 IoU≥0.5 计命中。落入忽略区达到预测面积一半且不匹配任何有效框的预测不计。AP 采用最低分 0.001 固定合框，101 点包络插值，IoU 0.50–0.95 步长 0.05。

`road3.evaluate` 增加 `--candidate` 指定新预测目录。仅人工标定集搜索分类型候选阈值，以全局每百 ROI 最多额外 5 个误报和不降低车召回为条件，最大化宏召回。冻结集必须用 `--operating-point` 指向同模型的标定报告。确认和恢复阈值未获人工与时序证据前保留保守默认值。人工标签来自完整图像，与训练中遮罩过的 proxy 分开报告。

- 所有向量按人、骑行者、车排序。混淆矩阵行是真值，列是预测，第四行/列表示无匹配。另计源 ROI 内短边小于 32、32–63、64–95、96–160、大于 160。coverage90 是正确匹配且覆盖至少 90% 标注面积的目标占全部真值的比例。
- clicks128 是以各优先尺寸真值中心假设 128×128 初框的诊断，复刻确认、几何、歧义与 IoU 门槛。detector_miss 可与其他类别重合。没有现场点击、真实时序、重捕和控制结论。召回目标按人 +10、骑行者 +15、车 ≥0、宏平均 +8 个百分点，量化每类相对同源 FP16 下降不超 2 个百分点。

## 导出、量化与主机验证

先运行公开权重的转换检查。它不产生可装机三类包。使用单独 Toolkit2 2.3.2 的 Python，勿继承训练用的 Ultralytics 路径。模型量化采用 RK3588 W8A8 通道级 PTQ，默认 FP16 作为同源参考。

```bash
RK="$R/.venvs/rknn-convert/bin/python"
"$P" -m road3.ptq --dataset "$A/data-v1" --out "$A/ptq-v1"
"$P" -m road3.export --weights "$A/weights/yolo11s.pt" --side 640 --count 8 --smoke --dataset "$A/data-v1" --out "$A/onnx/smoke11s"
PYTHONPATH="$W/rk3566/nanotrack_v3/tools" MKL_NUM_THREADS=2 "$RK" -u -m road3.convert --source "$A/onnx/smoke11s" --ptq "$A/ptq-v1" --dataset "$A/data-v1" --out "$A/rknn/smoke11s" --simulate 4
```

正式候选用训练目录 `weights/best.pt`，去掉 `--smoke`，每个输入尺寸独立导出，默认验证 64 张图。转换需要 `--source-commit` 和 `--training-commit`，以导出代码和训练代码的完整 Git 哈希为准。去掉 `--ptq` 得到 FP16。模拟器在 build 后使用内存里的模型，不加载生产二进制。保留原始 416 图像、两种无损缩放及训练清单的身份，不把 PTQ 与业务阈值标定混淆。

Road3 用 6 个 NCHW 张量，步长 8/16/32，每个步长 64 通道 DFL 原始值及 3 通道 sigmoid 概率。转换前比对原始 PT 的所有锚点坐标、分类概率和阈值后匹配。C++ SDK 传入 RGB UINT8 NHWC，不绕过预处理。INT8 要求实际张量为八位仿射量化，scale 正且有限，零点与有符号/无符号范围一致。SDK 用 `want_float=1` 一次反量化，manifest 的 `float32` 描述解码接口。保留按文件哈希、类别顺序、尺寸和角色校验。旧 FP 包仍走原全局门槛。

- Road3 三类阈值在模型清单的 `thresholds` 中按人、骑行者、车排列。candidate 初始 0.25，initialization 初始 0.50，recovery 初始 0.25。候选门槛在按类选最大值后、候选数量截断前应用。搜索使用候选与重捕门槛较高者，初始化确认严格大于门槛。实例歧义仍检查原始强候选。不得从低分候选直接授予控制。
- 人、骑行者、车共用通用尺寸、疑似复核和显示规则。身份和视频失效门槛继续独立生效，车辆的边缘、运动和亮度专属规则只适用于 ID 2。旧标签集 ID 1 不参与新增骑行者逻辑。
- 旧模型回退时要同时切回对应 RKNN、清单、标签及配置。默认部署文件保持不变。

主机 C++ 检查使用开发板任务已归档的头文件，未链接实际板端推理库。

```bash
cd "$W"
cmake -S rk3566/nanotrack_v3 -B /home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218/host-debug -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENABLE_RKNN_RUNTIME=OFF -DBUILD_A8_ADAPTER_TESTS=ON -DA8_SDK_INCLUDE_DIR=/home/u20/.codex/worktrees/rk3588-a8-cross-compile/single-object-tracking/artifacts/direction-debug-20261119 -DRKNN_INCLUDE_DIR=/home/u20/single-object-tracking/artifacts/board-validation/ten-car-main-debug-integration-20261122
cmake --build /home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218/host-debug -j3
ctest --test-dir /home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218/host-debug --output-on-failure
g++ -std=c++17 -Wall -Wextra -Wpedantic -fsyntax-only -Irk3566/nanotrack_v3/include -I/home/u20/single-object-tracking/artifacts/board-validation/ten-car-main-debug-integration-20261122 -I/usr/include/opencv4 rk3566/nanotrack_v3/src/yolo_rknn_engine.cpp rk3566/nanotrack_v3/src/main.cpp
"$A/host-debug/test_detector_profile" "/home/u20/single-object-tracking/artifacts/pod-main-5e24d55-20261215/payload/models/detector/detector-manifest.json"
```

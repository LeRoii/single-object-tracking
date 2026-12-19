# RK3588 可见光局部三分类检测器

本次训练、模型身份、指标和已知风险见[主机结果](road3-host-results.md)。本文按步骤列出复现命令。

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

下方命令的 `--legacy-positive-tracks` 只用于重建本轮历史样本。新训练请省略，说明见文末 MOT 轨迹编号核查。

```bash
"$P" -u -m road3.supplement --data /home/u20/dataset --det "$A/weights/yolo11m.pt" --pose "$A/weights/yolo11m-pose.pt" --out "$A/supplement"
"$P" -u -m road3.dataset --data /home/u20/dataset --det "$A/weights/yolo11m.pt" --pose "$A/weights/yolo11m-pose.pt" --supplement "$A/supplement" --out "$A/data-v1" --legacy-positive-tracks
"$P" -m road3.prepare_review --data /home/u20/dataset --dataset "$A/data-v1" --out "$A/review-v1"
"$P" -u -m road3.train --data "$A/data-v1" --out "$A/runs/yolov8n_screen" --model "$R/artifacts/yolov8-visdrone9/source/yolov8n.pt"
```

每个实验输出路径必须独立，保存 `inputs.json`、`args.yaml`、`results.csv`、`train.log`、权重及完成后的 `completed.json`。AMP 预检使用工作目录下的 `yolo11n.pt`。预热后名义 batch 16，最后 15 轮关闭 Mosaic，保留 EMA。训练器按自动 proxy 的 mAP50–95 写 best。业务选型另用人工标定集的误报约束和召回，不能把训练器 best 自动提升为交付模型。

## 人工复核和评测

在上面的独立环境运行以下命令，打开 [本机复核界面](http://127.0.0.1:8768)。服务只监听开发主机的环回地址。远程开发时可用 SSH 或编辑器将开发主机的 8768 转发到本机任意可用端口。浏览器打开转发工具给出的本机 HTTP 地址，保存时页面与请求的主机名和端口须一致。

```bash
"$P" -m road3.review --root "$A/review-v1"
```

在自动转发端口的对话里，始终从 [开发主机复核入口](http://127.0.0.1:8768/) 打开。浏览器地址栏可能显示临时端口，重新连接时仍点原入口。若使用普通浏览器，在浏览器所在电脑的终端运行 `ssh -N -L 127.0.0.1:8768:127.0.0.1:8768 用户名@开发主机`，保持连接并在地址栏输入 `http://127.0.0.1:8768/`。

图片索引使用分集内的 1 起始序号。初始框是数据集自动建议，无跟踪结果。紫色虚线是不确定区域建议，保存时不会自动加入忽略。需逐一检查标签和框、补齐所有可见目标。难判区域可单独标为忽略，不要用大面积忽略回避漏检。能判别的空车、推车和交通背景只勾相应场景，仍按类别口径补框。

点击右侧编号定位并选中框。滚轮以指针为中心从 1× 到 8× 缩放，右键拖动或开启“平移”移动视野。选中状态切换类别会改框，按 Esc 取消选择，按住 Shift 可在框内新增。放大时保留原始像素，按空格临时隐藏标注，所有框仍以 416×416 原图坐标保存。点“全图”复查四周有无遗漏。分类和框均确认后勾选整图已核对。存疑不计入可锁定数量。修订按图写入 `revisions`，不更改预标文件。实际复核完成后，停止界面再运行以下命令。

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
- clicks128 是以各优先尺寸真值中心假设 128×128 初框的诊断。新版报告带 `initialization=unique_click_no_seed_iou_floor`，保留类别评分、置信度、点击包含及实例消歧，取消初框 IoU 的 0.20 否决条件。与真值比较仍要求同类且 IoU≥0.50。历史报告按原版本复算。detector_miss 可与其他类别重合。没有现场点击、真实时序、重捕和控制结论。召回目标按人 +10、骑行者 +15、车 ≥0、宏平均 +8 个百分点，量化每类相对同源 FP16 下降不超 2 个百分点。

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
# 先按后文 road3.baseline 生成同后端旧模型参考，再执行模拟对照。
"$P" -m road3.evaluate --root "$A/data-v1" --split proxy --legacy "$A/rknn/legacy-rebuilt/simulator" --candidate "$A/rknn/$TAG-fp16/simulator" --out "$A/predictions/$TAG-fp16-sim-v2.json"
"$P" -m road3.evaluate --root "$A/unmasked" --split proxy --legacy "$A/predictions/legacy-unmasked" --candidate "$A/predictions/$TAG-unmasked" --out "$A/predictions/$TAG-unmasked-metrics.json"
```

在统一的 `occ_video_1`，仅考察给定裁剪的 car_001 车辆检测上限。首帧以该帧中心初始化，其后裁剪使用上一可见标注中心。在 169–181 帧保持最后可见中心并排除估计框。文件帧号从 0 开始。每帧命中条件为至少一个车辆候选与目标 IoU≥0.5。保留所有候选及坐标，不根据它们跟随。其他车辆无完整真值，不统计这里的误报、跟踪、重捕或控制。`rois.txt` 独立于推理结果，可用于板端定序检测耗时对照。

### 评测协议 road3_v2

`protocol=road3_v2` 统一了点选模拟器对未标注区域的处理。忽略区只影响检测计分。点选时保留所有候选，计入点选处置信度大于 0.50 的每个实例，即使该类别确认阈值更高。Python 与 C++ 拒绝候选阈值大于 0.50 的配置。冻结集不能混用不同版本的标定结果。`--floating` 需对应同一 ONNX、训练来源、标签、阈值、输入、输出和 Toolkit 版本的 FP16 模拟结果。

- 只在锁定的 `calibration` 上搜索。候选阈值在 0.08–0.50 之间搜索。初始化确认阈值分别以 0.05 为步长在 0.50–0.90 之间扫描，要求正确采用数至少为 1 且不低于基线，误选总数不能增加，满足条件后优先正确采用数、较少误选、较低门槛。无可行点报错。静态数据不给出重捕阈值。
- `detected_clicks` 是目标已正确检出时的初始化结果。`wrong_click_details` 按顺序区分另一已标目标、类别错误、IoU 不足。忽略区缺少目标真值，最后两项可能包含其他未标对象。候选 ROI 固定，未模拟点击移动引发的重新裁图、时序和跟踪结果。
- 首批 v2 输出中的 `$A/predictions/yolov8n_screen-640-official-{new,fp16,plain}-v2.json` 保留历史。new 对应自动验证 ONNX，plain 对应未遮罩 ONNX，fp16 早期使用不同后端，仅记录诊断，不进入正式比较。新命令统一用 `legacy-rebuilt` 做模拟参考，代码拒绝混用后端。

## 仅用训练分区二次挖掘

```bash
"$P" -u -m road3.mine --out "$A/mining-v1" --data /home/u20/dataset --dataset "$A/data-v1" --model "$A/onnx/yolov8n_screen-640/detector.onnx"
"$P" -u -m road3.refine --det "$A/weights/yolo11m.pt" --pose "$A/weights/yolo11m-pose.pt" --data /home/u20/dataset --dataset "$A/data-v1" --mining "$A/mining-v1" --out "$A/data-v2" --batch 2
```

挖掘器先复核训练父视频分区、存量 ROI 和 MOT 轨迹次数。在本轮候选内，每个源图每类至多一个中心。使用原图像素和首轮检测输出按置信度及框质量排序。目标漏检或偏框优先，背景按最高误检分数排序。补充数据包含困难样本与独立检测支持的普通样本，记录各自难度。空车区域需有对应的两轮车检测，人体检测、姿态、原标签均无重叠乘员才纳入，画面中允许有其他已标目标。未标次要目标遮罩，不遮住有效框。检测和姿态共享训练来源，相符仍可能出错。微调数据复制原训练和自动验证图片与标签，新增 `hard_*`，沿用原 proxy 索引并重新检查全部文件。旧工件保留。

对第二轮样本运行 `"$P" -m road3.ptq --dataset "$A/data-v2" --out "$A/ptq-v2"`。只对相应训练源使用它。模型切换不复用错误数据版本的校准清单。

## 开发板原生 Debug 的固定 ROI 耗时对照

以下是离线期间准备的板端命令，尚未在板上执行。由开发板验证任务在获准的源提交和开发板环境执行。只跑开发板，无控制、串口或吊舱调用。需提前记录板卡身份、系统、NPU 时钟、温度、并行负载、动态库哈希、编译器和构建命令，两个模型保持条件一致。核对源码无本地修改。`RUNTIME_INCLUDE` 和 `RUNTIME_LIBRARY` 为已有板端头文件目录及 librknnrt.so，`BUILD` 是新的本机 Debug 目录。`VIDEO` 指向统一 `1.mp4`，`TRACE` 对应上文 `rois.txt`。`OLD_DIR` 指向原 VisDrone9 三件套，`NEW_DIR` 指向待测候选目录。`OUT` 必须为新路径。

```bash
cmake -S rk3566/nanotrack_v3 -B "$BUILD" -DCMAKE_BUILD_TYPE=Debug -DENABLE_RKNN_RUNTIME=ON -DRKNN_INCLUDE_DIR="$RUNTIME_INCLUDE" -DRKNN_LIBRARY="$RUNTIME_LIBRARY"
cmake --build "$BUILD" --target road3_roi_benchmark -j2
PYTHONPATH="$PWD/rk3566/nanotrack_v3/tools" python3 -B -m road3.benchmark --binary "$BUILD/road3_roi_benchmark" --commit "$(git rev-parse HEAD)" --video "$VIDEO" --trace "$TRACE" --legacy "$OLD_DIR" --candidate "$NEW_DIR" --out "$OUT"
```

- 工具校验输入 SHA-256，限定 RK3588。对相同 271 个 416×416 ROI 反复解码，跳过第一遍预热，后四遍异步工作线程和初始化各 1,084 次。每帧交替先后顺序，单次只发一个请求，用源程序默认阈值 0.25 和 NMS 0.45。CPU 4–7。无命中也保留。每个模型独立进程，峰值 RSS 含解码器。仅统计第一轮顺序仍可能有温度偏差，临界结果需重复核对。
- 日志 `AI_DET_INFER.wall_ms` 统计工作线程推理调用全过程，不计解码、排队或回调，和历史指标同界。另列预处理、推理取数、后处理、提交、线程 CPU 时间和请求至取得答复的时间。异步平均和 P95、初始化平均分别计算新旧比，目标 ≤1.10。55.73 / 58.76 / 50.97 ms 仅为历史参考。
- 归档 `comparison.json`、标准输出/错误、两份输入清单及板端上下文。`--commit` 来自编译时的干净源码，脚本记录该值，无法独立认证源与二进制关联。板端还要在相同 NanoTrack 模型、配置和输入下运行完整异步链路，检查回调 P95、帧率、过期率、恢复及误重捕。单模块结果不推断上述指标或授权控制。

## 同一模型的 Python 与部署解码器对照

先从独立代码树按前文生成 host-debug。`road3_decoder_probe` 只链接现有 C++ 后处理，喂入主机内存中的真实 float 张量。用非零的裁剪原点还原坐标。逐图核对分数 ≥0.25 的候选个数、顺序、类别、置信度、四个边界。置信度差不能超过 1e-5，边界不能相差超过 0.01 像素。九类按原类别检查，然后才在评估端合框。无运行库、NPU 或时延推断。

```bash
cmake --build "$A/host-debug" --target road3_decoder_probe -j2
PROBE="$A/host-debug/road3_decoder_probe"
"$P" -m road3.decoder --binary "$PROBE" --model "$OLD" --legacy --dataset "$A/data-v1" --samples 64 --out "$A/predictions/legacy-cpp.json"
for TAG in yolov8n_screen-640 yolo11n_screen-640
do
  "$P" -m road3.decoder --binary "$PROBE" --model "$A/onnx/$TAG/detector.onnx" --dataset "$A/data-v1" --samples 64 --out "$A/predictions/$TAG-cpp.json"
done
OLD_DIR="$R/artifacts/pod-main-5e24d55-20261215/payload/models/detector"
PYTHONPATH="$W/rk3566/nanotrack_v3/tools" MKL_NUM_THREADS=2 "$RK" -u -m road3.baseline --dataset "$A/data-v1" --legacy "$OLD_DIR" --model "$OLD" --out "$A/rknn/legacy-rebuilt" --simulate 480 --probe "$PROBE" --unmasked "$A/unmasked"
```

基线从核对过的原始图和转换参数重新 build。只用内存模拟器做同后端对照。生成的 `host-rebuilt-legacy.rknn` 即使同尺寸也有独立身份，不能替换板端存档。转换新增的 `--unmasked` 复用同一个内存模型，`--probe` 将解码结果逐图和 C++ 对齐，`--review` 只有在人工锁定后使用。`simulator`、`unmasked` 中的 `raw.jsonl` 为相同像素下不同后端对照的原始预测。`cpp.json` 是对应原始张量核对摘要。

### YOLO11n 和 YOLO11s 的筛选命令

```bash
cd "$A/weights"
"$P" -u -m road3.train --data "$A/data-v1" --out "$A/runs/yolo11n_screen" --model "$A/weights/yolo11n.pt"
"$P" -u -m road3.train --data "$A/data-v1" --out "$A/runs/yolo11s_screen" --model "$A/weights/yolo11s.pt" --batch 8
```

复用「第一次筛选的配对检查」的导出、预测、评测和统一车辆诊断步骤，以各自 `runs` 目录和 `TAG` 为准，输出使用独立的 `$TAG-{new,plain,fp16}-v2.json`。首个 YOLO11n 的 FP16 使用 `--source-commit 40da260940f54f3ecb8bb8164e31aba9e3bc1f13 --training-commit c98397a6a7df523158ca5f639dd20e736aa74343`，在新增模拟器解码核对选项之前完成。

在同后端重算 FP16 对照时，仅更换基线来源和输出名。自动评测始终按图索引和预测 SHA-256 对齐。

```bash
for TAG in yolov8n_screen-640 yolo11n_screen-640
do
  "$P" -m road3.evaluate --root "$A/data-v1" --split proxy --legacy "$A/rknn/legacy-rebuilt/simulator" --candidate "$A/rknn/$TAG-fp16/simulator" --out "$A/predictions/$TAG-fp16-sim-v2.json"
done
```

## 独立的主机校验和 Debug 配置

旧包只接受存档三项哈希。三类候选使用固定 0.25/0.50/0.25，分别用于候选生成、初始化类别确认、复核和恢复的检测分数下限。每个目录只含模型、标签、模型清单、交互式配置和 SHA256SUMS。模型与标签按配置所在目录解析。可以整目录搬移。在不同模型间切换时替换整个 `--config` 路径，保持视频、跟踪器和控制器参数一致。该配置只供原生 Debug 使用，生产路径和跟踪器模型不变。

```bash
cd "$W"
cmake --build "$A/host-debug" --target test_detector_profile -j2
preflight_detector() {
  D="$A/staged/$1"
  shift
  "$P" -m road3.stage --out "$D" "$@" &&
  (cd "$D" && sha256sum -c SHA256SUMS) &&
  "$A/host-debug/test_detector_profile" --config "$D/detector.conf" \
    --video "$R/data/occ_video_1/1.mp4" --model-dir "$OLD_DIR/../nanotrack" \
    --controller-config "$OLD_DIR/../../config/controller.conf"
}
preflight_detector legacy --legacy --source "$OLD_DIR"
for TAG in yolov8n_screen-640-fp16 yolo11n_screen-640-fp16 yolo11n_screen-640-int8
do
  preflight_detector "$TAG" --source "$A/rknn/$TAG"
done
```

主机检查共用真实命令行解析、清单解析和模型文件校验。需要 RKNN 头文件，无须运行库。它没有初始化 RKNN 上下文，不能证明设备加载成功。`sha256sum -c` 的清单文件本身要和交接记录中的散列核对。旧包目录是 `$A/staged/legacy`，不允许以主机重建物代替。

复现第一轮 INT8 转换及同源 FP16 的补充对照，使用第一轮的训练脚本和原始导出。

```bash
TAG=yolo11n_screen-640
for PREC in int8 fp16-check
do
  PTQ=()
  if [ "$PREC" = int8 ]; then PTQ=(--ptq "$A/ptq-v1"); fi
  PYTHONPATH="$W/rk3566/nanotrack_v3/tools" MKL_NUM_THREADS=2 "$RK" -u -m road3.convert \
    --source "$A/onnx/$TAG" --dataset "$A/data-v1" --out "$A/rknn/$TAG-$PREC" \
    "${PTQ[@]}" --simulate 480 --probe "$PROBE" --unmasked "$A/unmasked" \
    --source-commit 47b6a8ee25ee3f96e0827d7dca82e4a4af44c248 --training-commit c98397a6a7df523158ca5f639dd20e736aa74343
done
"$P" -m road3.evaluate --root "$A/data-v1" --split proxy --legacy "$A/rknn/legacy-rebuilt/simulator" --candidate "$A/rknn/$TAG-int8/simulator" --floating "$A/rknn/$TAG-fp16/simulator" --out "$A/predictions/$TAG-int8-sim-v2.json"
"$P" -m road3.evaluate --root "$A/unmasked" --split proxy --legacy "$A/rknn/legacy-rebuilt/unmasked" --candidate "$A/rknn/$TAG-int8/unmasked" --floating "$A/rknn/$TAG-fp16-check/unmasked" --out "$A/predictions/$TAG-int8-plain-sim-v2.json"
```

### 中断后的恢复

独立保存原始目录。`--resume` 仅接受有优化器和 EMA、尚未完成的 `weights/last.pt`。在新目录继承原 CSV 和历史检查点，按相同数据、参数、总轮数恢复优化器及调度进度。程序会核对源权重、已完成的连续轮次、保存参数、原始数据审核报告和当前数据。新训练和恢复的 `completed.json` 会记录周期检查点的 SHA-256。CSV 的 time 字段由每个进程从零开始计时，不能直接当作跨进程总耗时。中途恢复会重新初始化取样器，和无中断训练不保证逐比特相同。

```bash
cd "$A/weights"
"$P" -u -m road3.train --data "$A/data-v1" --out "$A/runs/yolo11s_screen_r1" \
  --model "$A/runs/yolo11s_screen/weights/last.pt" --resume --batch 8
```

本次 `yolo11s_screen` 停在完成第 14 轮后，`yolo11s_screen_r1` 以同一参数从第 15 轮恢复。复现时正常完成的 30 轮不需要主动中断。

### 已保存权重的筛选和微调

`road3.select` 只看训练期的未遮罩自动 proxy。确认它与训练时的 proxy 保持同一分组、原始 ROI、类别、框及忽略区域。旧图用 SHA-256 锁定的九类 ONNX 预测，新图用各次保存的 PyTorch FP32 权重，二者复用相同后处理。先检查车辆召回、误报预算以及 32–160 像素目标模拟正确点选数，优先通过全部目标的权重，再按是否满足上述条件、模拟误选、达标项数、全尺度与重点尺度的等权宏召回以及点选和误报情况排序。完全相同时优先默认 best.pt。没有符合要求的模型也输出诊断候选，`promotion` 永远为 false。入围权重继续同后端验证，指标不能以选择时的异后端结果替代。

所有传入的 pt 都应来自可信的本机训练。记录训练状态、CSV 连续性、实际训练参数、训练来源及每个已记录检查点的哈希。第一批 8n、11n 训练完成时只记录了 best/last 两个文件，筛选范围据此限制。恢复后的 11s 和之后的新版本还记录每 5 轮的周期权重。非默认权重必须经 `--selection` 关联到对应训练、类别和筛选结果。不会改写原本的 best.pt。

```bash
cd "$A/weights"
RUN=yolov8n_screen
"$P" -u -m road3.select --run "$A/runs/$RUN" --dataset "$A/data-v1" \
  --unmasked "$A/unmasked" --legacy "$A/predictions/legacy-unmasked" \
  --out "$A/selection/$RUN.json" --device cpu --batch 4
```

正式微调从同一骨干的筛选训练权重开始，另开 AdamW 调度。保留 AMP、EMA、批量 8 和 nbs 16，最后 15 轮关闭 Mosaic。已有训练头使用 `--warmup-bias-lr 0.0` 防止初始偏置步长过大。总计执行 30+90 轮，若选中某一周期权重，应另列其具体训练进度。筛选可用 `--device cuda:0`。声明非默认权重时导出附加 `--selection "$A/selection/$RUN.json"`，转换从 export.json 取该文件哈希并复核。

复查旧的 8n FP16 时沿用上面的 11n 补充对照转换命令，只将 TAG 改为 `yolov8n_screen-640` 并单独执行 `PREC=fp16-check`。评测调用如下。

```bash
TAG=yolov8n_screen-640
"$P" -m road3.evaluate --root "$A/unmasked" --split proxy --legacy "$A/rknn/legacy-rebuilt/unmasked" --candidate "$A/rknn/$TAG-fp16-check/unmasked" --out "$A/predictions/$TAG-fp16-plain-sim-v2.json"
```

## 十车固定 ROI 回归

主机以仓库 `scripts/evaluate_occ_video_1.py` 的 `full_object_estimates_v1` 读取统一视频的十条真值序列。每条 271 帧，内部帧号从 0 开始。首帧用真值中心定位，之后用最近一个有实测完整框的中心裁 416×416，在遮挡或出视野时保持上次实测中心。真值仅用于准备固定测试输入和事后评分。PNG 保存解码器输出，不做有损重编码。同一个像素索引可供 ONNX 和 Toolkit 内存模拟。不得用这些样本训练、选择检测阈值或挖掘训练样本。

```bash
"$P" -u -m road3.vehicle --root "$R/data/occ_video_1" --out "$A/vehicle-v1"
"$P" -u -m road3.vehicle --root "$A/vehicle-v1" --out "$A/vehicles/legacy" --model "$OLD" --legacy
TAG=yolov8n_screen-640
"$P" -u -m road3.vehicle --root "$A/vehicle-v1" --out "$A/vehicles/$TAG" --model "$A/onnx/$TAG/detector.onnx"
```

`vehicle.jsonl` 只含 ID、图像路径、哈希。`trace.jsonl` 另存 ROI、可评分框、部分可见的实测中心及独立的估计中心。输入完整性由 `identity.json` 记录。`road3.baseline` 和 `road3.convert` 增加 `--vehicle "$A/vehicle-v1"` 可直接用对应内存模型和 C++ 解码器测试。`report.json` 记录每车的漏检帧、最高分车的命中、最高 IoU 命中、再可评分后的检出延迟。使用 0.25 分数及 IoU≥0.50。最高分车可能是另一辆车。

- 仅对完整可见且有实测整车框的 2,491 个目标时刻计算普通 IoU。部分遮挡、估计、可见无框、完全遮挡、出视野时不计漏检或普通 IoU。可用时，对最高分车另记与可见中心或估计中心的像素距离，仅用于检查。
- `returns` 包含所有从无可评分框到有可评分框的过渡，含 car_004 帧 42 无测量框后的帧 43。按 gap 原因区分。`delay=null` 表示该连续可评分段没有命中。不得把统计中的过渡都叫作遮挡后重捕。
- 输入由历史真值固定，未运行跟踪控制，也未标注所有背景目标。不能据此推断误报、误重捕、速度或设备性能。

## 首轮 11s 与 8n 的额外对照

`yolo11s_screen_r1` 的 `epoch25.pt` 采用从零开始的文件名，对应第 26 个完成轮次。按该权重实际经历的训练轮数将第二段延长到 94 轮。首轮仍完整跑完 30 轮。

```bash
cd "$A/weights"
RUN=yolo11s_screen_r1
"$P" -u -m road3.select --run "$A/runs/$RUN" --dataset "$A/data-v1" \
  --unmasked "$A/unmasked" --legacy "$A/predictions/legacy-unmasked" \
  --out "$A/selection/$RUN.json" --device cuda:0 --batch 8
"$P" -u -m road3.train --data "$A/data-v2" --out "$A/runs/yolo11s_refine" \
  --model "$A/runs/$RUN/weights/epoch25.pt" --epochs 94 --patience 94 \
  --lr .00035 --warmup-bias-lr 0 --batch 8
for SIDE in 640 512
do
  TAG="$RUN-$SIDE"
  "$P" -u -m road3.export --weights "$A/runs/$RUN/weights/epoch25.pt" \
    --dataset "$A/data-v1" --side "$SIDE" --count 64 --out "$A/onnx/$TAG" \
    --selection "$A/selection/$RUN.json"
  "$P" -u -m road3.decoder --binary "$PROBE" --model "$A/onnx/$TAG/detector.onnx" \
    --dataset "$A/data-v1" --samples 64 --out "$A/predictions/$TAG-cpp.json"
done
TAG=yolov8n_screen-640
PYTHONPATH="$W/rk3566/nanotrack_v3/tools" MKL_NUM_THREADS=2 "$RK" -u -m road3.convert \
  --source "$A/onnx/$TAG" --dataset "$A/data-v1" --out "$A/rknn/$TAG-int8" \
  --ptq "$A/ptq-v1" --simulate 480 --probe "$PROBE" --unmasked "$A/unmasked" \
  --source-commit 39c21297d3143877f7178547231537c0c930b99f --training-commit c98397a6a7df523158ca5f639dd20e736aa74343
"$P" -m road3.evaluate --root "$A/unmasked" --split proxy --legacy "$A/rknn/legacy-rebuilt/unmasked" \
  --candidate "$A/rknn/$TAG-int8/unmasked" --floating "$A/rknn/$TAG-fp16-check/unmasked" \
  --out "$A/predictions/$TAG-int8-plain-sim-v2.json"
preflight_detector "$TAG-int8" --source "$A/rknn/$TAG-int8"
PYTHONPATH="$W/rk3566/nanotrack_v3/tools" MKL_NUM_THREADS=2 "$RK" -u -m road3.baseline \
  --dataset "$A/data-v1" --legacy "$OLD_DIR" --model "$OLD" --out "$A/rknn/legacy-vehicles" \
  --probe "$PROBE" --vehicle "$A/vehicle-v1"
```

后续 11s 的同条件 ONNX 运行复用前面的 `road3.predict`、`road3.evaluate`、`road3.occ`。
8n 与 11n 的 `road3.vehicle` 用各自首次筛选的 640 输入模型。

## C++ 初始化采用核对

实验仅模拟短边 32–160 像素目标的中心点。对每张图复用已有预测批次，不随初框重新裁剪。将 416 图像坐标整体平移到大图内，保留每个目标完整的 128×128 虚拟初框。旧模型先做固定三类映射。C++ 在 `LongTermRuntime::initialize` 中执行类别匹配、同帧检查、IoU、候选消歧和传入跟踪器的初框选择。检测数据源返回已保存的批次，跟踪器只记录收到的框。逐例比较所选候选序号和是否采用检测框。推理、控制和身份恢复都不在本实验内。实际点选在图像边界或偏心时的效果需另测。

```bash
cmake --build "$A/host-debug" --target road3_click_probe -j2
compare_clicks() {
  "$P" -u -m road3.clicks --root "$A/unmasked" --binary "$A/host-debug/road3_click_probe" \
    --role "$1" --report "$A/predictions/$2.json" --predictions "$A/$3" --out "$A/clicks/$4.json"
}
compare_clicks baseline yolo11s_screen_r1-640-plain-v2 predictions/legacy-unmasked legacy
compare_clicks baseline yolo11n_screen-640-int8-plain-sim-v2 rknn/legacy-rebuilt/unmasked legacy-sim
compare_clicks candidate yolov8n_screen-640-official-plain-v2 predictions/yolov8n_screen-640-unmasked yolov8n_screen-640
for TAG in yolo11n_screen-640 yolo11s_screen_r1-640 yolo11s_screen_r1-512
do
  compare_clicks candidate "$TAG-plain-v2" "predictions/$TAG-unmasked" "$TAG"
done
for TAG in yolov8n_screen-640 yolo11n_screen-640
do
  compare_clicks candidate "$TAG-int8-plain-sim-v2" "rknn/$TAG-int8/unmasked" "$TAG-int8"
  compare_clicks floating "$TAG-int8-plain-sim-v2" "rknn/$TAG-fp16-check/unmasked" "$TAG-fp16"
done
```

`cpp.UNIQUE_SAME_FRAME_CLICK` 同时包含正确与错误采用，需配合 `python.seed_correct` 和 `python.seed_wrong`。`NO_ESTABLISHED_MATCH` 表示未确认类别或类别歧义，`WEAK_OR_OFF_CLICK_MATCH` 还涵盖 IoU 不足，不能笼统归为漏检。

## 自动标签敏感性诊断

`road3.sensitivity` 只接受 `unmasked` 自动标签及同一后端的已核对默认报告。预设门槛分成两组。第一组只变候选门槛，按人、骑行者、车辆分别为 0.25/0.25/0.25、0.20/0.25/0.25、0.15/0.25/0.25、0.20/0.20/0.25。第二组保持默认候选门槛，对三类使用相同的初始化确认阈值 0.50、0.60、0.65、0.70。独立观察未匹配框增加和正确采用、错误采用的变化。输出全部场景，不生成部署参数。

```bash
TAG=yolo11s_screen_r1-640
"$P" -m road3.sensitivity --root "$A/unmasked" \
  --legacy "$A/predictions/legacy-unmasked" --candidate "$A/predictions/$TAG-unmasked" \
  --report "$A/predictions/$TAG-plain-v2.json" --out "$A/sensitivity/$TAG.json"
# 第一轮 yolov8n_screen-640 取 -official-plain-v2.json
TAG=yolov8n_screen-640
"$P" -m road3.sensitivity --root "$A/unmasked" \
  --legacy "$A/rknn/legacy-rebuilt/unmasked" --candidate "$A/rknn/$TAG-int8/unmasked" \
  --report "$A/predictions/$TAG-int8-plain-sim-v2.json" --out "$A/sensitivity/$TAG-int8.json"
# 前两组 n 的浮点参考使用同一 INT8 报告及 --role floating，候选目录为 $TAG-fp16-check/unmasked。
```

`at_default` 按父视频给出实例数及同类匹配数，逐一移除一个包含该类真值的父视频，按剩余实例数重算新旧召回差值。只有单个来源时返回空范围。这个变化范围反映样本集中程度，不能解释为置信区间。相同协议可用于新候选，严禁作为人工标定集或冻结集。

## 人工锁定后的配对流程

只有经复核人逐张确认并分别锁定的 300/600 张才用于本节。每次加载均重算类别数量、场景覆盖、审核历史与真值哈希，冻结评分前检查父视频、原始帧和图像 SHA-256 互斥，强制重读单独的标定原始预测、锁定标签并重放整个标定报告。同模型、同后端、同协议、同阈值才能继续。保存标定原始目录，不要在中间移动它。模拟与 ONNX 分开出报告，量化和 FP16 配对使用相同阈值。失败时不回退到自动标签。

```bash
TAG=yolo11s_screen_r1-640
D="$A/review-metrics/$TAG"
mkdir -p "$D"
for SPLIT in calibration frozen
do
  "$P" -m road3.predict --root "$A/review-v1" --split "$SPLIT" --legacy \
    --model "$OLD" --out "$D/old-$SPLIT"
  "$P" -m road3.predict --root "$A/review-v1" --split "$SPLIT" \
    --model "$A/onnx/$TAG/detector.onnx" --out "$D/new-$SPLIT"
done
"$P" -m road3.evaluate --root "$A/review-v1" --split calibration \
  --legacy "$D/old-calibration" --candidate "$D/new-calibration" --out "$D/calibration.json"
"$P" -m road3.evaluate --root "$A/review-v1" --split frozen \
  --legacy "$D/old-frozen" --candidate "$D/new-frozen" \
  --operating-point "$D/calibration.json" --out "$D/frozen.json"
```

Toolkit2 需对 `road3.baseline` 与两次 `road3.convert` 各使用独立新输出目录，加入 `--review "$A/review-v1" --probe "$PROBE"`。对应目录设为 `B0`、`B8`、`BF`，分别为重建旧模型、候选 INT8、候选 FP16。不能复用不同模型哈希的标定报告。另一次转换的模型须重新记录身份。

```bash
"$P" -m road3.evaluate --root "$A/review-v1" --split calibration \
  --legacy "$B0/calibration" --candidate "$B8/calibration" --floating "$BF/calibration" \
  --out "$D/sim-calibration.json"
"$P" -m road3.evaluate --root "$A/review-v1" --split frozen \
  --legacy "$B0/frozen" --candidate "$B8/frozen" --floating "$BF/frozen" \
  --operating-point "$D/sim-calibration.json" --out "$D/sim-frozen.json"
```

评测报告只描述训练期单帧能力。若无可行标定点，先查看标注一致性与模型失败案例，不在冻结集上继续调参。带实测阈值的包须另行协调验证，当前独立 Debug 均保留默认值。

## 主机模拟 SDK 调用

`road3_engine_probe` 是单独的测试可执行文件，编入 `src/yolo_rknn_engine.cpp` 和只在测试内提供的 RKNN 调用桩。沿用上文开启 `BUILD_A8_ADAPTER_TESTS` 且关闭 `ENABLE_RKNN_RUNTIME` 的主机 Debug 配置。它读实际工件字节、校验 manifest、模型及标签，构造有行跨度且偏置的 BGR 输入，检查 RGB、114 填边、NHWC UINT8、SDK 浮点输出请求、DFL 解码及原图坐标。两次正常调用分别使用初始化和恢复请求。另模拟七类失败，核对何时应释放输出、销毁上下文以及释放失败后不会重复释放。

```bash
cmake --build "$A/host-debug" --target road3_engine_probe -j2
ldd "$A/host-debug/road3_engine_probe"
for D in "$A"/staged/*
do
  "$A/host-debug/road3_engine_probe" "$D/detector-manifest.json" || exit 1
done
```

INT8 输出 `host-mock-only passed=8`，FP16 另测浮点端口的单位仿射参数，共 9 项。桩根据清单建立预期的 FP16 或 INT8 张量，人工合成含 1 个高分格点的输出。它不能读取模型内部的物理张量，也无法验证 Runtime 1.6.0、驱动 0.7.2 的真实返回方式。开发板需加载真实文件，记录实际张量、量化参数、SDK 与驱动版本，核对旧九类与三类模型并执行实际推理。

## 十条真实轨迹的主机闭环回放

这一步在当前源码上执行 NanoTrack、检测器、候选筛选、模板和控制器逻辑。权重执行使用 ONNX Runtime CPU。只从本地 Git 提交 `98ea1a54a38c73eb936cfae49d38268f4daf9395` 取 x86 适配的三个文件，CMake 在独立构建目录补齐枚举并将跟踪器文件后缀切到 `.onnx`，不改变跟踪器实现或 RKNN 生产构建。对照 `integration-contract.yaml` 的 RK3588 研发模型，三个跟踪器 RKNN 和 manifest 哈希与 `rk3588-debug-deploy/nanotrack` 一致。同目录的主机 ONNX 以及当前吊舱归档 controller.conf 均按 SHA-256 锁定。该配置与较早公共契约中的 controller 不同。采用可见光 BGR，开启相机运动估计，自动判定类别。用所给视频各目标第 0 帧实测框初始化，后续位置完全由程序产生。

- 初始化在同帧等待。后续由 `YoloDetectorAdapter` 执行真实 ROI 请求，主机先等计算结束，模拟 1 或 2 个视频帧后才能返回结果，期间禁止再次提交。检测模型和跟踪器根据轨迹可能请求不同的区域、次数或帧号。此处的延迟是预设条件，不能当作真实并发或 NPU 速度。
- 用现有 `scripts/evaluate_occ_video_1.py` 的 `full_object_estimates_v1`、`scope=full` 评估 `tracking_bbox`。原始 `evaluator.json` 逐目标保留全部失败项。附加统计仅在实测完全可见时用 IoU。部分遮挡用可见部分中心，估计中心误差单列。`below_045` 限已采纳且观测有效的帧，`hidden_observations` 统计完全遮挡或出画仍采纳观测的帧，`reacquired` 记录原始事件、来源与当帧测量。缺少 IoU 的事件不能视为正确重捕。可见框平均 IoU 包括可见时的预测框。全量诊断不回流训练或阈值选择。
- `report.json` 绑定输入、可执行文件、每车的起框与输出。实际跟踪器输出和固定真值裁剪的 `road3.vehicle` 检测结果分开解释。`host-manifest.json` 使用 ONNX 工件，只留在主机，禁止交付。

```bash
cd "$W"
cmake -S rk3566/nanotrack_v3/tools/road3_host -B "$A/host-onnx" -DCMAKE_BUILD_TYPE=Release
cmake --build "$A/host-onnx" --target road3_host_replay -j2
road3_replay() {
  "$P" -u -m road3.replay --root "$R/data/occ_video_1" \
    --binary "$A/host-onnx/road3_host_replay" \
    --tracker "$R/artifacts/rk3588-debug-deploy/nanotrack" \
    --controller "$OLD_DIR/../../config/controller.conf" "$@"
}
for DELAY in 2 1
do
  road3_replay --bundle "$A/staged/legacy" --onnx "$OLD" --delay "$DELAY" \
    --out "$A/closed-loop/legacy-d$DELAY"
  for TAG in yolo11s_screen_r1-640 yolov8n_screen-640 yolo11n_screen-640
  do
    road3_replay --bundle "$A/staged/$TAG-fp16" --onnx "$A/onnx/$TAG/detector.onnx" \
      --delay "$DELAY" --baseline "$A/closed-loop/legacy-d$DELAY/report.json" \
      --out "$A/closed-loop/$TAG-d$DELAY"
  done
done
```

主机回放不打开串口、不发送控制。上述命令在本地 Python 3.10 环境下执行，ONNX Runtime 1.19.2 使用 CPU provider。可见框与状态机差异须待 RK3588 原生执行复查。

## 历史 A8 耗时复核

```bash
"$P" -m road3.historical --root /tmp/sot1217review \
  --controller "$OLD_DIR/../../config/controller.conf" --out "$A/historical-a8.json"
```

该命令只重算 12 月 16–17 日已存档日志。检查 12 轮的已记录输入清单、配置、CPU 亲和性、调用顺序、时间差、提交 ID 与完成 ID、416×416×3 字节、各帧接收批次和原始时间戳。`inputs.sha256` 中没有 detector 标签、manifest 或输入画面的哈希，不能声称同一画面的新旧实测。历史日志不运行新模型。每个日志本身的 SHA-256 也保留在报告中。

- 运行中检测耗时取 `AI_DET_INFER.wall_ms`，排除初始化请求。另列提交和线程 CPU 时间。这里一次调用按一次实际执行的检测统计，不摊到所有跟踪帧。
- `CALL_END.callback_us` 按同序日志及 INIT、TRACKING、SUSPECTED、SEARCHING 分开。吞吐量以同一跟踪段内非初始化回调相邻开始时刻的间隔计算，区间总数除以总秒数。不能把它解释为视频输出帧率。
- 过期只统计有接收记录的异步检测结果，沿用归档 `detector_stale_ms=150`。来源帧到接收帧的间隔表示视频进度。没有接收帧的请求单列，不默认未过期。
- 历史日志均为 `AI_CAMERA_MOTION=0`、`AI_CONTROL_LIMIT=0`、`AI_DEBUG_IMAGES=0`。开发板正式对照仍需同板、同设置、相同视频输入并完成预热，独立统计实际回调 P95、FPS、检测超时和未交付批次。

### 关闭相机估计和 128 像素起框

历史日志可对齐的 1,423 个运行中结果中，1,321 个相隔一帧。因此增加关闭相机运动估计、固定延迟一帧的对照。第一组使用第 0 帧实测框。第二组用第 0 帧目标中心四舍至最近整数（恰好半像素时取偶数），在 1920×1080 视频上生成 128×128 初框并限制在图内。后者是点选尺度压力测试。十辆车初始尺寸约 29–45 像素，历史 4K 画面里目标的像素尺寸未必相同。初始化之后不把真值传入运行时。检查 `init.adopted`、`init.seed`、`initial_class` 及首帧实际跟踪框，区分分类、采用检测框和成功跟踪。

```bash
cmake -S rk3566/nanotrack_v3/tools/road3_host -B "$A/host-onnx-camera" -DCMAKE_BUILD_TYPE=Release
cmake --build "$A/host-onnx-camera" --target road3_host_replay -j2
road3_camera_off() {
  "$P" -u -m road3.replay --root "$R/data/occ_video_1" \
    --binary "$A/host-onnx-camera/road3_host_replay" \
    --tracker "$R/artifacts/rk3588-debug-deploy/nanotrack" \
    --controller "$OLD_DIR/../../config/controller.conf" --delay 1 --camera-off "$@"
}
for MODE in off center
do
  OPT=()
  if [ "$MODE" = center ]; then OPT=(--center128); fi
  road3_camera_off "${OPT[@]}" --bundle "$A/staged/legacy" --onnx "$OLD" \
    --out "$A/closed-loop/$MODE-legacy-d1"
  for TAG in yolov8n_screen-640 yolo11n_screen-640 yolo11s_screen_r1-640
  do
    road3_camera_off "${OPT[@]}" --bundle "$A/staged/$TAG-fp16" --onnx "$A/onnx/$TAG/detector.onnx" \
      --baseline "$A/closed-loop/$MODE-legacy-d1/report.json" --out "$A/closed-loop/$MODE-$TAG-d1"
  done
done
```

新建实验时旧模型与候选须用同一可执行文件、相机开关、延迟和初始化方式。已归档的相机开启实验使用首次主机回放版本的二进制。

## 训练、评测、量化数据复核

```bash
"$P" -u -m road3.audit --root "$A" --data /home/u20/dataset --out "$A/audit-v2.json"
```

使用上面的 `data-v1`、`data-v2`、`unmasked`、`review-v1` 和 `ptq-v2` 目录约定。复查每个训练样本的图像和标签校验值，确认两阶段训练前缀和代理验证的对应关系，核对困难样本、辅助权重、父视频划分。按图像实际路径再次求父组，检查原始文件的 SHA-256 是否跨集重复，统计单组最大占比以及同一 MOT 序列、类别、轨迹作裁剪锚点的最大次数。原始文件哈希按路径排序后以 `sha256␠␠绝对路径换行` 形式合并再哈希，避免在 Git 保存数千条地址。不同文件编码或相近场景不能由这些检查彻底排除。重复出现在同一帧的次要目标不受锚点采样次数约束。

对 PTQ 重新运行固定种子抽样，对应 1,000 个未遮罩原始裁剪，逐像素比对 512 和 640 PNG。量化校准只使用训练集。独立标定和冻结集的类别及尺寸统计均来自评审前建议，实际人工复核进度和锁定真值另记于 `review` 字段。复核状态变更后使用新的输出文件。

### 点选尺寸压力对照及已有结果重算

沿用 `road3_camera_off`，把 `--center128` 改为 `--center64`，将对应输出和基准路径中的 `center-` 都换成 `half-`。64 仅代表 128 像素在 4K 与 1080p 等比例缩放后的几何尺寸，416 裁剪和网络输入均不变。目标中心来自首帧实测框，未模拟手动点选误差。此处不将 64 或 128 用作训练、阈值或线上起框建议。

```bash
road3_camera_off --center64 --bundle "$A/staged/legacy" --onnx "$OLD" \
  --out "$A/closed-loop/half-legacy-d1"
for TAG in yolov8n_screen-640 yolo11n_screen-640 yolo11s_screen_r1-640 yolo11s_screen_r1-512
do
  road3_camera_off --center64 --bundle "$A/staged/$TAG-fp16" --onnx "$A/onnx/$TAG/detector.onnx" \
    --baseline "$A/closed-loop/half-legacy-d1/report.json" --out "$A/closed-loop/half-$TAG-d1"
done
```

在原 `road3.replay` 参数后添加 `--check-only`，会复查当前输入、命令、所有输出哈希、延迟、现存逐帧记录、原始评估报告和每项目标统计，任何变化均报错。此模式不执行推理或修改文件。静态十车记录可用 `road3.vehicle.score(root, output, check_only=True)` 从原始检测重算。

起框诊断里，`make_initial_log_row` 保存的是输入框，检测框采用情况以单列的 `HOST_INIT` 为准。控制器从第二帧才有常规跟踪结果。全序列统计保留第 0 帧，因此 64 及 128 的首帧都会拉低 IoU 和全量通过率。另看第 1–270 帧，避免初框本身导致低 IoU 的误读。

## Toolkit 内存模拟与实际跟踪请求对照

检测器在 `rknn.build`、`export_rknn` 后仍驻留同一个 Toolkit2 进程，用无硬件目标的 `init_runtime()` 做模拟。NanoTrack 使用当前转换环境中的 ONNX Runtime CPU。每次由 C++ 跟踪器和实际异步适配器生成 416 裁剪，按目标输入大小双线性缩放、BGR 转 RGB 后传给模拟器。C++ 接收浮点逻辑输出并执行正式解码器。布局、实际板端输出类型和量化参数、RKNN 运行库与 NPU 耗时仍须分别在开发板上验证。主机从未通过读取已导出 RKNN 字节执行推理。

统一关闭相机估计，首帧实测框初始化，固定一帧延迟。两组分别记录 `requests.jsonl`，保留每次请求的帧、左上角、用途、RGB 和响应的 SHA-256。`road3.live` 只读重算逐帧报告，并从视频独立重建每次 RGB 字节。它复核已保存记录和响应摘要，不重新执行网络。输入必须和当时的二进制、解释器及模型一致。不同 ONNX Runtime 版本或纯 ONNX 闭环不可混作同一对照。重建的九类模型 SHA-256 单列，不替代归档模型。闭环与人工复核集合不得在同一次转换中运行。

```bash
cd "$W"
cmake -S rk3566/nanotrack_v3/tools/road3_host -B "$A/host-simulator" -DCMAKE_BUILD_TYPE=Release
cmake --build "$A/host-simulator" --target road3_host_replay -j2
road3_toolkit() {
  local module="$1"
  shift
  env PYTHONDONTWRITEBYTECODE=1 OMP_NUM_THREADS=2 OPENBLAS_NUM_THREADS=1 MKL_NUM_THREADS=2 \
    PYTHONPATH="$W/rk3566/nanotrack_v3/tools" "$RK" -u -m "road3.$module" "$@"
}
LOOP=(--loop-binary "$A/host-simulator/road3_host_replay" \
  --loop-tracker "$R/artifacts/rk3588-debug-deploy/nanotrack" \
  --loop-controller "$OLD_DIR/../../config/controller.conf" --loop-root "$R/data/occ_video_1")
REF=(--model "$OLD" --legacy "$OLD_DIR" --out "$A/rknn/legacy-loop")
road3_toolkit baseline "${REF[@]}" --dataset "$A/data-v2" "${LOOP[@]}"
road3_toolkit live "${REF[@]}" "${LOOP[@]}"
PAIRED=("${LOOP[@]}" --loop-baseline "$A/rknn/legacy-loop/loop/report.json")
TAG=yolov8n_screen-640
NEW=(--source "$A/onnx/$TAG" --out "$A/rknn/$TAG-int8-loop")
road3_toolkit convert "${NEW[@]}" --dataset "$A/data-v1" --ptq "$A/ptq-v1" --simulate 0 \
  --source-commit 39c21297d3143877f7178547231537c0c930b99f \
  --training-commit c98397a6a7df523158ca5f639dd20e736aa74343 "${PAIRED[@]}"
road3_toolkit live "${NEW[@]}" "${PAIRED[@]}"
```

`-int8-loop` 是对首轮图的另一次导出，仅用于验证流程。精调版本把 `"${PAIRED[@]}"` 与 `--simulate 480 --probe "$PROBE" --unmasked "$A/unmasked" --vehicle "$A/vehicle-v1"` 同时交给一次转换，固定裁剪和动态请求都绑定到该次导出的模型。

## 从原图重新裁剪的点选对照

`road3.recrop` 从 `data-v2` 与 `unmasked` 成对的 480 个训练期代理样本中，取短边 32–160 像素的标注框。排除触及原裁剪边界、完整 128 像素点选区域超出原图、目标超出新裁剪的样本。按源文件、类别和原图框去重，相邻帧仍可能来自同一轨迹。以标注框的几何中心（保留半像素）模拟理想点击，从原始未遮罩画面按 `detector_crop_roi` 规则取 416×416 无损 PNG。预测只读取 `recrop.jsonl`，原始目标、父视频和源图哈希单列于 `trace.jsonl`。通过 `prepare --check-only` 从头核对图像和标签。

在 `road3_click_probe --recrop` 中重建原图大小和坐标系，检查 `LongTermRuntime::initialize` 请求的实际 ROI。给它预先检测到的结果并核对所选候选索引与检测框是否被采用。NanoTrack 用只记录起框的替身，未执行后续跟踪。旧九类使用 `road3.predict.legacy` 合并后再进相同初始化规则，不能视作线上旧版点选表现。统计只针对被点目标，正确要求类别正确且 IoU≥0.5。重新裁剪后的其他目标未做穷尽标注，此处不计算 FP/100 或 AP。

固定报告默认 0.25/0.50 以及人、骑行者、车辆候选门槛 0.20/0.20/0.25 配合统一确认门槛 0.50、0.60、0.65、0.70 的四组压力测试。追踪 `new_errors` 与 `removed_errors` 的目标 ID，区分错误总数与新增错误。`probe.mismatches` 必须为空。不得用自动标签、这些阈值或车辆回放替代人工标定。各输出根目录须为新目录。以下命令中构建使用与前述 `host-debug` 一致的 CMake 参数，把构建路径换为 `host-recrop`，仅构建 `road3_click_probe`。

```bash
cmake --build "$A/host-recrop" -j3 --target road3_click_probe
RCP="$A/host-recrop/road3_click_probe"
RC="$A/recrop-v1"
"$P" -m road3.recrop prepare --dataset "$A/data-v2" --plain "$A/unmasked" --out "$RC"
"$P" -m road3.recrop prepare --dataset "$A/data-v2" --plain "$A/unmasked" --out "$RC" --check-only
"$P" -m road3.recrop predict --root "$RC" --out "$A/recrops/legacy" --model "$OLD" --legacy
"$P" -m road3.recrop score --root "$RC" --out "$A/recrops/legacy" --binary "$RCP"
for TAG in yolov8n_screen-640 yolo11n_screen-640 yolo11s_screen_r1-640 yolo11s_screen_r1-512
do
  "$P" -m road3.recrop predict --root "$RC" --out "$A/recrops/$TAG" --model "$A/onnx/$TAG/detector.onnx"
  "$P" -m road3.recrop score --root "$RC" --out "$A/recrops/$TAG" --binary "$RCP" \
    --baseline "$A/recrops/legacy/clicks.json"
done
road3_toolkit baseline --model "$OLD" --legacy "$OLD_DIR" --dataset "$A/data-v2" \
  --out "$A/rknn/legacy-recrop" --probe "$PROBE" --recrop "$RC"
"$P" -m road3.recrop score --root "$RC" --out "$A/rknn/legacy-recrop/recrop" --binary "$RCP"
```

精调版在上述组合转换时另加 `--recrop "$RC"`。用 `road3.recrop score --root "$RC" --out "$A/rknn/$TAG-$PREC/recrop" --binary "$RCP" --baseline "$A/rknn/legacy-recrop/recrop/clicks.json"` 比较，`PREC` 为 `fp16` 或 `int8`。给 `score` 追加 `--check-only` 可重放初始化选择并核对已存报告。

## 十车并发检测与跟踪耗时

`road3_async_benchmark` 在 `road3_roi_benchmark` 固定裁剪之外测量检测频率变化与跟踪器资源竞争。与原生交互式 Debug 程序使用相同的跟踪器、异步检测器和控制器源码。输入视频、十车初框、三个 NanoTrack 权重和 manifest、控制器、检测器三件套、可执行文件、源码版本、平台和 SDK 均绑定身份。首帧框由 `full_object_estimates_v1` 的第 0 帧实测框生成，控制器使用历史 A8 归档版本。主机准备种子文件，再随同其他输入交板端验证对话。操作对象仅限开发板。

```bash
"$P" -m road3.concurrent seeds --trace "$A/vehicle-v1/trace.jsonl" --out "$A/async-seeds.txt"

# 开发板已有上文的原生 Debug 构建目录，使用全新结果目录。
cmake --build "$BUILD" --target nanotrack_v3 road3_roi_benchmark road3_async_benchmark -j2
PYTHONPATH="$PWD/rk3566/nanotrack_v3/tools" python3 -B -m road3.concurrent board \
  --binary "$BUILD/road3_async_benchmark" --commit "$(git rev-parse HEAD)" \
  --video "$VIDEO" --seeds "$SEEDS" --tracker "$TRACKER" --controller "$CONTROLLER" \
  --legacy "$OLD_DIR" --candidate "$NEW_DIR" --rounds 5 --out "$ASYNC_OUT"
```

- 每个进程先完整回放 car_001 预热，随后按 car_001 至 car_010 顺序跑 5 轮。每个模型的运行中检测和 TRACKING 回调分别至少 1,000 次。数量不足时保留原始文件，另选新目录等量增加双方轮数。检测线程绑定 CPU 4–7，OpenCV 单线程，关闭相机运动估计。进程内保持同一个工作线程，轨迹之间仅在尾帧后排空异步队列。变化接近门槛时应重跑并关注温度、频率和后台负载。
- 输入按 1080p 视频顺序读取，不丢帧，不加帧率限制，时间取单调时钟。检测器实际处理何时提交的哪个裁剪取决于当次跟踪结果。每次处理从读取图像之后起计，包含 `process_frame` 与模板撤销确认，不含视频解码、A8 图像预处理、日志落盘、UART 和吊舱回调的其他成本。吞吐按同一段内相邻非初始化帧开始时刻计算，包含视频读取。开发板上还需原生交互式调试和正确性验证。
- `AI_DET_INFER.wall_ms` 逐次配对提交和实际返回，初始化另列。记录运行中每次平均、P95、每非初始化帧平均工作线程占用、请求比例、TRACKING 回调 P95、吞吐与进程峰值 RSS。`age_ms` 取提交帧与返回帧开始时间戳之差，严格大于 150 ms 为过期，分母仅含实际交付的运行中结果。末帧后排空的批次计入工时并单列，未记为已交付。两组各轮独立和汇总统计都保留。比较结果不自动发布模型。
- 主机检查使用 `tools/road3_host` 构建同名程序，运行参数为 `1.mp4 async-seeds.txt 跟踪模型目录 controller.conf detector.onnx host-manifest.json 标签文件 1`。主机进程使用 x86 ONNX 桥，不能绑定 RK3588 核，`parse(..., host=True)` 的结果被板端比较器拒绝。

## 复查已暂存的单模型 Debug 目录

```bash
TAG=yolo11s_screen_r1-640-int8
"$P" -m road3.stage --source "$A/rknn/$TAG" --out "$A/staged/$TAG" --check-only
# ARCHIVE 指向原 VisDrone9 detector-manifest.json 所在目录
"$P" -m road3.stage --source "$ARCHIVE" --out "$A/staged/legacy" --legacy --check-only
```

检查源和目标文件的 SHA-256、五个文件的准确清单、配置及校验列表内容。只读模式还对照本机 Toolkit2 2.3.2 导出的未加密 RKNN v6 文件尾部元数据，检查长度、来源、目标平台、输入及输出端口顺序、形状和量化标记。仅本批次三类模型核对输出名，旧九类图使用数字名。文件内输入形状为 NCHW，调用接口仍提交 NHWC UINT8。相同接口的不同模型会有相同的尾部元数据，必须同时核对完整模型 SHA-256。该诊断限于已观察的本地导出格式，其他版本需重新核对。浮点模型端口的空量化标记无法证明每层的内部精度。实际加载、SDK 返回的布局、比例因子、零点和运行延迟须在开发板检查。

## 重算主机结果与模型身份

本轮精调 11s 640 的 FP16 和 INT8 必须指定 `--retry 1`，其余精调导出使用默认值。已有报告只读复算可直接用[首选模型复核命令](road3-host-results.md#只读复核首选模型)。以下写入命令仅用于新建报告。

```bash
TAG=yolo11s_refine-640
for PREC in onnx fp16 int8
do
  RETRY=0
  NAME="$TAG-$PREC"
  if [ "$TAG" = yolo11s_refine-640 ] && [ "$PREC" != onnx ]; then
    RETRY=1
    NAME="$NAME-r1"
  fi
  "$P" -m road3.report --root "$A" --tag "$TAG" --precision "$PREC" \
     --retry "$RETRY" --out "$A/verified/$NAME.json"
done
# 原地只读重算
"$P" -m road3.report --root "$A" --tag "$TAG" --precision "$PREC" \
  --retry "$RETRY" --out "$A/verified/$NAME.json" --check-only
```

仅处理上述目录布局和固定样本数。重新核对两阶段训练、选择记录和标签、64 张 PyTorch/ONNX 及 C++ 结果的数值误差和哈希、模拟输出的 C++ 框计数、PTQ 文件、RKNN 与独立目录。由原始预测重新计算两版 480 张对照、敏感性、C++ 选框、2,710 车辆帧和 1,482 个重新裁剪的点选结果。重算使用归档的预测和一致性记录，模型前向、源图隔离和闭环时序另按相应章节复验。固定 `host-debug` 和 `host-recrop` 探针路径，勿将重新编译的二进制写入这些归档路径。若使用第一轮指定权重的 `yolo11s_screen_r1-640` 或 `yolo11s_screen_r1-512`，追加 `--dataset data-v1`，仅支持其 ONNX 证据。`promotion=false`，不会生成已验收模型。

## 同一转换会话保留待复核图的预测

为避免后续重建模型产生不同文件哈希，可在转换时追加 `--cache-review "$A/review-v1"`，仍需保留 `--probe "$PROBE"`。旧模型用 `road3.baseline` 和单独的 `--out "$A/rknn/legacy-cache"`。该选项与 `--review` 互斥。推理只取得图像路径、ID 和 SHA-256，输出仅保存在训练工件目录 `calibration/` 和 `frozen/`，与界面、人审记录、实际闭环输入隔离。对照组及候选都不查看预测来改选图、改标注或调参。

```bash
TAG=yolo11s_refine-640
for SPLIT in calibration frozen
do
  "$P" -m road3.predict --root "$A/review-v1" --split "$SPLIT" \
    --model "$A/onnx/$TAG/detector.onnx" --out "$A/predictions/$TAG-$SPLIT"
  # 以下旧模型命令整个批次只运行一次
  "$P" -m road3.predict --root "$A/review-v1" --split "$SPLIT" --legacy \
    --model "$OLD" --out "$A/predictions/legacy-$SPLIT"
done
for PREC in onnx fp16 int8
do
  RETRY=0
  NAME="$TAG-$PREC"
  if [ "$TAG" = yolo11s_refine-640 ] && [ "$PREC" != onnx ]; then
    RETRY=1
    NAME="$NAME-r1"
  fi
  "$P" -m road3.report --cache-only --root "$A" --tag "$TAG" --precision "$PREC" \
    --retry "$RETRY" --out "$A/verified/$NAME-cache.json"
done
```

旧模型将 `TAG` 设为 `legacy`，仅使用 `onnx` 和 `fp16`。`--cache-only` 校验图像、预测对齐、原始文件 SHA-256、模型身份及模拟器的 C++ 误差记录，结果固定 `scored=false`。缓存不替代复核、锁定、标定或冻结评测。人工锁定后可用上述配对评测命令，把新旧 ONNX 的目录换为 `$A/predictions/{模型名}-$SPLIT`。模拟器旧模型 `B0=$A/rknn/legacy-cache`。本轮 11s 640 精调对应 `B8=$A/rknn/yolo11s_refine-640-int8-r1`、`BF=$A/rknn/yolo11s_refine-640-fp16-r1`。其他精调模型使用实际清单目录名。使用冻结集前记录所选模型、协议、标定报告和阈值，冻结结果只做最终评估。

## 原始九类与三类各自经过初始化的点选对照

```bash
# 按 host-debug 一节的参数另配一个空目录 host-class-clicks
cmake --build "$A/host-class-clicks" --target road3_click_probe -j2
TAG=yolo11s_screen_r1-640
"$P" -m road3.native_clicks --root "$A/recrop-v1" \
  --binary "$A/host-class-clicks/road3_click_probe" \
  --legacy "$A/recrops/legacy" --candidate "$A/recrops/$TAG" \
  --out "$A/native-clicks/$TAG.json"
# 模拟器使用 --legacy "$A/rknn/legacy-recrop/recrop" 与
# --candidate "$A/rknn/$TAG-int8/recrop"，另取独立输出文件。
```

`--check-only` 逐目标重放校验。旧模型使用原九类框，不合并人体、车或骑乘工具，类别确认按九类处理。三类用自己的输出，均经 C++ `LongTermRuntime::initialize`。继续使用逐目标重裁、固定 128 初框，保留所有高于 0.50 的竞争框。旧模型维持 0.25/0.50，新模型做与重裁章节相同的预设试验。该对照只数实际采用检测框后与自动目标的 IoU≥0.5、IoU<0.5、未采用三种情况。IoU 达标可能类别错误，未采用时仍可用原框起跟。三类预测的类别错误另列，不将旧 ID 1 视作 rider。新增和消除的低 IoU 样本 ID 均保留，净减少不能证明没有新错误。旧九类归并后按类评分的表格保持单列。

## 训练期保留的 MOT 三次采样

```bash
"$P" -m road3.mot prepare --root "$A" --data /home/u20/dataset --out "$A/mot-v2" --include-partial
"$P" -m road3.mot predict --root "$A/mot-v2" --out "$A/mot/legacy" --model "$OLD" --legacy
"$P" -m road3.mot predict --root "$A/mot-v2" --out "$A/mot/$TAG" --model "$A/onnx/$TAG/detector.onnx"
"$P" -m road3.mot check --root "$A/mot-v2" --out "$A/mot/$TAG"
```

`prepare` 可追加 `--check-only`。用 `road3.convert` 或 `road3.baseline` 追加 `--mot "$A/mot-v2" --probe "$PROBE"`，用 `mot check` 指向转换目录下的 `mot` 重算。仅用于训练期检验泛化，模型和 checkpoint 的选择、训练和标定不使用这些输入。无需调用 NanoTrack。排除 VisDrone2019-MOT-test-dev 中与全部 DET/MOT train 或 val 父组重叠的视频，并对比本次已用原始帧 SHA-256。仍不能排除异名、异编码的近似场景。

同一序列轨迹一次，允许原编号 0，使用相距 3 个原始帧的三个位置。三次均要求无截断、原图短边 32–160、全框在当前裁剪内，优先取全清晰三帧，否则允许轻遮挡。以合格起始帧中位位置复现。第一次按目标中心放 416 裁剪，其余用上次标注中心，比较模型用同一输入。默认 0.25 候选，旧九类按上述固定规则合并。三个清晰位置中同类 IoU≥0.5 命中 0、1、2、3 次的轨迹数见 `histogram`。全体清晰帧的 `hits/visible` 也含混合轨迹中的清晰位置。轻遮挡单列最近同类框中心距标注中心不超过标注对角线 1/4 的次数，未检出计未命中。VisDrone 遮挡标记及自动合成框无法证明精确可见区域。没有完整负例、错误身份、误重捕、板端或现场结论。

## 第二阶段精调、导出与复算

运行目录在 `$A/weights`。这批训练使用的初始权重由第一次筛选确定。以下命令按行顺序执行，每个 `--out` 需独立。若某行已完成，直接用其结果。

```bash
train_refine() {
  "$P" -u -m road3.train --data "$A/data-v2" --out "$A/runs/$1_refine" \
    --model "$A/runs/$2/weights/$3" --epochs "$4" --patience "$4" \
    --lr .00035 --warmup-bias-lr 0 --batch 8
  "$P" -u -m road3.select --run "$A/runs/$1_refine" --dataset "$A/data-v2" \
    --unmasked "$A/unmasked" --legacy "$A/predictions/legacy-unmasked" \
    --out "$A/selection/$1_refine.json" --device cuda:0 --batch 8
}
train_refine yolo11s yolo11s_screen_r1 epoch25.pt 94
train_refine yolov8n yolov8n_screen best.pt 90
train_refine yolo11n yolo11n_screen last.pt 90
```

使用 `selection/<run>.json` 记录的实际文件和 `--selection` 导出，三者使用 640，另对 11s 使用同一权重导出 512。下面以 11s 640 为例。`P`、`W`、`A`、`R` 沿用本文开头，`TRAIN_COMMIT` 为各自训练开始时的版本，`EXPORT_COMMIT` 为转换所用代码版本。

```bash
RUN=yolo11s_refine
TAG=$RUN-640
WEIGHT=$("$P" -c 'import json,sys;print(json.load(open(sys.argv[1]))["selected"])' "$A/selection/$RUN.json")
"$P" -u -m road3.export --weights "$A/runs/$RUN/weights/$WEIGHT" --side 640 --count 64 \
  --dataset "$A/data-v2" --out "$A/onnx/$TAG" --selection "$A/selection/$RUN.json"
PROBE="$A/host-debug/road3_decoder_probe"
"$P" -m road3.decoder --binary "$PROBE" --model "$A/onnx/$TAG/detector.onnx" \
  --dataset "$A/data-v2" --samples 64 --out "$A/predictions/$TAG-cpp.json"
TRAIN_COMMIT=39c21297d3143877f7178547231537c0c930b99f
EXPORT_COMMIT=e50a6966059388c86c6eb15003bd7abffaaa16bc
for PREC in fp16 int8
do
  PTQ=()
  if [ "$PREC" = int8 ]; then PTQ=(--ptq "$A/ptq-v2"); fi
  PYTHONPATH="$W/rk3566/nanotrack_v3/tools" MKL_NUM_THREADS=2 \
    "$R/.venvs/rknn-convert/bin/python" -u -m road3.convert \
    --source "$A/onnx/$TAG" --dataset "$A/data-v2" --out "$A/rknn/$TAG-$PREC" \
    "${PTQ[@]}" --source-commit "$EXPORT_COMMIT" --training-commit "$TRAIN_COMMIT" \
    --probe "$PROBE" --simulate 480 --unmasked "$A/unmasked" --vehicle "$A/vehicle-v1" \
    --loop-binary "$A/host-simulator/road3_host_replay" \
    --loop-tracker "$R/artifacts/rk3588-debug-deploy/nanotrack" \
    --loop-controller "$R/artifacts/pod-main-5e24d55-20261215/payload/config/controller.conf" \
    --loop-root "$R/data/occ_video_1" --loop-baseline "$A/rknn/legacy-loop/loop/report.json" \
    --recrop "$A/recrop-v1" --cache-review "$A/review-v1" --mot "$A/mot-v2"
done
```

模型转换与模拟共用一次内存会话，模拟的每个分组独立写入。两版代理标签在 data-v1 和 data-v2 的索引与图像完全相同。重建旧模型的各次输出哈希不同，只在各自对应的输入上比较。保存结果后按本文各节复算，`road3.report` 验证默认工作点，`road3.native_clicks`、`road3.replay`、`road3.live`、`road3.report --cache-only` 分开复验。

## 同一点击的类别确认和实际起框

`LongTermRuntime::initialize` 会先确认类别，再决定是否替换原框。类别已确认但未换框时，类别仍可能参与后续复核。以下命令重复运行同一 C++ 探针，分别统计选中的类别和送入短时跟踪器的初框。保留旧九类原生 ID 的列，禁止将其与三类 ID 直接对比。输入复用从原图重新裁剪的 1,482 个独立目标，均有完整 128×128 点击框。这组针对自动代理目标的静态诊断没有模拟人的点击偏差、首帧之后的漂移或身份重捕。

```bash
TAG=yolo11s_screen_r1-640
NAME=$TAG
NATIVE_OLD=$A/recrops/legacy
NATIVE_NEW=$A/recrops/$TAG
# 对 Toolkit 模拟改用下面三行，PREC 为 fp16 或 int8
# NAME=$TAG-$PREC
# NATIVE_OLD=$A/rknn/legacy-recrop/recrop
# NATIVE_NEW=$A/rknn/$NAME/recrop
"$P" -m road3.native_clicks --root "$A/recrop-v1" --binary "$A/host-class-clicks/road3_click_probe" \
  --legacy "$NATIVE_OLD" --candidate "$NATIVE_NEW" --initialization --out "$A/initialization/$NAME.json"
```

追加 `--check-only` 重跑并核对。每组的 `selected_labels_with_unknown` 行按人、骑行者、车排序，列按相应模型原生 ID 排序，最后一列为未确认。`class_only` 表示有类别、未换框。只有三类候选记录已换框和未换框的类别错误。采用与索引使用 C++ 的决策，几何由原始候选坐标或居中起框重算。`final_aligned` 统计最终输入框和目标 IoU≥0.5 的个数，`gained/lost` 记录与始终用原 128 框相比跨越该门槛的目标。未采用的框不会计入 `adopted_low`。两种口径不能互相抵消。

## 原始类别及空车风险

按 VisDrone 原始标注类别拆解同一批未遮罩代理图结果。`--data` 模式在取预测之前重建所有标注，校验父组、原 ROI、忽略区和图像哈希。它只读取训练用代理集。之后 `--index` 比较同一后端旧模型与候选，使用冻结的三类归并和默认阈值。两条命令各追加 `--check-only` 可复算，第一条复用已有辅助检测与姿态输出。需要重新跑辅助网络时指定新的索引输出文件。

```bash
"$P" -m road3.subgroups --root "$A" --data /home/u20/dataset --out "$A/proxy-subgroups.json"
NAME=yolo11s_refine-640
BASE="$A/predictions/legacy-unmasked"
NEW="$A/predictions/$NAME-unmasked"
# 若处理同一转换会话的模拟输出，NAME 加 -fp16 或 -int8，并改用
# BASE="$A/rknn/legacy-rebuilt/unmasked"
# NEW="$A/rknn/$NAME/unmasked"
"$P" -m road3.subgroups --root "$A" --index "$A/proxy-subgroups.json" --legacy "$BASE" \
  --candidate "$NEW" --out "$A/subgroups/$NAME.json"
```

- 整体结果按原始源类别拆开，`multi_rider` 计同一工具确立两位或以上乘员，`pedestrian_touches_cycle` 仅表示步行者与车框相交。两组都与前面原始类别重复计数。图像可含重复目标，不能把这些数量当独立行程或人工确认的推车、载人案例。源数据无法单独标识电瓶车。
- `person_inside` 指已正确匹配到骑行者的框中，至少有一个预测人体框的 80% 面积位于其中，包含其他行人投影重叠的可能。人和骑行者仍按类分别 NMS。未经人工核验，不自动抑制跨类别候选，也不减少初始化歧义计数。
- `isolated` 是两轮车原始框中未标交叠人员、四周留有检查空间、邻近遮罩与已知目标较少的部分。同帧同车只取首个合格窗口。`likely_vacant` 进一步要求 YOLO11m 检出车体及原始标注、辅助检测和姿态均无乘员证据。若骑行者预测覆盖车体至少一半且 IoU≥0.20，计一次 `with_rider`。该项仅提示误报风险，不据此把未配对车辆全部记为负例。

## 十车共同命中的框几何

独立验证两份固定 ROI 报告，再以同帧、同车、相同后端配对。仅在完全可见且双方都存在 IoU≥0.50 车辆框时，分别选最高 IoU 框分析中心和尺寸。不同模型对同一目标新增、丢失的命中保留 ID 单列。该比较使用真值，只用于拆解检测偏差。实际跟踪没有真值选框。

```bash
NAME=yolo11s_refine-640
BASE="$A/vehicles/legacy"
NEW="$A/vehicles/$NAME"
# Toolkit 模拟时 NAME 加 -fp16 或 -int8，并改用
# BASE="$A/rknn/legacy-vehicles/vehicle"
# NEW="$A/rknn/$NAME/vehicle"
"$P" -m road3.vehicle_geometry --root "$A/vehicle-v1" --legacy "$BASE" --candidate "$NEW" \
  --out "$A/vehicle-geometry/$NAME.json"
```

追加 `--check-only` 重算。`dx/dy` 是相对真值的平均有符号偏移，`center_px` 是欧氏距离平均值，`p95_center_px` 用向上取整的排序位置，单位为 1080p 源像素。宽、高、面积比对每个样本分别求比值后取均值。`iou_if_center_exact` 假设仅中心与真值一致，尺寸保持预测值。`iou_if_size_exact` 假设仅宽高与真值一致，中心保持预测值。两种假设的差异不能直接相加。

## 主机视频入口和板端日志校验

在独立工作树根目录运行。沿用前述 `P`、`PYTHONPATH`、`A`，`T` 是现有 NanoTrack 的成套 ONNX、RKNN 和两份清单。这里的 Debug 目标使用 x86 上的 ONNX 桥接，复用 `src/main.cpp`、异步检测线程、日志与视频写出。它只用于检查软件接口。摄像机运动补偿关闭，框和日志均按 1920×1080 源视频计，显示输出缩为 640×360。

```bash
N=rk3566/nanotrack_v3
T=/home/u20/single-object-tracking/artifacts/rk3588-debug-deploy/nanotrack
CFG=/home/u20/single-object-tracking/artifacts/pod-main-5e24d55-20261215/payload/models/detector/../../config/controller.conf
CLIP=/home/u20/single-object-tracking/data/occ_video_1/1.mp4
TAG=yolo11s_refine-640
cmake -S "$N/tools/road3_host" -B "$A/host-cli2" -DCMAKE_BUILD_TYPE=Debug -DROAD3_HOST_CLI=ON
cmake --build "$A/host-cli2" --target road3_host_cli -j2
# 每次复测选择未使用的 RUN，保留所有原始文件
for KIND in old 11s; do
  RUN="$A/cli-v17-$KIND"
  if [ "$KIND" = old ]; then
    REF="$A/staged/legacy"
    GRAPH=/home/u20/single-object-tracking/artifacts/yolov8-visdrone9/export/yolov8n-visdrone9-rkopt.onnx
    LABEL="$REF/visdrone9.txt"
  else
    REF="$A/staged/$TAG-fp16"
    GRAPH="$A/onnx/$TAG/detector.onnx"
    LABEL="$REF/road3.txt"
  fi
  mkdir "$RUN" || exit 1
  cp "$T/manifest.json" "$RUN/"
  "$P" - "$REF" "$GRAPH" "$KIND" "$RUN" <<'PY'
from pathlib import Path
import sys
from road3.replay import host_manifest
from road3.io_utils import dump
ref, graph, kind, run = sys.argv[1:]
metadata, *_ = host_manifest(Path(ref), Path(graph), kind == "old")
dump(Path(run)/"host-manifest.json", metadata)
PY
  env PYTHONPATH=/home/u20/single-object-tracking/.venvs/yolov8-visdrone/lib/python3.10/site-packages \
    PYTHONDONTWRITEBYTECODE=1 OMP_NUM_THREADS=1 OPENBLAS_NUM_THREADS=1 MKL_NUM_THREADS=1 \
    OPENCV_FOR_THREADS_NUM=1 "$A/host-cli2/road3_host_cli" \
      --model-dir "$T" --controller-config "$CFG" --detector-model "$GRAPH" \
      --detector-labels "$LABEL" --detector-manifest "$RUN/host-manifest.json" \
      --video "$CLIP" --bbox 992.448960,582.138900,36.600960,39.416760 \
      --camera-motion false --detector-class-id -1 --replay-fps 0 --output-size 640x360 \
      --output-video "$RUN/output.avi" --output-boxes "$RUN/bboxes.csv" \
      --session-metadata "$RUN/session-metadata.json" --max-frames 271 > "$RUN/run.log" 2>&1 || exit 1
  CHECK_HOST_ONNX=1 EXPECTED_RKNN_TARGET=rk3588 EXPECTED_TRACKING_SCHEMA=17 \
    bash "$N/scripts/verify_board.sh" "$RUN" "$T" 271 1920 1080 \
      "$GRAPH" "$RUN/host-manifest.json" "$LABEL" || exit 1
done
```

仅主机命令加 `CHECK_HOST_ONNX=1`。主机校验读 `export_metadata.json` 并对三份跟踪图重新计算哈希。板端需要保留原 `scripts/` 与 `tools/` 相对目录，复制 `verify_detector_manifest.py` 与 `rknn_targets.py`。板端默认拒绝 ONNX 桥接和模拟日志，使用设备真实 RKNN 文件、对应清单和标签。核对 v17 的候选来源、模板事务、阶段、显示来源、日志端口顺序、物理类型、量化元数据与字节数。只验证日志能证明的条件，例如三击窗口下三方一致可两击确认，CSV 不提供独立重建一致性的全部信息。搜索预测置信度下降与运动控制授权分开记录，短时 hold 的约束另行保留。文件通过不能替代真值回归、计时或控制验收。

浮点端口的物理类型限 FP16/FP32，可使用 NONE 或零点 0、比例 1 的 AFFINE。依据是开发板历史 `/home/u20/single-object-tracking/artifacts/board-validation/ten-car-conflict-trace-20261122/runs/conflict-trace-20261122/on-5/car_003/run.log` 的旧九类端口记录，非此次板测。对 INT8 要求有符号或无符号 8 位端口、合法零点及有限正比例。接口桩新增浮点恒等变换用例，FP 包应显示 `passed=9`，INT8 为 `passed=8`。不能据此推断该板运行时实际能打开新包。

主机复测还可沿用前述 `host-debug` 的 CMake 参数，将构建目录换成 `host-v17` 并增加 `-DCMAKE_CXX_FLAGS=-Werror=switch`。执行 `ctest --test-dir "$A/host-v17" --output-on-failure`。独立编译 `road3_engine_probe` 后按上文逐包测试。

## 分开比较初始框、类别和请求频率

为避免初始化时三个因素一起变化，增加三组主机对照。使用同一 Debug 可执行文件、实测初框、关闭相机估计和固定一帧返回。`auto-seed` 沿用实际初始化。`keep-seed` 仍用检测器确认类别，保留实测初框。`fixed-car` 用已知类别 2（旧模型的小汽车，新模型的车辆），并保留实测初框，跳过首帧检测。后两项是针对十辆已知小汽车的诊断。仅由主机回放入口在内存中设置，不写配置，不修改后续跟踪、重捕和控制判定。

```bash
cd "$W"
cmake -S rk3566/nanotrack_v3/tools/road3_host -B "$A/host-isolate" \
  -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_FLAGS=-Werror=switch
cmake --build "$A/host-isolate" --target road3_host_replay -j2
road3_isolate() {
  "$P" -u -m road3.replay --root "$R/data/occ_video_1" \
    --binary "$A/host-isolate/road3_host_replay" --tracker "$R/artifacts/rk3588-debug-deploy/nanotrack" \
    --controller "$OLD_DIR/../../config/controller.conf" --delay 1 --camera-off "$@"
}
for MODE in auto-seed keep-seed fixed-car
do
  OPT=()
  if [ "$MODE" != auto-seed ]; then OPT=(--isolate "$MODE"); fi
  REF="$A/closed-loop/$MODE-legacy-d1"
  road3_isolate "${OPT[@]}" --bundle "$A/staged/legacy" --onnx "$OLD" --out "$REF"
  for TAG in yolo11s_refine-640 yolo11s_refine-512 yolov8n_refine-640 yolo11n_refine-640
  do
    road3_isolate "${OPT[@]}" --bundle "$A/staged/$TAG-fp16" --onnx "$A/onnx/$TAG/detector.onnx" \
      --out "$A/closed-loop/$MODE-$TAG-d1" --baseline "$REF/report.json"
  done
done
```

复用既有输出时在函数中追加 `--check-only`。用 `frames.csv` 的 `detector_requested`、来源帧和用途重算异步请求，与 `HOST_END` 的提交和已交付数核对。计入最后一帧已发出而尚未返回的请求，扣掉同步初始化，每组分母均为 10×270。若板上新旧请求频率分别为 r1、r0，且 r1>0，要同时满足每次和每帧检测开销均值增幅不超过 10%，运行中单次耗时比值最多为 `min(1.10, 1.10 × r0 / r1)`。主机请求频率仅供估算。真实请求与延迟、线程忙闲、过期均有关，需用 `road3.concurrent` 在同一开发板测量。

## 人审标定后打包独立 Debug 候选

保留默认包，先完成 300 张人工标定集锁定。使用与 RKNN 同次生成的 Toolkit2 预测，按上文生成 `sim-calibration.json`。INT8 必须带同权重、同尺寸、同输入的 FP16 对照。FP16 单独标定时以 `BF` 为 candidate，不传 `--floating`。只用 calibration 计算候选和初始化阈值，frozen 仍用同一份 `--operating-point`，不得根据其结果回调阈值。

```bash
REVIEWED="$D/verified-int8-debug"
R_ARGS=(--source "$B8" --out "$REVIEWED" --review-root "$A/review-v1"
        --calibration "$D/sim-calibration.json"
        --click-probe "$A/host-class-clicks/road3_click_probe")
"$P" -m road3.stage "${R_ARGS[@]}"
"$P" -m road3.stage "${R_ARGS[@]}" --check-only
"$A/host-profile2/road3_engine_probe" "$REVIEWED/detector-manifest.json"
```

两次打包命令均复算人审记录、模型与评估报告，核对 C++ 128 像素居中点选的采用结果与候选索引，不读取冻结真值。输出的 `manifest` 哈希连同人审记录、报告和探针身份一起保存，模型与标签不变。用途仍为 `function_only_board_unverified`。`detector.conf` 留有全局默认值，Road3 的每类门槛来自清单。重捕额外门槛保持 0.25，实际搜索取候选和重捕门槛的较大值。须用连续序列检查恢复，禁止用静态点选结果授权控制。

默认 `road3.benchmark` 固定 ROI 仍只比较 0.25 的原始包。开发板验证对话可在 `road3.concurrent board` 使用单独目录及 `--candidate "$REVIEWED" --reviewed-manifest-sha256 "$REVIEWED_SHA"`，其中 `REVIEWED_SHA` 必须来自主机已复核的 `--check-only` 输出。分别记录默认与标定结果。未验证的标定包不能替换默认包。

## 训练续跑与转换重试

训练、ONNX 导出、RKNN 转换分开保留身份。训练中断时只从尚无 `completed.json`、优化器状态与逐轮记录一致的 `last.pt` 续跑。将该模型作为 `--model`，加 `--resume` 并改用新输出路径。训练参数和数据集不变。例如本次 8n 使用以下命令，后续选择与导出使用 `RUN=yolov8n_refine_r1`。

```bash
cd "$A/weights"
"$P" -u -m road3.train --data "$A/data-v2" --out "$A/runs/yolov8n_refine_r1" \
  --model "$A/runs/yolov8n_refine/weights/last.pt" --resume \
  --epochs 90 --patience 90 --lr .00035 --warmup-bias-lr 0 --batch 8
```

Toolkit 的内存模拟不能接续中断的转换。使用原 ONNX 重新转换，FP16 与 INT8 两个目录均加同一后缀。本次 11s 640 使用 `TAG=yolo11s_refine-640` 和 `NAME=$TAG-$PREC-r1`。转换命令中的 `--source` 保持不变。`--out "$A/rknn/$NAME"` 和后续 `staged`、`predictions`、`clicks`、`sensitivity`、`subgroups`、`vehicle-geometry`、`initialization`、`native-clicks`、`verified` 内的模型名均带 `-r1`。INT8 配对的 `--floating` 路径也使用 `-fp16-r1`。`road3.report` 传原 `--tag "$TAG" --precision "$PREC"` 并加 `--retry 1`，`--cache-only` 和 `--check-only` 同理。不自动查找其他轮次。训练续跑路径中的 `_r1` 与转换重试后缀 `-r1` 含义不同。

```bash
"$P" -m road3.report --root "$A" --tag "$TAG" --precision "$PREC" --retry 1 \
  --out "$A/verified/$NAME.json"
"$P" -m road3.report --root "$A" --tag "$TAG" --precision "$PREC" --retry 1 \
  --cache-only --out "$A/verified/$NAME-cache.json"
```

## 汇总同一候选的主机比较

各组先按上文章节保留原始预测、`verified` 主报告和未评分缓存、原生初始化、分类统计、车辆几何和一帧延迟相机关闭的十车回放。`road3.comparison` 单次按一个候选及一种精度重新计算主报告、原生点选、初始化、父组分类和共命中车辆统计。重读十车 `frames.csv` 哈希并逐行统计请求，核对基准、相机、延迟、提交和交付数。闭环逐像素与真值回放仍分别使用 `road3.replay --check-only` 及 `road3.live`。工具不执行设备推理，不读取人工标签，不回写训练配置。

```bash
road3_compare() {
  local tag="$1" precision="$2" retry="${3:-0}" suffix=""
  if [ "$retry" != 0 ]; then suffix="-r$retry"; fi
  local result="$A/comparison/$tag-$precision$suffix.json"
  local args=(--root "$A" --tag "$tag" --precision "$precision" --retry "$retry" --out "$result")
  if [ ! -f "$result" ]; then "$P" -m road3.comparison "${args[@]}"; fi
  "$P" -m road3.comparison "${args[@]}" --check-only
}
for TAG in yolo11s_refine-640 yolo11s_refine-512 yolo11n_refine-640 yolov8n_refine_r1-640
do
  RETRY=0
  if [ "$TAG" = yolo11s_refine-640 ]; then RETRY=1; fi
  road3_compare "$TAG" onnx || exit 1
  road3_compare "$TAG" fp16 "$RETRY" || exit 1
  road3_compare "$TAG" int8 "$RETRY" || exit 1
done
```

`unmasked` 是原像素、自动标注的同一批 480 个 ROI。`clicks.scenarios[0]` 单独看 1482 个居中重新裁剪试验。`physical` 只关心被采纳框 IoU；`semantic` 还要求类别正确；`initialization` 含退回用户框的结果。`vehicle` 采用固定轨迹可见帧，`common_hits` 只含新旧都命中的帧。`loop` 使用十车真实跟踪器动态请求，条件耗时比 `conditional_max_cost_ratio` 取决于板端新旧请求比例是否与主机一致。它不是对板端耗时的估计。

## 接受错误观测与重捕事件分开核对

`road3.disjoint` 仅对 `occ_video_1` 已保存的十车主机结果复算。使用 `v17 frames.csv` 中从零起算的 `frame_id`，校验跟踪日志、报告、视频和真值身份。完全可见且有实测真值时，用 `tracking_bbox` 判断 IoU。记录 `accepted && observation_valid` 中低于 0.45 的帧，另列 IoU 恰好为零的连续段。对这些连续段，逐帧比较同画面其他可见实测框，并仅对 `control_valid` 的控制框计算中心误差。`other_visible_iou_ge_half` 只列同帧 IoU≥0.5 的其他车辆，可能不唯一。只有现有十辆车的真值可用于交叉核对。局部遮挡不打 IoU 分，完全遮挡和出视野中被接受的观测分开计数。`disjoint_reacquired` 只计该段标为重捕的帧，不能用它替代全段检查。

```bash
road3_observations() {
  local name="$1" path="$2"
  local dst="$A/disjoint-v2/$name.json"
  local args=(--root "$A/vehicle-v1" --replay "$path" --out "$dst")
  if [ ! -f "$dst" ]; then "$P" -m road3.disjoint "${args[@]}"; fi
  "$P" -m road3.disjoint "${args[@]}" --check-only
}
road3_observations yolo11s_refine-512-fp16 "$A/rknn/yolo11s_refine-512-fp16/loop"
road3_observations auto-seed-yolo11s_refine-512-d1 "$A/closed-loop/auto-seed-yolo11s_refine-512-d1"
```

### 同一可执行文件和跟踪器运行库对照

训练环境的 ONNX Runtime 为 1.19.2，Toolkit 环境为 1.23.2。为区分这种差异与检测后端差异，在 Toolkit 环境以 `host-simulator` 同一程序执行 ONNX 检测和跟踪。沿用上文固定 1 帧返回、关闭相机运动、实测初框和基准模型。运行结束后在命令尾部加 `--check-only` 复算。

```bash
for TAG in legacy yolo11s_refine-512
do
  BUNDLE="$A/staged/legacy"
  GRAPH="$OLD"
  OPT=()
  if [ "$TAG" != legacy ]; then
    BUNDLE="$A/staged/$TAG-fp16"
    GRAPH="$A/onnx/$TAG/detector.onnx"
    OPT=(--baseline "$A/closed-loop/ort123-legacy-d1/report.json")
  fi
  PYTHONPATH="$W/rk3566/nanotrack_v3/tools" "$RK" -u -m road3.replay \
    --root "$R/data/occ_video_1" --binary "$A/host-simulator/road3_host_replay" \
    --tracker "$R/artifacts/rk3588-debug-deploy/nanotrack" --controller "$OLD_DIR/../../config/controller.conf" \
    --bundle "$BUNDLE" --onnx "$GRAPH" --delay 1 --camera-off \
    --out "$A/closed-loop/ort123-$TAG-d1" "${OPT[@]}"
done
```

回放程序不访问控制硬件。`SUSPECTED_GUARD` 中 `applied` 表示本帧使用了疑似复核且接受了跟踪观测。复核的候选数与对跟踪框的几何一致性都不能保证该框仍是原目标。

## 只交换首帧检测后端

当 ONNX 与浮点模拟的行为不一致时，`road3.crossover` 把首帧与后续的检测器分别设成 ONNX 或 Toolkit2 FP16，做四次单目标回放。必须先完成同一环境的两次普通回放，使用相同的 ONNX 图、检测清单、C++ 可执行文件、跟踪器、视频、实测初框、自动类别、固定延迟 1 帧、关闭相机运动和真值版本。四组均经相同的 C++ 模拟接口、ROI 请求和解码器。新建一次内存模拟会话，无硬件访问。`HOST_TOOLKIT` 在这里标明 C++ 进程的通信接口，实际张量来源由报告的首帧和后续两个字段组合表示。

```bash
CROSS=(--root "$R/data/occ_video_1" --trace "$A/vehicle-v1" --target car_004
       --tracker "$R/artifacts/rk3588-debug-deploy/nanotrack"
       --controller "$OLD_DIR/../../config/controller.conf"
       --binary "$A/host-simulator/road3_host_replay"
       --reference "$A/closed-loop/ort123-yolo11s_refine-512-d1"
       --onnx "$A/onnx/yolo11s_refine-512/detector.onnx"
       --bundle "$A/rknn/yolo11s_refine-512-fp16" --out "$A/crossover-2")
cross_check() {
  PYTHONPATH="$W/rk3566/nanotrack_v3/tools" OMP_NUM_THREADS=2 OPENBLAS_NUM_THREADS=1 MKL_NUM_THREADS=2 \
    "$RK" -u -m road3.crossover "${CROSS[@]}" "$@"
}
cross_check
cross_check --check-only
```

每个组合按 `首帧_后续` 命名。保留每次请求的 RGB 输入与六个输出张量的哈希。纯后端各自必须复现原始回放的跟踪框、状态、请求、控制框和标志，纯 FP16 还要求全部请求记录逐字节相同。首帧输入相同，交叉组首帧输出必须与相应纯后端相同。后续轨迹可以分开，只在输入字节相同时核对所选后端的输出。`--check-only` 仅读取记录、重新计分和检查哈希。它不重新执行推理。单目标交叉结果只用于定位差异发生阶段，不能据此推断其他视频和设备上的因果关系。

也可以独立核对指定检测请求。以下命令用 `--inspect` 重新生成这些源帧的 FP16 输出，校验原像素和输出张量哈希，按默认阈值解码并与 C++ 解码器逐框比较。保留图像原坐标系的车辆框及其与每个可见实测车辆的 IoU。此模式需要实际重新推理，使用新的输出目录。

```bash
PYTHONPATH="$W/rk3566/nanotrack_v3/tools" OMP_NUM_THREADS=2 OPENBLAS_NUM_THREADS=1 MKL_NUM_THREADS=2 \
  "$RK" -u -m road3.crossover --root "$R/data/occ_video_1" --trace "$A/vehicle-v1" --target car_004 \
  --tracker "$R/artifacts/rk3588-debug-deploy/nanotrack" --controller "$OLD_DIR/../../config/controller.conf" \
  --binary "$A/host-simulator/road3_host_replay" --onnx "$A/onnx/yolo11s_refine-512/detector.onnx" \
  --bundle "$A/rknn/yolo11s_refine-512-fp16" --probe "$A/host-debug/road3_decoder_probe" \
  --inspect 0 139 142 --out "$A/crossover-guard-r2"
```

`SUSPECTED_GUARD` 日志中的 `confidence` 对应同类候选里与来源跟踪框 IoU 最大者（`guard_best_confidence`）。解读时与复核通过数、跟踪框、实际目标真值分开。不能将此字段当成所有检测的最高分或最终身份标签。

## 量化前后逐个核对目标

`road3.quantization` 只读取原像素自动标注诊断集。先执行 `road3.evaluate --split proxy`，生成两次转换配对的 `*-plain-sim-v2.json`。前文的 `--retry 1` 用于本次 11s 640 的第二次转换。其余三个 TAG 省略 `--retry`。命令实际用到 `data-v2`、`unmasked`、两份 `rknn` 目录和 INT8 对照报告。

```bash
TAG=yolo11s_refine-640
PAIR=(--root "$A" --tag "$TAG" --retry 1 --out "$A/quantization/$TAG-int8-r1.json")
"$P" -m road3.quantization "${PAIR[@]}"
"$P" -m road3.quantization "${PAIR[@]}" --check-only
```

按同一图、同一标注索引和同一类别，分别对两个模型的 NMS 结果按分数降序一对一匹配。低分预测不能挤掉更高分的匹配。以 0.25 为界统计都命中、都漏掉、仅 FP16 命中、仅 INT8 命中，并回查两侧命中总数与原报告一致。短边不足 32、32–160、大于 160 像素分别计数。`changed` 只列两边命中不同的实例，索引从 0 开始。

对 FP16 命中而 INT8 漏检的实例，按顺序只记一种现象。先看 0.001 以上有无一对一匹配的低分同类框（另标 0.20–0.25），再看同类框是否被其他实例占用、异类框是否达分且 IoU≥0.5、同类达分框 IoU 是否在 [0.4,0.5)，其余记 `other`。这些现象可能同时出现，只描述保留的框，不能确定哪层发生量化误差。指标不会写回阈值或触发模型切换。

## 量化输入中的夜间、遮挡与尺度

```bash
COVERAGE=(--root "$A" --data /home/u20/dataset --out "$A/ptq-attributes.json")
"$P" -m road3.attributes "${COVERAGE[@]}"
"$P" -m road3.attributes "${COVERAGE[@]}" --check-only
```

先按 `road3.audit` 校验分区、训练索引和原图像素。上面的命令另行读取 `audit-v2.json` 与 `ptq-v2`，复算筛选顺序，把 1,000 张图片对应到 `data-v2/train.jsonl`。按裁后自动框短边统计所有类别，包括同图其他目标，不能与样本分层相加。属性报告独立于旧审计，不改抽样或量化结果。

- UAVDT 的 `M_attr/readme.txt` 定义前三列为白天、夜间、雾。以原始序列属性和文件路径计数，同时记录源数据自己的 train/test 归属。其它数据不按亮度推测昼夜。
- VisDrone DET 用原注释的从零起始行号，MOT 用帧与轨迹 ID 查遮挡字段。只计可回溯的主目标，每张至多一个，骑行者取车体标记。含遮挡和小目标样本不能证明各类别、尺度或环境的检测性能。

## 通用 YOLO11m 离线对照

```bash
"$P" -m road3.teacher --root "$A" --out "$A/teacher-unmasked.json"
"$P" -m road3.teacher --root "$A" --out "$A/teacher-unmasked.json" --check-only
```

用 `data-v2/report.json` 中的辅助检测器和同一份 `unmasked` 训练期诊断索引。RTX 2060，PyTorch FP16，batch 4，640 输入。不运行姿态网络。在全部 80 类上取最大分数，仅保留 person、bicycle、car、motorcycle、bus、truck，再将其依次映射到 VisDrone9 通道 0、1、2、8、7、4。按旧基线相同的关联、合框及二次 NMS 计算三类指标。两轮车没有足够人体证据时无法计为骑行者。`--check-only` 需要相同 CUDA 环境重新推理。跨后端参考不进入候选排名、标定、量化对照或部署清单。

## MOT 轨迹编号核查

VisDrone MOT 的轨迹号可以为 0。新数据集默认允许零号参与跨帧运动关联，负号仍无效。`report.json` 中的 `mot_track_zero` 记录选择。后续挖样、复核、分组诊断使用同口径，老版本报告缺字段按旧行为处理。重建本轮 `data-v1` 时使用 `--legacy-positive-tracks`。不要在同一路径混用两种数据。

以下复核在现有固定 ROI 上比较教师筛选前的原始建议框和遮罩。`mot-track-zero.json` 的 SHA-256 为 `2d71b128a9f095935c2a867235bac15c28d579c322eeb5e6bf6505da3fcf503b`。1,271 个 MOT 训练裁剪中 5 个新增骑行者，1 个仅改变遮罩。命中 2 个量化裁剪，原像素不变。188 个 MOT 诊断裁剪中 `proxy_00070` 从忽略变为一个骑行者候选。本轮未重写标签和指标。标定与冻结池中的 53 和 150 个 MOT 裁剪均未变。重新抽样可能产生其他差异。

```bash
A="$A" "$P" - <<'PY'
import os
from pathlib import Path
A = Path(os.environ["A"])
from collections import defaultdict
from road3.io_utils import digest, rows, dump
from road3.sources import frames, partition
from road3.geometry import crop_labels
from road3.report import read
from pathlib import Path
root = Path("/home/u20/dataset")
parts = partition(root)
sets = {"train": "data-v2/train", "proxy": "unmasked/proxy", "calibration": "review-v1/calibration", "frozen": "review-v1/frozen"}
ptq = {v["id"] for v in rows(A/"ptq-v2/samples.jsonl")}
summary = {}
for split,name in sets.items():
    group = split if split in ("train","proxy") else "review"
    idx=A/(name+".jsonl")
    inputs = defaultdict(list)
    for v in rows(idx):
        if v["source"] == "mot":
            inputs[v["source_image"]].append(v)
    changes = []
    seen = set()
    kwargs = (root, group, parts[group])
    legacy = frames(*kwargs, include_track_zero=False)
    current = frames(*kwargs)
    for old,new in zip(legacy,current,strict=True):
        assert old.path == new.path
        path = str(old.path)
        for row in inputs.get(path,()):
            seen.add(row['id'])
            boxes,masked = crop_labels(old.labels,old.ignored,row["roi"])
            other,ignored = crop_labels(new.labels,new.ignored,row["roi"])
            if row.get("kind") != "mined":
                assert boxes == row["boxes"] and (masked == row["masks"] or row.get('cycle'))
            if (boxes,masked) != (other,ignored):
                changes.append(dict(id=row["id"],ptq=row["id"] in ptq,new=[b for b in other if b not in boxes],
                                    removed=[b for b in boxes if b not in other],
                                    added_masks=[b for b in ignored if b not in masked],
                                    removed_masks=[b for b in masked if b not in ignored]))
    assert len(seen) == sum(map(len,inputs.values()))
    summary[split] = dict(index_sha256=digest(idx), mot_crops=len(seen), changes=changes)
    print(split,len(seen),len(changes),sum(len(v["new"]) for v in changes),flush=True)
out=A/"mot-track-zero.json"
if out.exists():assert read(out)==summary
else:dump(out,summary)
print(digest(out))
PY
```

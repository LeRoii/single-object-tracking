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

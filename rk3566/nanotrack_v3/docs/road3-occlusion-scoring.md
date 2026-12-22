# seq8–12 车辆遮挡评分与复核

这套文件用于从相同初始框重放其他跟踪器，区分完全可见时的贴框、部分遮挡时的中心误差、目标消失时的误接受和重现后的恢复。当前所有参考均待人工复核。评分可用于发现问题，不能据此宣称身份准确率、部署通过或验收通过。

## 先跑通示例

便携包在 `/home/u20/single-object-tracking/artifacts/road3-complex-20261222/score.tar.gz`。从解压后的 `score/` 目录运行，也可在原主机直接使用同名目录。Python 3.10 及以上，含标准库 sqlite3。示例无模型、原片和预览图。它使用已记录的跟踪输出，无需安装训练环境，运行时校验哈希并在系统临时目录重建评分报告。

```bash
python3 -B -S example.py
```

可追加 `base`、`queue` 或 `temporal` 只跑一个集合。各目录含两组配置、各两种检测延迟，共 236 份精简 CSV。`example/<集合>/<版本>-d<延迟>-origin.json` 记录可执行文件、配置、模型、原始跟踪输出、适配器和初始采纳信息。第 0 行为初始化，不参与统计，其中 A8 未调用，用 0 占位。其余帧的 A8 来自已保存的主机输入和配套适配器逐帧复算。这里只复算几何和事件，无法测量设备耗时。

| 集合 | 数据目录 | 片段 | 目标帧 | 去初始化 | 示例比较 |
|---|---|---:|---:|---:|---|
| base | `data/seq8_12_occlusion_v1` | 45 | 10032 | 9987 | V8.6 → V8.9 |
| queue | `data/seq11_12_queue_v1` | 9 | 1445 | 1436 | V8.8 → V8.9 |
| temporal | `data/seq8_12_occlusion_extra_v1` | 5 | 715 | 710 | V8.6 → V8.9 |

总计 12192 个目标帧，来自 5991 个不同的原片帧。3101 个原图关键帧、7895 个相同目标相同状态内的插值框、1196 个无框。按状态分为完整可见 4013、部分遮挡 6983、完全遮挡 76、出画 961、不确定 159。包含同时出现的目标和可能的同车不同段，不能按独立车辆计数。第三组和前两组的帧号不重叠，选择目标时已知其他区间的实验表现，仍使用同一批原视频。

在源码工作树中也能单独运行下面的评分命令，从 `rk3566/nanotrack_v3` 运行前设置 `export PYTHONPATH="$PWD/tools"`，将示例中的输入路径改成相应绝对路径。原始视频为 `/home/u20/sot-data/seq8.mov` 到 `seq12.mov`，4K 原始像素。使用便携包时从 `score/` 运行即可，不设置额外模块搜索路径。

## 用新算法复测

1. 导出固定输入。全量运行时省略 `--case`，部分运行时可重复指定。文件已存在会报错，以免覆盖。生成的 `clips` 仅包含原片名、哈希、尺寸、起止帧和初始框。请只把这些信息和原片交给跟踪器。不要把标注、遮挡时段、干扰物、旧跟踪输出或离线画面中的局部裁剪用作算法输入。

```bash
DATA=data/seq8_12_occlusion_v1
work=$(mktemp -d)
python3 -B -S -m road3.score_occlusion --data "$DATA" --case 12queue --plan "$work/plan.json"
```

2. 从视频首个有效解码帧记为 0，区间首尾都包含。优先顺序解码，按 `sources/*.csv` 中的 PTS 核实，勿按容器总帧数硬对齐。各片段独立初始化一次，在中途搜索、丢失时也必须留行。可在独立文件夹保存一段一份 UTF-8 CSV。下表字段名大小写固定。

| 字段 | 约定 |
|---|---|
| `frame_id` | 必填整数。`frame_base` 为 `local` 时从段内 0 开始，`absolute` 为原片从 0 计，`ui` 为桌面原片从 1 计。 |
| `accepted` | 必填 0 或 1。指接受了目标视觉观测。只有预测时填 0。 |
| `tracking_x,tracking_y,tracking_width,tracking_height` | 四列必填。原始 3840×2160 左上角和宽高，单位像素。有效框必须有限、在画面内、宽高为正。无框时四项全空。有预测可留预测框并将接受置 0。不能把显示或控制框代入。 |
| `observation_valid` | 选填。提供时仅与 `accepted` 同时为 1 才计作观测。 |
| `control_source` | 选填 `NONE`、`OBSERVATION`、`MOTION_SEARCH`。运动预测不能同时作为观测。 |
| `control_valid,reacquired,a8_available` | 三列独立选填，值为 0 或 1。恢复标志需要有效观测。A8 表示实际对外可用。缺列时对应统计为 null。 |
| `pts,timestamp_us,ui_frame,local_frame_id` | 可选原片对齐证据。出现时必须逐行等于对应源索引。不要把回放的相对模拟时钟填作源 PTS。 |

同份提交内各段的控制、预测、恢复和 A8 统计列要一致。顺序错、跳帧、重复列、空白标志、复用同一文件或填入画面外坐标会报错。以下只示意一段开头三种行的写法，评分时需覆盖所有帧。

```csv
frame_id,accepted,tracking_x,tracking_y,tracking_width,tracking_height
0,1,2800,1557,159,75
1,0,,,,
2,0,2802,1556,160,75
```

3. 登记本次实际使用的输入、程序和配置，绑定逐段 CSV 哈希。推荐把程序、模型、配置、调度延迟等纳入版本标识，并保存调用日志。下面用来自 V8.9 的一段真实输出演示，换算法时替换源文件和两个版本字段。清单里的路径相对清单自身解析。评分器验证所声明的输入和文件内容，第三方实际运行过程需另存证据。

```bash
cp example/base/v89-d2/12queue.csv "$work/"
python3 -B -S - "$work" <<'PY'
import hashlib, json, sys
from pathlib import Path
root = Path(sys.argv[1])
plan = json.loads((root/"plan.json").read_text())
source = json.loads(Path("example/base/v89-d2.json").read_text())
results = {}
for key in plan["clips"]:
    path = root/(key+".csv")
    results[key] = dict(csv=path.name, sha256=hashlib.sha256(path.read_bytes()).hexdigest())
record = dict(plan=plan, algorithm_id=source["algorithm_id"], config_id=source["config_id"],
              frame_base="local", results=results)
with (root/"submission.json").open("x") as out:
    json.dump(record, out, ensure_ascii=False, indent=2)
PY
python3 -B -S -m road3.score_occlusion --data "$DATA" --case 12queue \
  --allow-draft --submission "$work/submission.json" --report "$work/report.json"
```

4. 同一集合和片段再给一份旧提交可做逐帧配对。脚本会按同一份标注重新评分两份 CSV。以下是完整第三组对照，默认不读原片。加 `--videos /home/u20/sot-data` 会检查所有选中 MOV 的 SHA-256，相应报告中的 `video_hashes_verified` 会改变，核验时需给相同参数。

```bash
python3 -B -S -m road3.score_occlusion --data data/seq8_12_occlusion_extra_v1 \
  --allow-draft --submission example/temporal/v89-d2.json \
  --baseline example/temporal/v86-d2.json --report "$work/pair.json"
python3 -B -S -m road3.score_occlusion --data data/seq8_12_occlusion_extra_v1 \
  --allow-draft --submission example/temporal/v89-d2.json \
  --baseline example/temporal/v86-d2.json --check "$work/pair.json"
```

## 怎么读结果

- 每组去掉片段初始化帧。`summary` 和 `runs` 分别为总体和分段指标。`frames` 保留包含缺失的分母。`accepted` 是有效观测，`missing` 包含有预测但无观测的帧。`control`、`predicted`、`a8`、`reacquired` 分别为内部控制、预测、适配器可用和内部恢复，缺省不按零算。
- `visible.matches50` 是有效观测中 IoU 至少 0.5 的帧数，比例分母用全部完全可见帧。平均 IoU 仅对已接受帧计算。`partial_occlusion` 只算观测框中心与真实可见部分候选框中心距离，像素误差会受可见比例影响。不要混入全身 IoU。`full_occlusion`、`out_of_view` 分别统计误接受和控制情况。`ambiguous` 不打几何分。`nearer_neighbor` 为靠近同类干扰框的复核提示，邻车标注不完备，零次不证明身份正确。
- `runs.<片段>.events` 每次完全遮挡或出画单列。`first_visible` 含部分可见，`first_full` 只含完整可见，`internal_return` 是算法确认事件，`first_match50` 及 `first_three_match50` 只在完整可见时看几何，连续三帧记首帧。查找截止在下一次完全遮挡、出画或片段结尾。没有可核对的事件返回 null。内部恢复不能单独确认身份。
- `comparison.summary` 及 `comparison.runs` 中 `common` 表示两版都有观测，`gained`、`lost`、`missing_both` 分别对应新版新增、失去和两版均无观测。完全遮挡和出画上的新增接受代表风险。几何单列共同帧前后均值和新增、失去帧的均值。完整可见另有 `gained50` 与 `lost50`。对比时同时看覆盖和几何，避免仅通过少接受困难帧降低误差。

## 人工修订

原主机打开 `/home/u20/single-object-tracking/data/seq8_12_occlusion_v1/review.html` 查看原始裁片。启动独立桌面副本可用 `bash /home/u20/single-object-tracking/data/seq8_12_occlusion_v1/review.sh 11park 76`。其余两套使用各自目录的 `review.sh`。便携包没有预览 JPEG，重建需匹配的原片和解码环境，参见各包 README。避免人工复核时参考算法叠框。

全段逐帧确认后，用 `--projects /home/u20/single-object-tracking/data/seq8_12_review` 替代 `--allow-draft`，只选已完成的片段。每帧都应有人工修订、有效状态、身份、框类型和匹配的视频索引。未完成的项目会被拒绝。候选模式只取冻结原稿，复核模式只取项目内明确确认的框，禁止自动回退。正式修订请另存新版本，保留旧标注和初始框。程序检查结构与记录，人工判断是否正确仍需独立复核。

## 2026-12-22 主机实跑

程序基线 [V8.9](road3-rk3588-vehicle-v89.md) `fca460bd4016e76a6fc45bfba27b739e2384ffd7`。本次只有评测工具改动，未改变算法或生产默认值。`R=/home/u20/single-object-tracking`，`E=$R/artifacts/detector-road3-rk3588-20261218/road3-complex-unseen`，`X=$R/artifacts/road3-complex-20261222`。[99 项路径和哈希](road3-occlusion-scoring.sha256) 包含三套候选标注、原片、主机程序、模型、适配器、配置、输出和辅助程序。`$E/evidence.sha256` 绑定 302 项，SHA-256 为 `a91a50f3003f485488c3ab3d93f1c26535e0f2acd5dd33573e546bd46e6dcaa8`。原始回放记录在 `$E/comparison/temporal/{v86,v89}`。另外两组来自 [V8.7](road3-rk3588-vehicle-v87.md)、[V8.8](road3-rk3588-vehicle-v88.md) 与 V8.9 归档。主集比较使用各自历史程序。车队和新时段比较使用同一 V8.9 程序配不同配置。

### 五段新时段

在新增区间进行跟踪之前，已按无叠框裁片选择 198 个关键帧，在同状态内插值 514 帧，不确定 3 帧留空，固定两版和两种延迟。2026-12-22T16:50:29+08:00 生成 `$E/pre.sha256`，SHA-256 `596b74f8edb2f15a897a43b47e25e42450d24c2146f7c395ef621af9b3eb39ec`，绑定标注、配置、二进制、原图选段与环境。与原 54 段没有共同帧。实跑 `paired_temporal.py prepare` 后以 9blue 两种延迟校验 V8.6 重现，`run` 分批执行五例，`eval`、`check` 验证。完整 20 次共 2860 个目标帧，配对比较初始输入相同，全部采用检测框。主机 ONNX Runtime CPU 1.19.2，NanoTrack 与 Road3 YOLOv8n 640，关闭相机补偿。原图 PTS 用于标注对齐，跟踪时钟为每帧 33333 微秒。

| 区间，F 从 0 计 | 场景 | 延迟 1 帧，部分遮挡观测 V8.6 → V8.9 | 延迟 2 帧 |
|---|---|---:|---:|
| 8lead F1440–1548 | 天窗白车与铁塔 | 92 → 91 / 106 | 92 → 92 / 106 |
| 9cobalt F1545–1698 | 蓝色货车与铁塔 | 77 → 77 / 153 | 85 → 77 / 153 |
| 10panel F405–544 | 面包车经过多根杆、路牌 | 47 → 47 / 47 | 47 → 47 / 47 |
| 11ruby F2560–2650 | 酒红色 SUV 与铁塔 | 77 → 75 / 89 | 76 → 75 / 89 |
| 12scarlet F2495–2715 | 客车与邻车、路牌 | 148 → 207 / 220 | 148 → 203 / 220 |
| 合计 | 615 个部分遮挡帧 | 441 → 497 | 448 → 494 |

其余完整可见 92 帧全部来自 10panel，所有版本均 92 帧达到 0.5，平均 IoU 0.9144。3 个不确定帧均未接受或对外报可用，内部预测有效。新增区间没有可确认的完全遮挡或出画事件。

- 两种延迟下，部分遮挡已接受帧的平均中心误差为 8.11 → 11.77、18.36 → 8.63 像素。两版共同观测分别有 436 帧，均值为 7.95 → 8.99、9.13 → 7.84 像素。新增 61、58 帧，均值 31.58、14.57 像素，失去 5、12 帧。新增覆盖主要来自 12scarlet，在 F2657/F2661 恢复。新增客车观测 59、55 帧，平均误差 32.18、14.71 像素。
- 9cobalt F1623 开始丢失。V8.6 延迟 2 帧 F1691 进入重捕，后 8 帧中心与原车平均相距 520.24 像素。V8.9 没有接受这个错误位置，但 76 个部分遮挡帧仍无观测。11ruby 延迟 1 帧的共同观测误差从 6.10 增至 10.43，延迟 2 帧从 12.36 降至 4.73。后续若据此调参，保留本次首次结果并将这些片段明确归入开发。
- [主集](road3-rk3588-vehicle-v87.md) 两种延迟完整可见达标从 2856、2719 提高到 3129、3065，分母 3267，均未失去旧达标帧。两版都有的部分遮挡观测分别 3604、3606 帧，平均误差从 89.98、91.67 降至 14.17、13.21 像素。仍有大误差和漏跟。`$E/pairs/{base,queue,temporal}/d{1,2}.json` 有完整逐帧对照。

### 交付和核验

- `$X/score.tar.gz` SHA-256 `1164505d260a9b391f43af037aac03a84dd0f964e29ce2be7cd2b4a20aa7ceb8`，解包验证 430 项。未带模型、原片及网页预览。分别对三个包用 `--videos /home/u20/sot-data`、`--report` 和 `--check` 复算延迟 2 帧对照。对原始待复核项目使用 `--projects` 在首帧明确拒绝，未生成报告。原始三包均为候选稿，自动化测试只在临时副本操作。
- `$X/index.html` 可离线查看完整原速对比及全景。`$X/temporal/temporal-compare.mp4`、`temporal-track.mp4` 为新时段五段完整回放，保留最后的失败片段。单片和合集共 12 个 H.264 1920×1080 MP4，严格解码 2860 帧，20 个片段拼接边界逐像素一致。生成时检查源片、帧范围、延迟、记录与适配器身份，两版同一区域放大，不把候选框送入算法。暂停时固定在画面已展示帧。`$E/offline-v1.html` 为当时主页内容存档，使用时须保持与原入口相同的相对目录。
- `python3 -S "$E/validate.py" I G H old orig` 对历史 596 份 CSV 的 128428 个计分帧次逐段核对统计、事件、邻车提示、恢复和参考哈希。历史 CSV 不含 A8，通用模式报告 null。另用 `"$P" "$E/bundle.py" temporal queue base` 对 236 份实际回放逐帧执行适配器，导入精简示例并核对包含 A8 的全部统计及事件。以上有重复输入。`P=$R/.venvs/yolov8-visdrone/bin/python`。含浏览器的主机 pytest 463/463 通过。`--queue` 和 `--temporal` 可让原生 `road3.passage_annotations` 复用已准备的基础配置，与通用工具分别使用。
- 在本提交的 `rk3566/nanotrack_v3` 中执行以下归档检查。重看历史版本时用 `ROAD3_SRC` 指向本提交源码。另有 `--rerun` 可在独立目录重跑新增五段，组成命令已经分别执行，组合重跑仅做语法检查。默认 `--check` 重读本机完整归档。只有便携包时用文首的独立复算入口。

```bash
E=/home/u20/single-object-tracking/artifacts/detector-road3-rk3588-20261218/road3-complex-unseen
sha256sum --quiet -c docs/road3-occlusion-scoring.sha256
ROAD3_SRC="$(git rev-parse --show-toplevel)" bash "$E/reproduce.sh" --check
```

未做板端、实机控制或吊舱验收。所有数字均来自本地开发标注，不能作为正式精度结论。

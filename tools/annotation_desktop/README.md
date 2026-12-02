# Linux 视频标注桌面工具

在仓库主目录准备独立界面环境：

```bash
python3 -m venv .venvs/annotation-desktop
.venvs/annotation-desktop/bin/pip install -r .worktrees/desktop-annotation/tools/annotation_desktop/requirements.txt
bash .worktrees/desktop-annotation/run_annotation_desktop.sh
```

Ubuntu X11 桌面需要 `libxcb-cursor0`。可通过系统包安装：

```bash
sudo apt install libxcb-cursor0
```

如不修改系统，可将该包解压到主仓库的 `.venvs/annotation-desktop/xcb-libs`；
启动脚本会自动加入其中的库目录。本机已采用这种方式验证。
运行脚本可以直接用 `bash`，无需修改可执行权限。

神经网络预标注使用主仓库现有 `.venvs/{siamabc,fear}`、`repos/{siamabc,fear}`
及对应权重。三者必须位于主仓库。CSRT 是无需 GPU 的备用引擎。
首次使用点“新建项目”选择 SQLite 文件保存位置，再导入视频、画框并创建目标；
下次点“打开项目”选原文件，或点“打开最近项目”。主窗口标题显示当前项目的
完整路径，项目中的人工修改会即时写入 SQLite 文件。若此前只使用了“导出标注”，
得到的是含 JSONL 的标注包，应先新建项目、导入对应视频，再用“导入已有标注”加载
该包。选定人工确认的起始帧后，设置传播
终点并点击向前或向后传播。黄色框是候选，绿色框是已确认真值，蓝色框是遮挡期
辅助估计。重新传播不会覆盖已确认框；人工修正后可从修正帧重新传播。

左侧绘制类型可切换目标框、可见部分框和估计框。部分遮挡时若确认目标框，须另画
可见部分框。目标 ID 在新建目标时固定，局部目标使用 `local_part` 范围。
同类干扰物可单独画框并填写稳定 ID；连续事件在右侧记录帧区间。
底部可以播放、暂停或逐帧移动；鼠标滚轮缩放画布，按住中键拖动平移。

逐帧选择状态后确认。有完整遮挡、出画或身份不明时选择对应状态，使用“标为无可观测框”；
如需预测轨迹，可在当前帧画估计框再执行该操作。通过事件类型和时间范围记录连续事件。
已确认的遮挡期估计仍不是真值框。导出包含逐帧 JSONL、事件、元数据和哈希；
有未审核帧时元数据 `draft=true`，不授权正式评测。原视频和导入的原标注不会改写。

现有 `data/occ_video_1/ground_truth/car_002` 可以用“导入已有标注”导入。
目前仅导入包含 `frames.jsonl` 的规范化包，旧版仅有 CSV/YOLO 的目录需先转换。
建议在本机 GPU 上以同一初始化目标比较 FEAR 与人工修正成本；此视频不能证明
跨场景质量。多用户、分割掩膜辅助、事件自动边界推断为后续工作。

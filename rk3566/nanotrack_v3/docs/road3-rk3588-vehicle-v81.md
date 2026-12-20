# Road3 V8.1 异常大框、贴边残片与连续外观修正

2026-12-20，分支 `codex/detector-road3-rk3588`，基线 `7ad3dd886735693691e721096d8d082dc58cb4d2`。本报告与代码同提交。[V7、V8 交叉对照](road3-rk3588-vehicle-v8.md) · [V8.1 的 100 项路径与 SHA-256](road3-rk3588-vehicle-v81.sha256)。

**结论**　保留 V8.1 作为后续实验起点，暂不替换交付基线。seq2 的路牌干扰得到纠正，十车回放的预测跳动、弱档首帧和重捕等待有改善。seq1 短时丢失、seq3 串车、seq7 高分背景误接受和 004 出画仍是阻塞。设备重启须另查原因。

## 本次改动

三个独立选项均默认关闭，实验配置在 V8 基础上开启。原版 YOLOv8n 640 INT8、NanoTrack、分类与分档阈值保持不变。

1. `road3_vehicle_recovery_extent_guard` 在有检测支持、Recent 已通过多帧验证、运动预测可信且速度未过期、各参考框未贴边时，用恢复宽高比前的原始解码框核对运动预测。任一轴超过两倍、面积超过 2.2 倍且宽高比或其倒数相对变化超过 1.5 倍，三者同时成立才拒绝。清空候选和确认计数，等待新证据，不把异常框送入模板试用。宽高比条件来自 seq7 第 1674 帧的反例，真实重现时两轴同时约为 1.63、2.08 倍。此门只能识别特定形变，不保证目标身份。
2. `road3_vehicle_coast_blend` 在 V8 运动连续性保护内，单帧孤立外观位置仍不覆盖预测。连续两帧外观框 IoU ≥0.50 时，以 0.55 增益渐近修正跟踪与显示位置，每次修正量上限为短轴 0.35 倍，小于 0.5 px 的余量直接收敛。无证据或反向时退回预测，帧断、超时、回滚后清空。控制框、内部搜索裁片、模板和运动状态不跟随该修正。
3. `road3_vehicle_border_strip_guard` 保留冻结时长、共同上边或下边、低峰差、预测高度收缩等前置条件。解码高度低于预测 60% 且原始分数低于 0.99 时，允许与预测等宽或更宽的残片触发保护。继续收窄的 004 残片仍可能漏过，扩大拒绝范围有误伤正常出画前可见车身的风险。

## 旧视频与修正后的实测

相同原视频哈希、固定车辆初框、类别 2、关闭相机补偿。每版共 13567 帧，首帧初始化不计。搜索帧数排除短时预测接管。历史为 x86 ONNX VisDrone9 同步，另三列为 RK3588 Road3 INT8 异步。旧版提交、各视频与 CSV 哈希、帧号、首框、时钟、事件及差异区间都可在两份 `seq-comparison.json` 中核对。帧号从 0 开始。四栏页面支持选择视频与抽帧，方向键左右移动，在局部与全景视图切换。框和控制中心来自日志，均无逐帧身份真值。

|视频|历史搜索帧|V7|V8|V8.1|原始画面与逐帧记录的交叉检查|
|---|---:|---:|---:|---:|---|
|seq1|0|109|109|109|809–917 丢失，875 偏向护栏，距历史约 65 px，918 找回原白车。相比历史仍退化。|
|seq2|21|2286|2282|20|255 拒绝异常大框，256、257 等待，258 重获原车，261 提交模板，此后无中断。与历史 2642 个共同接受帧中心差均值 1.52、P95 3.56 px。|
|seq3|947|528|699|558|1017 原车在左转道蓝车后。1186、1485、1947 三次重捕均落到中间车道另一辆白车。2340 才回到原车，抽查至 2476 同车。尾段较 V8 改善，但前三段仍有身份错误。|
|seq4|0|0|0|0|全程接受，距历史中心最大 3.79 px。|
|seq5|29|29|29|29|449–477 搜索，树冠遮挡。距历史中心最大 7.40 px。|
|seq6|0|0|0|0|全程接受，距历史中心最大 5.02 px。|
|seq7|1169|1019|746|836|1674、2191 抽查均为暗红原车。树遮后 2929、3035 位置与路线相符，身份未确证。3035 灯杆穿过车身，3038 提交，3045 车离开灯杆。3050、3060、3089 框在杆上，分数仍约 0.992、0.986、0.972，3092 起搜索至结束。|

seq2 第 255 帧 V7、V8 接受约 68.55×115.69 的框，预测 50.79×50.88，Safe 复用 Recent。第 295 帧框高已约 225，中心在路面。V8.1 的 `VEHICLE_RECOVERY_EXTENT_CONFLICT` 只否决异常恢复，本次第 258 帧约 56×68，中心 (1166,585)。与历史全 2663 对中心差均值 1.54 px。此段已经用于设计门限，不能据此宣称泛化。seq3、7 的轨迹受异步返回、裁片和重捕分支影响，单轮改善不能归因到某个开关。

## 十车遮挡对照

`data/occ_video_1/1.mp4`，`full_object_estimates_v1`。可见匹配要求接受、有观测且 tracking_bbox IoU ≥0.45。部分遮挡只评有可见中心标注的 12 帧。全遮的 4 个估计中心只供辅助。两轮均无过期检测，49 个部分遮挡帧、109 个全遮帧分开统计。A 与 B 的运行条件不同，B 为同服务并行下的补充观察。

|版本|正确 / 2481|接受但未达线|全遮误接受 / 109|出画误接受 / 60|部分中心均值 px|预测段最大步长 px|进出预测最大步长 px|
|---|---:|---:|---:|---:|---:|---:|---:|
|V7 A|2431|3|0|0|6.23|43.40|34.14|
|V8 A|2445|2|1|0|6.23|6.93|41.64|
|V8.1 A|2441|2|0|2|6.23|21.35|35.25|
|V8.1 B 补测|2441|2|0|0|6.23|21.35|35.25|

- A 轮比 V7 多 10 个正确帧，003、006、010 分别增加 4、1、5，无丢失的既有正确帧。003 第 146 帧 IoU 0.606 → 0.845，006 第 214 帧 0.317 → 0.451，仅略高于 0.45 匹配线。010 等待从 8 帧降到 3 帧。两次 V8.1 都在 30 帧内找回 9/9，原有回滚仍在。
- 最大步长分别取相邻两帧都是 MOTION_SEARCH、恰一帧是 MOTION_SEARCH 的跟踪框中心距离。V8.1 A 连续预测 216 对平均 1.40 px，控制中心最大 6.91 px。两轮都有 12 帧外观渐进修正。003 第 139、145 帧及 004 第 138 帧可见但 A 轮跟踪框 IoU <0.10，处于预测。003 第 216 帧触发边界拒绝，217 帧未再误接受。
- A 轮 004 第 241、242 帧出画后仍接受，解码约 44.5×19.7、43.7×18.5，宽度低于预测 55.2，且持续收缩。243 才搜索。B 补测未复现。旧 V7 另一批回放也出现过该类失败。全遮或出画期间运动控制标志可能为真，不能充当跟踪成功率，无实际控制输出。
- A 轮 860 次检测，线程均值 / P95 为 20.004 / 20.295 ms，非初始化回调 7.560 / 8.893 ms。补测为 861 次、23.027 / 24.326 ms 和 8.742 / 10.330 ms。回调不含解码与节拍等待，检测异步重叠。不能用补测差额估算算法开销。
- 主机固定延迟 1 / 2 帧为 2433 / 2435 匹配，严格通过 8 / 9 个目标，全遮与出画误接受均为 0。对照页两轮共抽取 8 段 247 帧，七段同帧页共 412 张。两页均经过字节复算和离线 Chromium 检查。完整 CTest 34/34、pytest 347/347。

## 设备异常与证据边界

RK3588 ok3588，Linux 5.10.66 aarch64，OpenCV 4.5.1，RKNN 1.6.0，驱动 0.7.2。`/usr/lib/librknnrt.so` SHA-256 `9c5e43179e83f82b3ec1f2c2f9b520559af23ab76327aca63500db30d63d6910`。输入和环境延续 V8。V8.1 为新编译的独立离线程序。WSL `/home/wjm/road3-v81.t4SLYnm5`，工具链 GCC 10.3.0，`track.dbg` SHA-256 `f2ea584dd9badd991006659e1d774af36ce52c34b445181d1d1a9edfb795266d`，`track` 与 71 份源码清单见附件。未安装生产应用。

1. 12:59:55+08:00 在 `/tmp/road3-v8.4aXgTYmm/followup` 开始，按 `s2v81 a81 s3v81 s7v81 s1v81 s4v81 s5v81 s6v81 b81` 回放。原脚本按 PID 与启动时刻临时暂停 viewlink，退出时恢复。前八组已逐项回收并比对 stdout、stderr。13:11:09 主命令返回 0，末轮日志取回前断线。设备重启使临时目录消失，无法证明原进程持续正常。`run.log` 和 `observed.log` 本地空文件不作证据，原末轮不计分。
2. 重连后开机约一分半钟，viewlink / 看门狗 PID 从 1531 / 1532 变为 1542 / 1543。前一启动的 `/sys/fs/pstore/console-ramoops-0` 与 `dmesg-ramoops-0` 显示 uptime 5410.477 s 的内核 Oops，线程 `vpss_chn_proc0`，调用栈含 `rga_job_next → rga_job_schedule → rga_job_commit → rga_request_commit → rga_ioctl`。本机 `restart-reason.log` 与 `restart-stack.log` 保存摘要与原件哈希。异常靠近服务恢复时刻，无法据此确定根因。不得重用绑定旧 PID 的暂停脚本。
3. 13:14:58 在独立 `/tmp/road3-v81-check.XEBy9oAE` 用原二进制和输入重新获取 B 日志，保持 viewlink 运行，nice 15，未改服务与控制设置。2710 帧完整，回收哈希相符。前后现有服务均为 S、启动时刻相同，结束后 NPU 0/0/54%，已按清单清理临时副本。保留 9 组共 18987 帧，加上 V7/V8 的 37974 帧共 56961 帧。真实吊舱与控制链仍需人工验收。本实验不构成开发板原生 Debug 或生产发布证据。

## 可复算命令

在本次工作树 `rk3566/nanotrack_v3/tools` 运行。主机 CLI 以 V8 文档相同参数在 `$K/checked` 构建。WSL 在 `$K/sources.tar` 解包后按 [V8 构建命令](road3-rk3588-vehicle-v8.md) 编译，验证 `sha256sum -c SOURCES`。主机复算去掉 `--check-only` 可在新的空输出位置生成。交互页面的 SHA 与目录路径绑定。

```bash
export R=/home/u20/single-object-tracking W=/home/u20/.codex/worktrees/detector-road3-rk3588/single-object-tracking PYTHONDONTWRITEBYTECODE=1
export U="$W/rk3566/nanotrack_v3" A="$R/artifacts/detector-road3-rk3588-20261218" P="$R/.venvs/yolov8-visdrone/bin/python"
export J="$A/road3-v7-recheck" H="$A/road3-v8" S=/home/u20/sot-data
export F="$A/road3-v5" T="$R/artifacts/rk3588-debug-deploy/nanotrack" V="$R/data/occ_video_1"
export K="$A/road3-v81"
set -euo pipefail
export PYTHONPATH="$PWD" OPENBLAS_NUM_THREADS=1 MKL_NUM_THREADS=1 OMP_NUM_THREADS=1
for pair in checked:v81;do
  for delay in 1 2;do
    run="$K/${pair%:*}-d$delay"
    "$P" -m road3.vehicle_replay --root "$V" --tracker "$T" --artifacts "$A" --binary "$K/checked/road3_host_replay" --mode "${pair#*:}" --delay "$delay" --out "$run" --check-only
    "$P" -m road3.vehicle_comparison --root "$V" --vehicle "$A/vehicle-v1" --before "$J/v7-d$delay" --after "$run" --out "$run.json" --check-only
  done
done

"$P" -m road3.vehicle_seq_eval --run "$K" --videos "$S" --artifacts "$R/artifacts" --out "$K/seq-comparison.json" --v81 --check-only
"$P" -m road3.vehicle_seq_review --run "$H" --videos "$S" --artifacts "$R/artifacts" --report "$H/seq-comparison.json" --out "$K/seq-review.html" --extra-run "$K" --check-only
set -euo pipefail
export PYTHONPATH="$PWD" OPENBLAS_NUM_THREADS=1 MKL_NUM_THREADS=1 OMP_NUM_THREADS=1
score7(){
 local n="$1" log="$K/logs/$1"
 shift
 "$P" -m road3.vehicle_device_eval --stdout "$log.stdout" --stderr "$log.stderr" --root "$V" --vehicle "$A/vehicle-v1" --binary "$K/payload/track" --bundle "$K/payload/v8" --tracker "$K/payload/nano" --controller "$K/payload/v${n#?}.conf" --seeds "$K/payload/async-seeds.txt" --out "$K/$n.json" "$@"
}

for tag in a81 b81; do score7 "$tag" --check-only | cmp - "$K/$tag.summary"; done
"$P" -m road3.vehicle_device_review --run "$H" --v8 --v81-run "$K" --check-only
(cd "$K/logs" && sha256sum -c "$K/retained.sha256")
(cd "$U" && sha256sum -c docs/road3-rk3588-vehicle-v81.sha256)
```

使用 V8 文档中的 Debug 配置，构建目录为 `$H/debug`。独立回放的通用设备命令如下，仅展示已运行参数。旧设备的 `replay.sh` 与 `retry.sh` 仅存档。

```bash
set -e;cd "$U";cmake --build "$H/debug" -j3 >"$K/build-final.log" 2>&1; ctest --test-dir "$H/debug" --output-on-failure >"$K/ctest-final.log" 2>&1 || { grep "FAIL:" "$K/ctest-final.log"|head;exit 1; };tail -4 "$K/ctest-final.log"
cd "$W"
env ROAD3_BROWSER_TEST=1 PYTHONPATH=/home/u20/.local/lib/python3.10/site-packages PYTHONDONTWRITEBYTECODE=1 "$P" -m pytest -q -rs -p no:cacheprovider rk3566/nanotrack_v3/tests > "$K/pytest-retry.log" 2>&1; rc=$?;tail -10 "$K/pytest-retry.log";test "$rc" = 0
# 设备文件回放，seq7 使用大写 MOV
timeout 225 nice -n 8 taskset -c 4-7 ./track "$video" "$seeds" nano v81.conf v8/detector-rk3588-int8.rknn v8/detector-manifest.json v8/road3.txt 1 "$@"
# 补测
timeout 225 nice -n 15 taskset -c 4-7 ./track 1.mp4 async-seeds.txt nano v81.conf v8/detector-rk3588-int8.rknn v8/detector-manifest.json v8/road3.txt 1 --offline-30hz
```

下一步优先排查视频服务的 RGA 恢复路径。算法重点跟进车身与背景相对运动、遮挡前后身份复核、出画后取消观测和长时间预测权限。保持同视频对照，并用新增独立视频复验，防止反复针对单一片段调参。

# main 3eef0b5 A8 独立测试候选

已安装到 `/app/nanotrack_rk3588_main_3eef0b5_20261208`，未启动。来源和全部输入输出身份见 `deployment.json`，主机测试见 `preparation.json`。这不是生产批准或效果验收。

## 手动切换与启动

```sh
sh /app/nanotrack_rk3588_main_3eef0b5_20261208/stop-stock.sh
sh /app/nanotrack_rk3588_main_3eef0b5_20261208/start-test.sh
```

停止本候选：

```sh
sh /app/nanotrack_rk3588_main_3eef0b5_20261208/stop-test.sh
```

默认限幅关闭、相机位移开启、图像保存关闭；启动会打印日志目录。帧 CSV、stdout/stderr、debug/events.log 和输入校验均按次保存。保留原版程序和启动配置。`stop-stock.sh` 只停止原版与对应看护；重启设备仍按原开机流程运行。

## 构建复现

1. 用 `git archive --format=tar.gz 3eef0b599782bc428dc91161f470824744635f5a rk3566/nanotrack_v3` 生成源码归档，核对 preparation.json 哈希。
2. 解包到 WSL `/home/wjm/a8-main-3eef0b5-20261208/input`。从归档复制 adapters/a8/native-lib_impl.cpp 到 input 根；只把配置目录换成本候选目录，把 kFrameLog 换成 `/app/nanotrack_rk3588_4eea404_20261119/log/frames.csv`（包装器私有日志挂载目标），把 AI_READY 的 core_base=69edd22 改为 core_base=3eef0b5。最终文件哈希须匹配 deployment.json。
3. 将仓库 `docs/deployments/rk3588-a8-recognized-three-vote-20261127/diagnostic_trace.cpp` 和本目录 build-wsl.sh 复制到 input；执行 `bash build-wsl.sh`。脚本要求 sdk 子目录尚不存在，构建时锁定并检查原 A8 库，使用独立 SDK 副本和 `--no-install`，不修改原 SDK。
4. 包使用本目录启动/停止脚本和两份配置；模型、视频配置种子和包装器使用 manifest 列明的原工件并重新核对哈希。替换程序后重算脚本内程序哈希和 payload.sha256，不可沿用旧哈希。构建时间影响程序身份，复现产生新二进制时必须生成新记录。
5. 吊舱支持 `gzip -dc package.tar.gz | tar xf - -C 独立目录`，不支持 `tar xzf`。安装后校验模型和 payload，执行动态依赖检查及 `sh start-test.sh --check`。静态预检不启动程序，也不停止现有程序。

# RK3576 update.img 构建收尾：验证与交付 Spec

## 背景与当前状态
- 修复已固化进源码（对 Docker 可见的 bind mount）：
  - [remote-desktop-setup.sh](file:///home/jluo/yocto-rk3576/Android14/device/rockchip/rk3576/remote-desktop-setup.sh) 含两处修复：
    1. ADB 恢复：`setprop persist.adb.tls_server.enable 0`（在 `setprop persist.adb.tcp.port` 之前）。
    2. Netfilter 修复（第 5 节）：方案一写 `/proc/sys/net/bridge/bridge-nf-call-iptables=0`（及 ip6tables）；方案二幂等插入 `iptables -I FORWARD 1 -s 192.168.1.0/24 -d 192.168.1.0/24 -j ACCEPT`（先 `-C` 检查）+ nftables 等价规则。不碰 arptables、不碰 `192.168.0.x`、不执行 `-F/-X`。
  - 由 [init.rk3576.rc](file:///home/jluo/yocto-rk3576/Android14/device/rockchip/rk3576/init.rk3576.rc) 的 `remote-desktop-setup` 服务在 `sys.boot_completed=1` 时以 root 触发。
- 构建在 Docker 容器 `android14-build` 内 detached 运行（`-Au -J12`，`_JAVA_OPTIONS=-Xmx10g`），swap 已扩到 32GB，无 OOM。
- 截至 2026-11-21 19:52：ninja 97%（118316/121257），在 APK signapk/安装收尾；`out/.../{vendor,system,system_ext,product,super}.img` 尚未生成；`rockdev/Image-rk3576_u/update.img` 仍是 2026-11-19 的旧文件（**不可交付**）。
- 设备已恢复在线（adb 192.168.0.70:5555 可连，`adb root` 正常），但运行的是旧镜像（重启后活体修复已丢失，`bridge-nf-call-iptables` 回到 1）。

## 目标
1. 确认本次 Docker 构建成功完成（`BUILD_EXIT=0`，容器退出，`update.img` 时间戳变为 2026-11-21）。
2. 验证新 `update.img`（通过其中的 super/vendor）确实包含上述两处修复，避免交付旧镜像或漏打包的镜像。
3. 将新 `update.img` 复制到 Windows 可访问路径，并给出 RKDevTool 烧录说明。
4. 向用户汇报 Cause 2（eth1 10Mbps/Half + 零收包 + STM32 不回 ARP）属于物理/STM32 侧问题，不在 netfilter 修复范围内。

## 非目标（不做）
- 不再修改任何源码（修复已完成并经活体验证）。
- 不碰 `wlan0` / `192.168.0.x` 规则；不执行 `iptables -F/-X`。
- 不远程烧录设备（烧录由用户在 Windows 用 RKDevTool 操作）。
- 不解决 STM32/eth1 物理层问题（超出本任务范围）。

## 验收标准
- `docker logs android14-build` 末尾出现 `BUILD_EXIT=0`，且无 `Killed` / `#### failed`。
- `stat rockdev/Image-rk3576_u/update.img` 显示日期为 2026-11-21，大小合理（~2.2GB）。
- 从新 `update.img` 解出 vendor 后，`bin/remote-desktop-setup.sh` 同时存在：
  - `persist.adb.tls_server.enable 0` 行；
  - `bridge-nf-call-iptables` 写入（方案一）与 `192.168.1.0/24 ... ACCEPT`（方案二）。
- 交付路径存在可读的 `update.img`，并附 `.md5`（若生成）。

## 关键文件与路径
- 构建日志（bind mount 到宿主机）：[make.log](file:///home/jluo/yocto-rk3576/android-docker/logs/make.log)
- update.img 输出：`/home/jluo/yocto-rk3576/Android14/rockdev/Image-rk3576_u/update.img`
- super/vendor 解包校验用：`out/target/product/rk3576_u/{super,vendor}.img`
- 交付目标（Windows）：`/mnt/c/Users/lucky/Desktop/rk3576_recovery/update.img`（目录不存在则创建）
- 修复脚本：[remote-desktop-setup.sh](file:///home/jluo/yocto-rk3576/Android14/device/rockchip/rk3576/remote-desktop-setup.sh)

## 风险与回滚
- 若构建失败（`#### failed` / `Killed`）：查看 make.log 末尾定位；如是 OOM 则降 `-J` 重启（增量编译不丢进度）。
- 若 `update.img` 时间戳未更新：说明 rockdev 打包步骤未执行或失败，需重跑打包。
- 若解包校验发现缺修复：检查 `PRODUCT_COPY_FILES` 是否把脚本拷进 vendor，必要时补 device.mk 后重编（仅 vendor 镜像增量）。
- 烧录全量 update.img 可能清空 userdata；提示用户备份。

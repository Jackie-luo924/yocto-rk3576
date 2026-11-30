# RK3576 update.img 构建收尾任务清单

> 依赖：spec.md 已确认。构建在 Docker 容器 `android14-build` 内 detached 运行中。

- [ ] T1. 等待并确认构建完成
  - 轮询：`docker ps -a --filter name=android14-build`（状态）+ `docker logs android14-build | grep BUILD_EXIT`。
  - 完成信号：日志末尾 `BUILD_EXIT=0`，容器自动退出，无 `Killed` / `#### failed`。
  - 失败处理：若 `#### failed` 或 `Killed`，读 make.log 末尾定位；OOM 则降 `-J` 重启（增量不丢进度）。

- [ ] T2. 确认 update.img 已重新生成（非旧文件）
  - `stat -c '%y %s' Android14/rockdev/Image-rk3576_u/update.img` 日期须为 2026-11-21。
  - 若仍是 2026-11-19：rockdev 打包未执行，排查/重跑打包步骤。

- [ ] T3. 校验镜像内含两处修复
  - 从 `out/target/product/rk3576_u/super.img`（或 `vendor.img`）解出 vendor 分区。
  - 用 `debugfs`/`unsquashfs` 读取 `bin/remote-desktop-setup.sh`。
  - 断言同时存在：`persist.adb.tls_server.enable 0`、`bridge-nf-call-iptables` 写入、`192.168.1.0/24` ACCEPT 规则。
  - 缺失则检查 device.mk 的 PRODUCT_COPY_FILES，补后仅重编 vendor。

- [ ] T4. 交付 update.img 到 Windows 可访问路径
  - 创建 `/mnt/c/Users/lucky/Desktop/rk3576_recovery/`。
  - 复制 `update.img`（及生成的 `.md5`）到该目录。
  - 校验目标文件大小/时间戳与源一致。

- [ ] T5. 输出烧录说明与端到端验证指引
  - RKDevTool Loader 模式烧录步骤（RECOVERY 键进 Loader）。
  - 提醒全量 update.img 可能清 userdata。
  - 烧录后验证清单：adb 可连、`sysctl net.bridge.bridge-nf-call-iptables=0`、`iptables -S FORWARD` 含 ACCEPT 规则、wlan0/192.168.0.70 未断。

- [ ] T6. 汇报 Cause 2（eth1 物理/STM32 侧）
  - 说明 netfilter 修复（Cause 1）已固化且活体验证正确；但 Jetson↔STM32 双向通信仍受 eth1 10Mbps/Half + 零收包 + STM32 不回 ARP 影响，属物理/STM32 侧问题，需查线缆/连接器/STM32 供电与固件。

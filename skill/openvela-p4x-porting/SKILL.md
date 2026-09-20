---
name: openvela-p4x-porting
description: ESP32-P4 Function EV Board × openvela 移植与显示/控制台故障诊断方法论。当目标板黑屏、死机、触摸失灵、串口静默、烧录后启动异常，或需要把 openvela 适配到新 ARM/RISC-V 开发板时使用。
---

# openvela on ESP32-P4X：移植与故障诊断方法论

在 ESP32-P4 Function EV Board 上移植 openvela（NuttX）并驱动 MIPI-DSI +
GT911 + ES8311 全套外设的实战沉淀。适用于同类"新板适配 + 显示/控制台
疑难杂症"场景。

## 1. 板子异常的诊断顺序（先别改代码）

1. **确认系统活着**：boot log → 面板测试图案 → NSH 提示符，逐级缩小。
   "黑屏" ≠ 死机：先串口确认应用在跑，再查显示链路。
2. **区分真死机与控制台假死**：USB-Serial-JTAG 的 TX 环极小（本板 64B），
   TX 中断停摆后 write() 永久阻塞——任何在运行态 printf 的任务都会被
   串口"拖死"。判据：另起任务周期性 `ioctl(fd, FIONWRITE)` 读 TX 积压
   （不要用"写一条试试"），配合屏幕侧计数器，三分钟定性。
3. **永远不要在 DSI 扫描期间逐像素直写显存**：PSRAM 带宽冲突会打死面板
   （黑屏跨复位不恢复，须断电放电）。一切诊断走 LVGL 渲染通道。

## 2. 显示链路（MIPI-DSI + EK79007）

- 面板初始化 = 厂商命令表 + sleep_out(0x11) + display_on(0x29)，
  顺序：LDO(DPHY) → RST 脉冲(低 20ms/高 150ms) → DSI host → DPI 时序 →
  面板命令表 → exit sleep → video_start → display_on → 背光。
- **冷上电黑屏**：面板 VCC 与 SoC 同时上电，init 命令可能发进"还没活的
  面板"（DSI 命令 fire-and-forget，主机不知道面板没听到）。症状：日志
  全对、系统全好、屏幕黑。修复：**按复位原因门控，冷上电后 N 秒重启
  一次**（`rtc_get_reset_reason(0)`==POWER_ON 时 `up_systemreset()`）；
  纯重发初始化序列救不活（实测）。
- **运行中随机停摆**（分钟级、画面冻结、系统健在）：DSI/面板级问题，
  与刷新流量无关。缓解方向：DS 读探测（0x0A RDDST，超时=死）+
  "停流→RST→重灌 init→起流→display_on"恢复序列；根治需 JTAG/IDF 对照。
- 改版后若出现"启动即崩、PC 不在当前镜像"：**旧镜像残留 flash 页被执行，
  先 `esptool erase_flash` 再烧**（血泪教训，10 秒钟的事）。

## 3. 控制台（USB-Serial-JTAG）

- 打开串口 = DTR/RTS 脉冲 = 板子复位。抓启动日志用单连接长窗口；
  复位后等提示符，别信固定延时。二连可能不复位。
- 慢速逐字符输入会丢字；**整行一次 write() 突发**反而可靠。
- 探测串口健康用 FIONWRITE（TX 积压字节数），**别用写一条试试**——
  停摆后写会永久阻塞调用线程。

## 4. 触摸（GT911）

- INT 引脚接 GPIO21（官方 BSP 标 NC 是错的），须压低；否则芯片间歇停扫。
- 状态寄存器 0x814E 每次读完必须写 0 清除，否则 ~26 次后停报。
- 坐标验证：屏幕上画"手指位置标记"，四角实测；双轴镜像
  （CONFIG_GT911_MIRROR_X/Y）与量程归一（XMAX/YMAX）配合调。

## 5. 工程规约

- 新 app 三件套：Kconfig（依赖写 GRAPHICS_LVGL 不是 LVGL）+ Makefile
  （STACKSIZE 进 builtin 表）+ Make.defs（CONFIGURED_APPS），改完
  `make olddefconfig && make depend`。
- LVGL 的 Kconfig 生效前提：apps/graphics/lvgl/Make.defs 里
  `-include $(TOPDIR)/include/nuttx/config.h`。没有它一切 CONFIG_LV_*
  形同虚设（显示碰巧能用，因为 fbdev 路径无条件编译）。
- LVGL 运行态禁止 printf（会撞控制台停摆）；LVGL 自身日志用
  `lv_log_register_print_cb` 重定向为计数器。
- 运行态大栈任务 spawn（32KB）在本板可致整机冻结：用 2KB 栈助手任务 +
  共享变量传递请求。

## 6. 工具

`overlay/tools/p4x_flash.sh`（烧录，自动清占用）、
`overlay/tools/p4x_mon.py`（单连接长窗口抓 log，--noreset 尽量不复位，
--send 整行突发发命令）。esptool 进入过下载模式后的复位可能带来启动
怪象，先 `erase_flash` 排除。

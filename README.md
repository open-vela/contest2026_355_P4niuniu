# contest2026_355_P4niuniu —— DeskMesh 全桌互联智能调试网关（ESP32-P4 · openvela）

> 2026 首届 openvela AI 硬件开发者大赛 · 队伍 355「P4 牛牛」
> 赛道：**新硬件平台适配**（ESP32-P4 Function EV Board）+ AI 硬件产品创新
> 硬件：ESP32-P4 Function EV Board（P4 应用核 + C6 通讯核）

## 作品简介

DeskMesh 是面向电子工程师的桌面调试网关：在 ESP32-P4 Function EV Board 上
移植 openvela（NuttX 内核），实现 MIPI-DSI 1024×600 触摸屏 GUI 调试面板，
后期经板载 ESP32-C6（esp-hosted）扩展 WiFi/BLE，统一查看与控制桌面上
的调试设备（电烙铁、加热台等），终结"多屏幕、多交互逻辑"的调试桌面。

**本仓库提交的是新硬件平台适配成果**：openvela 在该板上的完整可运行适配
（显示/触摸/音频/RTC/温度/按键/USB-Serial-JTAG 控制台），以及一套在移植
实战中沉淀的**可诊断、可自愈的显示与控制台基础设施**。

## 当前能力（实测）

| 能力 | 状态 | 实测数据 |
| --- | --- | --- |
| MIPI-DSI 1024×600（EK79007） | ✅ | 上电点亮，冷启动黑屏自愈重启已实现 |
| GT911 电容触摸 | ✅ | I2C 直读 + 内核驱动双路径，映射已实机验证 |
| LVGL 9.2 图形栈 | ✅ | 触摸主界面 1.5s/拍更新，自动 restart 恢复 |
| ES8311 音频（播放/录音设备） | ✅ | 播放链路实测，/dev/pcm_in0 已注册 |
| 片内温度 / RTC / BOOT 键 | ✅ | 34.6~35.5°C 实测，走时正常 |
| 控制台可诊断性 | ✅ | FIONWRITE 心跳 + 复位原因打印，甄别"真死机/串口停摆" |
| 冷启动黑屏自愈 | ✅ | 复位原因门控，插电 ~11s 自动亮屏（详见 doc/） |
| WiFi / BLE（C6 esp-hosted） | 🚧 | M2 进行中 |

## 仓库结构

```text
overlay/                          # 作品代码（路径保持的覆盖层）
├── nuttx/boards/risc-v/esp32p4/esp32p4-function-ev-board/
│                                 #   板级适配：BSP/驱动/defconfig/ROMFS
├── nuttx/drivers/input/gt911.c|h #   GT911 触摸驱动（轮询+镜像+量程归一）
├── apps/examples/tbdemo/         #   DeskMesh 主界面应用（触摸/心跳/自愈）
├── apps/examples/tbswitch/       #   2KB 栈切换助手（防运行态大栈 spawn）
├── apps/examples/periph/         #   外设自检套件（I2C/触摸/音频/RTC/按键）
├── apps/graphics/lvgl/Make.defs  #   ★ LVGL Kconfig 可见性修复
├── tools/                        #   烧录/串口监听脚本（macOS）
└── sync.sh                       #   一键把覆盖层同步进 openvela 工作区
doc/                              # 项目报告、移植全程实录、参赛提案
skill/openvela-p4x-porting/       # 沉淀的移植调试 Skill（AI Coding 用）
logs/                             # AI Coding 日志（按组委会工具导出后提交）
```

## 运行方式

```bash
# 1) 按 openvela 官方流程拉取工程（repo init/sync，manifest 见本仓 xml）
# 2) 应用覆盖层
./overlay/sync.sh /path/to/openvela_P4X_NEW_2
# 3) 编译（ nuttx/ 内）
export CROSSDEV=riscv32-esp-elf-
export PATH="<workspace>/prebuilt/riscv32-esp-elf/bin:$PATH"
make olddefconfig && make depend && make -j8
# 4) 烧录（0x2000 起烧 nuttx.bin；ESPTOOL 带 --chip esp32p4）
esptool.py --chip esp32p4 write_flash 0x2000 nuttx/nuttx.bin
# 5) 上电即进 GUI；若冷插电黑屏，第 8 秒自动重启自愈一次后点亮
```

详细移植过程、踩坑与判读表见 [`doc/P4X_OPENVELA_PORTING_RECORD.md`](doc/P4X_OPENVELA_PORTING_RECORD.md)；
比赛视角的方案书见 [`doc/COMPETITION_PROPOSAL.md`](doc/COMPETITION_PROPOSAL.md)；
项目报告见 [`doc/P4牛牛-项目报告.docx`](doc/)。

## 已知问题（诚实声明）

1. 显示链路运行 4~8 分钟后可能随机停摆（画面冻结、系统健在）——DSI/面板
   级问题，已定位到面板供电时序层级，根治需 JTAG/IDF 对照实验（记录在案，
   含复现与排查入口）。
2. USB-Serial-JTAG 控制台 TX 停摆（TX 环 64B + IN_EMPTY 竞争）——已实现
   FIONWRITE 心跳量化与判读表，不影响产品运行。
3. WiFi/BLE（M2 esp-hosted）进行中，主界面预留 BLE/WiFi 状态位。

## AI-Native 开发

本作品代码 ~95% 由 AI 编码完成（Claude Code / ZCode），关键会话日志按
大赛要求归集于 `logs/`。AI 协作方法论沉淀为可复用 Skill：
[`skill/openvela-p4x-porting/`](skill/openvela-p4x-porting/SKILL.md)。

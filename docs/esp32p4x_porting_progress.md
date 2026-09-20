# ESP32-P4X-Function-EV-Board openvela 移植进度记录

## 项目信息

| 项目 | 内容 |
|------|------|
| 开发板 | ESP32-P4X-Function-EV-Board (Espressif) |
| SoC | ESP32-P4 (双核 RISC-V HP @ 400MHz + LP) |
| 目标系统 | openvela (基于 Apache NuttX RTOS) |
| 比赛 | 2026 首届 openvela AI 硬件开发者大赛 |
| 队伍 | contest2026_355_P4niuniu |
| GitHub | zhjlmt-mcu |

## 板级特性

| 特性 | 描述 |
|------|------|
| SoC | ESP32-P4 (双核 RISC-V HP @ 400MHz + LP) |
| 内存 | 最大 32MB PSRAM, 4MB Flash |
| 显示 | 7寸 1024x600 MIPI DSI 触摸屏 |
| 摄像头 | 2MP MIPI CSI |
| 无线 | ESP32-C6-MINI-1 (WiFi 6 + BLE 5) |
| USB | USB 2.0 HS |

## 移植目标 (L0-L5)

| 级别 | 需求 | 状态 |
|------|------|------|
| L0 | NSH 启动 (串口控制台) | ⬚ 待验证 |
| L1 | 基础外设 (GPIO, LED) | ✅ 代码完成 |
| L2 | WiFi 连接 | ⬚ 待实现 |
| L3 | 显示 (MIPI DSI) | ⬚ 待实现 |
| L4 | 摄像头 (MIPI CSI) | ⬚ 待实现 |
| L5 | ai_agent 集成 | ⬚ 待实现 |

## 已完成工作

### 1. 板级代码

| 文件 | 说明 | 状态 |
|------|------|------|
| `esp32p4x-ev-board.h` | 板级头文件，GPIO27 LED + GPIO0 按钮 | ✅ |
| `esp32p4_gpio.c` | GPIO 驱动 (输出/输入/中断) | ✅ |
| `esp32p4_userleds.c` | LED 驱动 (active-low, GPIO27) | ✅ |
| `esp32p4_bringup.c` | 外设初始化 (GPIO, LED, 按钮) | ✅ |
| `Make.defs` (vendor src) | 构建系统源文件注册 | ✅ |
| `Kconfig` | LED 配置选项 | ✅ |
| `defconfig` | 启用 GPIO, LED, GPIO_IRQ | ✅ |

### 2. 构建系统配置

| 文件 | 修改内容 |
|------|----------|
| `hal_esp32p4.mk` | HAL include 路径，基于 ESP32-S3 结构重写 |
| `vendor/scripts/Make.defs` | 添加 Toolchain.defs 引用 |
| `nuttx/src/Makefile` | 条件编译 GPIO/LED 源文件 |
| `nuttx/Kconfig` | 添加 LED 配置选项 |
| `nuttx/include/board.h` | 添加 BOARD_LED_GPIO 定义 |

### 3. HAL 适配

| 修改 | 说明 |
|------|------|
| HAL 版本 | 使用 commit `9fc713a95b1` + ESP32P4 组件 |
| 寄存器版本 | 使用 `hw_ver1` 而非 `hw_ver3` |
| irq.h | 创建 ESP32P4 专用中断定义 |
| gpio_sig_map.h | 创建 GPIO 信号映射 |
| include 路径 | 修复 SOC/HAL/ROM 头文件路径 |

### 4. 编译环境

| 组件 | 配置 |
|------|------|
| 虚拟机 | OrbStack (Ubuntu 22.04 ARM64) |
| 工具链 | RISC-V GCC 13.2.0 (xPack) |
| kconfiglib | 已安装 |
| mkdeps | 从源码编译 Linux 版本 |

## 遇到的问题

### 问题 1: HAL 版本不匹配

**现象**: `gpio_ll.h` 引用 `lp_pad_hold`、`gpio_o_hold_ctrl0` 等结构体成员，但 SOC 寄存器定义中没有。

**根因**: ESP32-P4 有两个硬件版本:
- `hw_ver1`: 有 `lp_pad_hold` 和 `gpio_o_hold_ctrl`
- `hw_ver3`: 没有这些字段 (新版本删除了)

HAL 头文件是为 `hw_ver1` 写的，但构建系统默认用 `hw_ver3`。

**解决**: 在 `hal_esp32p4.mk` 中指定 `register/hw_ver1`。

### 问题 2: macOS 编译工具链不兼容

**现象**: 预编译的 cmake、ninja、RISC-V GCC 都是 Linux 二进制，无法在 macOS 运行。

**解决**: 
- 安装 OrbStack 创建 Linux VM
- 在 VM 中安装 RISC-V GCC 13.2.0
- 从源码编译 mkdeps

### 问题 3: esp-hal-3rdparty 缺少 ESP32P4 支持

**现象**: HAL commit `9fc713a95b1` 没有 ESP32P4 组件。

**解决**: 从 `release/master.c` 分支复制 ESP32P4 组件到旧版 HAL。

## GPIO 引脚分配

| GPIO | 功能 | 方向 | 说明 |
|------|------|------|------|
| 27 | LED | 输出 | Active-low, 开漏输出 |
| 0 | BOOT 按钮 | 输入 | Active-low, 内部上拉 |
| 37 | UART0 TX | 输出 | 串口控制台 |
| 38 | UART0 RX | 输入 | 串口控制台 |

## 关键配置 (defconfig)

```
CONFIG_ARCH="risc-v"
CONFIG_ARCH_CHIP="esp32p4"
CONFIG_ARCH_BOARD="esp32p4x-ev-board"
CONFIG_ESPRESSIF_SIMPLE_BOOT=y
CONFIG_ESPRESSIF_UART0_TXPIN=37
CONFIG_ESPRESSIF_UART0_RXPIN=38
CONFIG_DEV_GPIO=y
CONFIG_ESPRESSIF_GPIO_IRQ=y
CONFIG_USERLED=y
CONFIG_USERLED_LOWER=y
CONFIG_RISCV_TOOLCHAIN_GNU_RV32=y
CONFIG_ESPRESSIF_LOG_LEVEL=3
```

## 下一步工作

1. **验证 L0**: 编译并烧录，确认 NSH 启动
2. **完善 L1**: 添加 I2C、SPI 支持
3. **实现 L2**: ESP32-C6 WiFi 协处理器
4. **实现 L3**: MIPI DSI 显示驱动
5. **实现 L4**: MIPI CSI 摄像头驱动
6. **实现 L5**: ai_agent 集成

## openvela 移植架构

openvela 采用三层架构：

| 层级 | 说明 | 代码位置 |
|------|------|----------|
| 架构层 (Architecture) | CPU 架构定义 (RISC-V, ARM 等) | `nuttx/arch/<arch_dir>` |
| 芯片层 (Chip/SoC) | 芯片特定逻辑 (中断, 时钟, GPIO 等) | `nuttx/arch/risc-v/src/esp32p4/` |
| 板级层 (Board) | 外设连接, 引脚定义, 驱动 | `vendor/espressif/boards/esp32p4/` |

### 构建产物

- `libarch.a` — 架构层静态库
- `libboards.a` — 板级驱动静态库
- `vela_nuttx.bin` / `nuttx.bin` — 最终可烧录固件

### 移植流程

1. **学习代码结构** — 熟悉 vendor 仓库结构
2. **配置 Kconfig** — 定义构建选项和模块依赖
3. **编写 Makefile** — 确保编译规则支持目标硬件
4. **完成芯片和板级代码适配** — 驱动、板级配置、硬件初始化
5. **编译测试** — 编译生成静态库和最终二进制文件

### 芯片层适配要点

| 模块 | 说明 | 状态 |
|------|------|------|
| 启动入口 | `__start` 函数，清 BSS、拷贝数据、初始化时钟 | ✅ 由 HAL 处理 |
| 串口驱动 | 低级 putc、早期串口初始化、控制台注册 | ✅ UART0 已配置 |
| 定时器 | arch_alarm 或 arch_timer 驱动模型 | ⬚ 待实现 |
| 中断系统 | irq_attach 绑定中断处理函数 | ⬚ 待实现 |
| 堆内存 | SRAM 堆初始化 | ✅ 由 HAL 处理 |
| Kconfig/Make.defs | 芯片配置和编译规则 | ✅ 已完成 |

### 板级层适配要点

| 模块 | 说明 | 状态 |
|------|------|------|
| board_early_initialize | 空闲任务前的早期硬件初始化 | ✅ 空函数 |
| board_late_initialize | Appbringup 线程中的驱动初始化 | ✅ GPIO/LED |
| board_app_initialize | nsh 任务中的文件系统初始化 | ✅ 空函数 |
| 链接脚本 | 内存区域和段定义 | ✅ 已有 |
| defconfig | 板级配置文件 | ✅ 已完成 |
| board.h | 外设驱动和板级宏定义 | ✅ 已完成 |

### 验收测试

openvela 提供 xTS 测试用例集，包括：

- **通用自测用例** (必选) — 内存、调度、GPIO、I2C/SPI、UART、RTC、看门狗等
- **分类自测用例** (可选) — WiFi、蓝牙、LCD、音频、文件系统、OTA 等

## 参考文档

- [新硬件移植赛道指南](https://github.com/open-vela/docs/blob/dev-ai-contest-2026/zh-cn/contest_2026/hardware_porting/hardware_porting_guide_index.md)
- [openvela 新平台适配指南](https://github.com/open-vela/docs/blob/dev-ai-contest-2026/zh-cn/chip_porting/porting_guide.md)
- [ESP32-P4X 官方文档](https://docs.espressif.com/esp-dev-kits/zh_CN/latest/esp32p4/esp32-p4x-function-ev-board/index.html)
- [最小 NSH 系统 defconfig 参考](https://github.com/open-vela/docs/blob/dev-ai-contest-2026/zh-cn/contest_2026/hardware_porting/defconfig_reference/minimum_nsh_baseline.md)
- [AI 驱动开发技能集](https://github.com/open-vela/docs/blob/dev-ai-contest-2026/zh-cn/contest_2026/ai_coding_skill_set.md)
- [比赛代码提交指南](https://github.com/open-vela/docs/blob/dev-ai-contest-2026/zh-cn/contest_2026/code_submission_guide.md)

## GitHub 提交记录

```
29e3a88 logs: update current session log
693e946 logs: capture AI coding sessions for ESP32-P4X porting
29ed187 Initial commit: scaffold contest repo for team P4niuniu
```

## 本地 Git 记录

```
58804dc chore: update nuttx submodule with ESP32P4 HAL changes
2b90a27 docs: add ESP32-P4X HAL issue analysis and boot process documentation
0cc922c logs: capture AI coding sessions for ESP32-P4X porting
cc83616 ESP32P4X openvela port - WIP: HAL version mismatch blocking build
```

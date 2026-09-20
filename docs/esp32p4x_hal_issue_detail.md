# [ESP32-P4X] HAL 版本不匹配导致编译失败 — 请求官方支持

## 问题概述

移植 openvela 到 ESP32-P4X-Function-EV-Board 时，`hal_esp32p4.mk` 引用的 HAL 版本与当前可用的 `esp-hal-3rdparty` 版本不兼容，导致编译失败。

## 环境信息

| 项目 | 内容 |
|------|------|
| 开发板 | ESP32-P4X-Function-EV-Board |
| openvela 分支 | `dev-ai-contest-2026` |
| 编译环境 | macOS + OrbStack VM (Ubuntu 22.04) |
| 工具链 | RISC-V GCC 13.2.0 (xPack) |
| 队伍 | contest2026_355_P4niuniu |

## 已完成的工作

### 板级代码

- ✅ `esp32p4x-ev-board.h` — 板级头文件 (GPIO27 LED, GPIO0 按钮)
- ✅ `esp32p4_gpio.c` — GPIO 驱动 (输出/输入/中断)
- ✅ `esp32p4_userleds.c` — LED 驱动 (active-low)
- ✅ `esp32p4_bringup.c` — 外设初始化
- ✅ `Make.defs` / `Kconfig` / `defconfig` — 构建系统配置

### 编译环境

- ✅ OrbStack VM 搭建
- ✅ RISC-V GCC 13.2.0 安装
- ✅ kconfiglib 安装
- ✅ mkdeps 从源码编译

## 遇到的问题

### 问题 1: HAL 版本不匹配

**现象**: `hal_esp32p4.mk` 引用的文件路径与当前 HAL 版本不一致。

**尝试的 HAL 版本**:

| 版本 | ESP32P4 支持 | 结果 |
|------|-------------|------|
| `9fc713a95b1` (默认) | ❌ 无 | 缺少 SOC 寄存器 |
| `release/master.c` | ⚠️ 部分 | 内部版本不一致 (hw_ver1 vs hw_ver3) |
| `sync/master.c` | ⚠️ 部分 | 同上 |
| `esp-idf-v542` | ✅ 完整 | 但依赖 FreeRTOS，不兼容 NuttX |

### 问题 2: SOC 寄存器定义缺失

**现象**: ESP32P4 的 SOC 寄存器文件 (如 `uart_reg.h`, `extmem_reg.h`) 在旧版 HAL 中不存在。

**已尝试的解决**:
- ✅ 从 `release/master.c` 复制 ESP32P4 SOC 文件
- ✅ 创建 `hw_ver1` 寄存器目录的 include 路径
- ✅ 创建缺失文件的符号链接

### 问题 3: HAL API 不兼容

**现象**: `uart_ll.h` 使用了 `__DECLARE_RCC_ATOMIC_ENV` 宏，`esp_lowputc.c` 使用了 `PERIPH_UART0_MODULE`，这些在当前 HAL 版本中不存在。

**根本原因**: `hal_esp32p4.mk` 是为一个特定的 HAL commit 编写的，该 commit 的 API 与当前可用的 HAL 版本不匹配。

## 具体错误信息

```
common/espressif/esp_serial.c: In function 'esp_setup':
hal/uart_ll.h:451:37: error: '__DECLARE_RCC_ATOMIC_ENV' undeclared
  451 | #define uart_ll_set_sclk(...) (void)__DECLARE_RCC_ATOMIC_ENV; ...

common/espressif/esp_lowputc.c:191:24: error: 'PERIPH_UART0_MODULE' undeclared
  191 |   periph_module_enable(PERIPH_UART0_MODULE + priv->id);
```

## 请求

1. **确认正确的 HAL 版本**: `hal_esp32p4.mk` 应该对应哪个 `esp-hal-3rdparty` commit/tag？
2. **提供预配置的 HAL**: 是否有专门为 NuttX 适配的 ESP32P4 HAL 版本？
3. **参考实现**: 是否有其他 ESP32P4 openvela 移植的成功案例可以参考？

## 附录: hal_esp32p4.mk 当前状态

```makefile
# 基于 ESP32-S3 hal.mk 结构
# HAL 版本: release/master.c (8d0a898910)
# 已添加的 include 路径:
#   - components/soc/esp32p4/register/hw_ver1
#   - components/esp_hal_gpio/include
#   - components/esp_hal_clock/include
#   - components/esp_hal_pmu/include
#   - components/esp_hal_wdt/include
#   - components/esp_hal_uart/include
#   - components/esp_hal_rtc_timer/include
#   - components/esp_hw_support/port/esp32p4/include
#   - components/esp_hw_support/ldo/include
#   - components/esp_hw_support/power_supply/include
#   - components/riscv/include
#   - components/heap/include

# 缺失的头文件已通过符号链接解决:
#   - extmem_reg.h -> cache_reg.h
#   - mmu.h -> esp32c3/include/soc/mmu.h
#   - clkout_channel.h -> soc/esp32p4/include/soc/clkout_channel.h
#   - rtc_io_periph.h -> esp_hal_gpio/include/hal/rtc_io_periph.h

# 无法解决的 API 不兼容:
#   - __DECLARE_RCC_ATOMIC_ENV (uart_ll.h)
#   - PERIPH_UART0_MODULE (esp_lowputc.c)
```

## 参考文档

- [新硬件移植赛道指南](https://github.com/open-vela/docs/blob/dev-ai-contest-2026/zh-cn/contest_2026/hardware_porting/hardware_porting_guide_index.md)
- [openvela 新平台适配指南](https://github.com/open-vela/docs/blob/dev-ai-contest-2026/zh-cn/chip_porting/porting_guide.md)
- [ESP32-P4X 官方文档](https://docs.espressif.com/esp-dev-kits/zh_CN/latest/esp32p4/esp32-p4x-function-ev-board/index.html)

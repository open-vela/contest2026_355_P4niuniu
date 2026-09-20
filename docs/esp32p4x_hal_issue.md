# [ESP32-P4X] HAL 版本不匹配导致板级移植编译失败

## 问题描述

正在将 openvela 移植到 **ESP32-P4X-Function-EV-Board**（2026 openvela AI 硬件开发者大赛）。板级代码（GPIO、LED、启动代码）已完成，但由于 `esp-hal-3rdparty` 的 **HAL 版本内部不一致**，编译失败。

## 问题详情

`hal_esp32p4.mk` 引用的 HAL 组件存在内部版本不匹配：

1. **`esp-hal-3rdparty` commit `9fc713a95b1`**（构建系统默认版本）：**完全没有 ESP32P4 支持**
2. **`release/master.c` 分支**：有 ESP32P4 支持，但 HAL 头文件引用了 SOC 寄存器定义中不存在的结构体成员：
   - `gpio_ll.h` 引用 `LP_IOMUX.lp_pad_hold` → `lp_iomux_struct.h` 中没有该字段
   - `gpio_ll.h` 引用 `HP_SYSTEM.gpio_o_hold_ctrl0` → `hp_system_struct.h` 中没有该字段
   - `uart_ll.h` 引用 `__DECLARE_RCC_ATOMIC_ENV` → 未定义
3. **`sync/master.c-nuttx-20260428` tag**：与 `release/master.c` 存在相同的内部不一致

## 错误示例

```
hal/gpio_ll.h:510:68: error: 'lp_iomux_dev_t' has no member named 'lp_pad_hold'
hal/gpio_ll.h:516:23: error: 'hp_system_dev_t' has no member named 'gpio_o_hold_ctrl0'
hal/uart_ll.h:451:37: error: '__DECLARE_RCC_ATOMIC_ENV' undeclared
```

## 已尝试的方案

1. ✅ 创建板级代码（GPIO、LED、启动、Kconfig、defconfig）
2. ✅ 搭建 OrbStack VM + RISC-V GCC 13.2.0 编译环境
3. ✅ 修复 Toolchain.defs、include 路径、mkdeps
4. ❌ `release/master.c` → 结构体成员不匹配
5. ❌ `sync/master.c-nuttx-20260428` → 同样的问题
6. ❌ esp-idf v5.4.2 → 依赖 FreeRTOS，与 NuttX 不兼容

## 问题

1. ESP32P4 NuttX 移植应该使用哪个 `esp-hal-3rdparty` commit/tag？
2. openvela 团队是否提供预编译的 `hal_esp32p4.mk`？
3. 是否应该使用其他 HAL 来源（例如专门为 NuttX 适配的 esp-idf 分支）？

## 环境

- macOS（OrbStack VM + Ubuntu 22.04）
- RISC-V GCC 13.2.0（xPack）
- openvela `dev-ai-contest-2026` 分支
- 开发板：ESP32-P4X-Function-EV-Board

## 相关文件

- `vendor/espressif/boards/esp32p4/esp32p4x-ev-board/`（板级 BSP）
- `nuttx/boards/risc-v/esp32p4/esp32p4x-ev-board/`（NuttX 板级配置）
- `nuttx/arch/risc-v/src/esp32p4/hal_esp32p4.mk`（HAL 配置）

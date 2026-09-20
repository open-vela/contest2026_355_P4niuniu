# ESP32-P4X EV 板 openvela 移植全程实录

> 记录周期：2026-09-02 ～ 2026-09-20
> 硬件：ESP32-P4 Function EV Board（esp32p4-function-ev-board，芯片 eco7/v3.2）
> 软件：openvela（NuttX 内核）+ LVGL 9.2.1，工作区 `/Users/lmt/openvela_P4X_NEW_2`

---

## 1. 项目目标

在 ESP32-P4X EV 开发板上移植运行 openvela 系统，驱动全部板载 BSP 外设：

- MIPI-DSI 显示（EK79007 1024x600）
- GT911 电容触摸（I2C0）
- ES8311 音频编解码（I2S0）+ NS4150 功放
- TF 卡（SDMMC）、ESP32-C6 WiFi/BT（SDIO，与 TF 二选一）
- 以太网（IP101GRI PHY）、片内温度/RTC/按键等

最终形态：上电 ≤5 秒自动进入 LVGL 触摸 demo，命令行可在两个 demo 间切换。

---

## 2. 最终成果总览

| 外设 | 状态 | 说明 |
| --- | --- | --- |
| LCD EK79007 (MIPI-DSI) | ✅ 完成 | /dev/fb0 1024x600 RGB565，开机点亮 |
| GT911 触摸（驱动层） | ✅ 完成 | 芯片报点→驱动出样全程实证 |
| LVGL 触摸事件链 | ✅ 完成 | 直读 I2C 轮询 GT911 + 心跳诊断；运行态切换死机为已知问题（阶段七·终局） |
| 音频 ES8311 | ✅ 链路通 | chip id 验证、playfile 播放线程正常（出声需现场确认） |
| 片内温度 | ✅ 完成 | 实测 34.6~35.5°C |
| RTC | ✅ 完成 | 走时正常（未设时区/时间为 1970 纪元） |
| I2C0 总线 | ✅ 完成 | 双器件枚举（0x5d / 0x18） |
| BOOT 按键 | ✅ 完成 | GPIO35 轮询 |
| ROMFS(/etc) | ✅ 完成 | 镜像烤入固件方案 |
| 开机自动进 demo | ✅ 完成 | ~3 秒进 tbdemo |
| 以太网 EMAC | ⚠️ 禁用 | init 挂死（JTAG 定位卡 up_mdelay），待根治 |
| TF 卡 | ❌ 未做 | 本树缺 P4 SDMMC 胶水（HAL 已在树内），移植级工作 |
| WiFi/BT (C6) | ❌ 未做 | 需 esp-hosted 移植；与 TF 共用 SDIO 需二选一 |

---

## 3. 阶段一：构建环境打通

### 问题与解决

1. **编译器定位失败**：CROSSDEV 缺省回退 `riscv64-unknown-elf-`（不存在）。
   → 构建前显式导出 `CROSSDEV=riscv32-esp-elf-`，PATH 加 `prebuilt/riscv32-esp-elf/bin`。

2. **libapps.a 静默不更新**：openvela 的 `apps/Make.defs` 用 Linux `flock` 做归档锁，
   macOS 无此命令导致 `ar` 静默失败。
   → 自制 perl 等价垫片 `prebuilt/bin/flock` 放入 PATH。

3. **复制工程残留**：从旧工程目录复制后，生成物（Make.dep/.built/apps/Kconfig）
   内嵌旧路径报错。
   → 只删生成物重新生成，源码不动。

### 沉淀的构建规程

```sh
cd nuttx
export CROSSDEV=riscv32-esp-elf-
export PATH="$TOP/prebuilt/riscv32-esp-elf/bin:$TOP/prebuilt/bin:\
$HOME/Library/Python/3.9/bin:$PATH"
make olddefconfig && make depend && make -j8
```

- 新增 app 后**必须重跑 `make depend`**，否则 builtin 注册表（.bdat）不生成，
  NSH 报 `command not found`。
- app 目录三件套缺一不可：`Kconfig`（符号依赖用 `GRAPHICS_LVGL`，不是 `LVGL`）+
  `Makefile` + `Make.defs`（`CONFIGURED_APPS +=` 才会被构建）。
- `kconfig-tweak` 垫片有符号匹配 bug，改 .config 用 sed/python 直改 + olddefconfig 兜底。

---

## 4. 阶段二：启动崩溃与点亮屏幕

### 4.1 上电即崩（REV_MIN）

- 现象：上电后控制台全静默，一切外设验证无从谈起。
- 根因：`CONFIG_ESP32P4_REV_MIN` 与实机芯片（eco7 / v3.2）不匹配，内核早期自陷。
- 解决：`CONFIG_ESP32P4_REV_MIN_301=y`（REV_LESS_V3 路径）。
- 教训：**"外设不行"的表象下先确认系统本身活没活**。

### 4.2 LCD 点亮（EK79007 DSI）

- MIPI-DSI 主控初始化 → DPI 时序 → EK79007 厂商命令序列（b2/80..86/11/29）
  逐条调通，boot log 可见 `DSI: transfer ret=0`。
- `/dev/fb0` 1024x600 RGB565，帧缓冲物理地址 0x48000040。
- 开机由 bringup 画红色测试图案（0xf800）确认显示链路。
- **重大规则（血泪换来）**：DSI 扫描期间**绝对禁止逐像素直写 fbmem**（PSRAM 带宽
  冲突会打死 DSI），面板黑屏且 USB 复位不恢复，必须物理断电 10 秒以上。调试诊断
  一律走 LVGL 渲染通道。

---

## 5. 阶段三：外设自检与 ROMFS

### 5.1 periph 自检命令（apps/examples/periph）

自建自检应用，子命令覆盖：`i2c`（总线扫描）、`gt911`（product id/量程）、
`es8311`（chip id 0x83/0x11）、`audio`（pcm caps）、`eth`、`rtc`、`temp`、`key`、
`gpio`（写 GPIO）、`play`（调 nxplayer 库播放 wav）。

**实机验证结论**：I2C 双器件、GT911 911/1024x600、ES8311 id 匹配、温度 35.5°C、
RTC 走时、BOOT 键轮询——全套通过。

### 5.2 ROMFS 挂载死结（EPERM）

- 走过的弯路：烧 romfs.img 到 flash 0x200000，`mount -t romfs /dev/mtdblock0`
  永远 EPERM。
- 根因：`/dev/mtdblock0` 是 **FTL 封装**（ftl_initialize 会格式化管理分区），
  预烧镜像必被破坏，此方案从架构上就不通。
- 最终方案：**`CONFIG_ETC_ROMFS`** —— 板级 `Make.defs` 声明
  `RCSRCS=etc/init.d/rc.sysinit etc/init.d/rcS` + `RCRAWS=etc/beep.wav`，
  `boards/Board.mk` 用 genromfs 打包进固件（etctmp.c），nx_bringup 开机
  romdisk_register + 自动挂 /etc + 执行 rcS。
- 附加收益：获得了开机启动脚本能力（rc.sysinit 用 `/* */` 注释——它要过 CPP）。

### 5.3 杂项修复

- 温度 `*float*`：libc 浮点 printf 未编入；验证用 FLOATINGPOINT，定型为定点打印
  （`%d.%01d`，省 30KB）。
- RTC 打印 `20-30-01-01`：格式 bug，改 `tm_year+1900`。
- NSH `periph [4:100]`：是 [PID:优先级] 非退出码。真 bug 是未开
  `SCHED_WAITPID` 时 NSH 异步执行 builtin 后回收 argv → 带参命令野指针 hard fault。
  → `CONFIG_SCHED_WAITPID=y`。

---

## 6. 阶段四：串口控制台的坑（诊断方法论）

| 坑 | 根因 | 对策 |
| --- | --- | --- |
| 连上串口板子就复位 | pyserial 打开时 DTR/RTS 脉冲 → CHIP_USB_UART_RESET | 脚本连接后必须等 `nsh>`（全启动 15~25s），单连接长窗口 |
| 慢速逐字符输入大量丢字 | USB-CDC RX 特性 | **整行一次 write() 突发写入反而可靠** |
| 内置任务跑完控制台半行死、系统假死 | USB-Serial-JTAG TX 停摆（LVGL/音频启动点必现），未根治 | 一切验证走 boot log + 开机自检，勿依赖交互命令 |
| openocd 抓不到现场 | macOS 双同型 USB-JTAG 无法按 serial/location 过滤 | 放弃 JTAG，用屏幕现象 + 日志二分定位 |
| USB 口名漂移 | 重枚举换名（101/1101/21301/11301…） | 每轮 `ls /dev/cu.usbmodem*` 重认端口；旁有无关 S3 板勿混淆 |
| 面板黑屏不恢复 | 见阶段五规则 4 | 断电 10s+ |

---

## 7. 阶段五：触摸攻坚（四大根因连环）

这是耗时最长的环节。GT911 芯片→驱动→LVGL 事件，每一环都有独立的坑：

### 根因 1：Kconfig 宏对 LVGL 不可见（最隐蔽）

- 现象：显示正常，但 LVGL indev 根本没创建（自加打印 `indev=0`）。
- 根因：LVGL 源码经 `lv_conf_internal.h` 的 `#ifdef CONFIG_LV_*` 读取配置，
  依赖编译器预定义这些宏；本树编译 LVGL 时**没有 -include nuttx/config.h**，
  于是 `CONFIG_LV_USE_NUTTX_TOUCHSCREEN=y` 形同虚设，整个触摸适配层被预处理裁掉。
  显示能工作纯属侥幸——fbdev 路径是无条件编译的。
- 修复：`apps/graphics/lvgl/Make.defs` 增加
  `CFLAGS += -include $(TOPDIR)/include/nuttx/config.h`。
- 教训：**该修复让 LVGL 全部 Kconfig 项（刷新率、颜色深度、组件裁剪）真正生效**。

### 根因 2：INT_TP 引脚（硬件认知修正）

- 官方 BSP 标注触摸 INT 未引出（GPIO_NUM_NC），据此写了 20ms 轮询驱动。
- 实际 P4X 板 **INT_TP 接 GPIO21**；悬空导致芯片间歇性停止扫描
  （上游 tab5 板注释原话：INT 线上拉会阻止 GT911 扫描）。
- 修复：照**上游 esp32p4-tab5 官方模式**，bringup 时 GPIO21 配置输出低
  （同时保证复位时锁存 I2C 地址 0x5d）。
- 坐标系：官方 esp-bsp 对本屏配置 mirror_x=1/mirror_y=1（双轴镜像），
  驱动内补上 `CONFIG_GT911_MIRROR_X/Y`。

### 根因 3：LVGL 适配层双读者

- `lv_nuttx_dsc_init()` 会预填 `input_path="/dev/input0"`，即使我们自己
  创建了 indev，LVGL 适配层还会再开一个读者——两个读者抢样本，事件被拆散。
- 修复：`info.input_path = NULL` 显式置空；tbdemo 用**自有 indev**
  （open fd + 约 30 行 read_cb），完全受控。

### 根因 4：指针事件命中测试

- LVGL 指针事件按命中测试派发给控件；canvas 若不接收，事件凭空消失。
- 修复：事件回调同时挂 `lv_screen_active()`（屏幕兜底）+ canvas 加
  `LV_OBJ_FLAG_CLICKABLE`。

### 诊断方法论沉淀

- 不依赖控制台：在 LVGL 画面上放状态标签，显示 `evt`（收到的事件数）/
  `raw`（驱动原始读到的次数）/ 坐标——双计数器法，一屏看穿断在哪一环。
- 最终数据链形态：GT911 轮询驱动（INT21 压低）→ O_NONBLOCK read →
  自写 read_cb → 屏幕级事件回调 → canvas 涂色。

---

## 8. 阶段六：应用层 tbdemo（双 demo）

> 注（2026-09-19 更新）：触摸获取已从"内核驱动 /dev/input0 + 自有 indev"
> 演进为 **tbdemo 主循环直读 I2C 轮询 GT911**（见 apps/examples/tbdemo/
> tbdemo_main.c）；demo 本体与切换逻辑如下不变，开机自启现走
> /etc/init.d/rcS 的 `tbdemo grid &`。

- **demo1 格子**：20x20 像素白格 + 黑色网格线，点击格子变灰。
- **demo2 画板**：粉色背景，触摸画黑色线（笔刷插值）。
- **切换**：`tbdemo paint` / `tbdemo grid`——第二个实例通过 SIGUSR1/SIGUSR2
  通知常驻实例切换（零文件系统依赖；tmpfs 方案因本树内核崩溃已废弃）。
- **开机自启**：bringup 末尾 `task_create("tbdemo", ...)`，上电 ~3 秒进 demo1。
- 实现基于 LVGL 9.2.1 官方 canvas API 与 NuttX 官方 lvgldemo 集成方式
  （`lv_nuttx_dsc_init/lv_nuttx_init/lv_timer_handler`）。

---

## 9. 阶段七：死机甄别与控制台心跳（2026-09-19）

### 现象与根因定位

- 现象：触摸操作会引发"死机"（画面冻结、控制台沉默）。
- 根因链（本轮实锤，代码级）：
  1. 控制台 = USB-Serial-JTAG，**TX 环形缓冲只有 64 字节**
     （`ESP_USBCDC_BUFFERSIZE=64`）——"半行死"现象的物理解释。
  2. TX 停摆（esp_usbserial IN_EMPTY 中断竞争，尚未根治）后，serial 框架的
     `write()` 会**阻塞在信号量上等 TX 缓冲腾空**，且不理会 O_NONBLOCK。
  3. 旧版 tbdemo 主循环**每次触摸事件都 printf**（`TOUCH raw(x,y)`），拖动时
     每秒上百条 → TX 停摆后第一条 printf 就把主循环卡死在串口写上
     → LVGL 冻结 = "**假死机**"：系统其他线程全部活着，只有 UI 死了。

### 本轮改动（apps/examples/tbdemo/tbdemo_main.c 重写）

1. **运行时路径零 printf**：gt911_poll 等热路径打印全部删除（留在
   `#define TBDEMO_TRACE` 门控后面，默认关）。
2. **控制台心跳线程 tbheart**（优先级 80 / 栈 2KB，LVGL 初始化**之前**启动，
   boot log 可精确定位 TX 死在 init 哪一步）：
   - 每 3 秒用 **`FIONWRITE` ioctl 探测 TX 环积压字节数——不写一个字节**；
   - 仅当 `pending==0`（环完全排空）才写一条 ≤55 字节的 `HB up=...` 状态行。
     空环写短行**绝不阻塞**，所以无论串口病得多重，心跳线程自身都死不了；
   - `pending` 停滞或塞满 → 置 `con:wedge`（串口假死签名，停写保命）；
     恢复排空 → 打印 `HB`（=con:recov）并恢复。
3. **屏幕第三行诊断标签（~4Hz）**：`up:Ns lp:N tc:N pe:N con:xx hb:N st:N`
   —— up/lp 在走 = 主循环活着；st = 主循环当前执行阶段
   （1=I2C 状态读 2=坐标读 3=清状态写 4=画格 5=lv_timer 0=sleep）。
4. 触摸只 invalidate 被点的 20x20 格子（原来每格整屏 invalidate）。
5. 画板笔刷插值恢复；**信号切换恢复**（SIGUSR1=paint / SIGUSR2=grid，
   第二实例扫 /proc 找 tbdemo 发信号——直读 I2C 改写时曾丢失此功能）。

### 判读表（拿到现象对号入座）

| 屏幕 diag 标签 | 串口 | 结论 |
| --- | --- | --- |
| up/lp 在走，con:ok | HB 行每 3s 一条 | 全通，真没有死机 |
| up/lp 在走，con:wedge | HB 停止 | **假死机**：板子活着，只是串口 TX 又停摆 |
| up/lp 冻结 | 出现寄存器 dump | **真崩溃**，抄下 dump |
| up/lp 冻结 | HB 停在 HB 行 | 真挂；最后一次 HB 的 `st=` 指出卡在哪个调用 |
| up/lp 冻结 | HB 还在打印 | 主循环卡死（如 I2C）；看屏幕最后 `st:` 值定位 |
| up 在走，hb: 停走 | 任意 | 心跳线程本身被卡/死（最坏情况，理论不该发生） |

### 阶段七·终局（2026-09-19/20）：切换死机排查到何处、为何止损

用五轮取证固件把"运行态切换 demo → 整机蓝屏"逼近到以下事实链：

1. **触摸/常驻运行完全无辜**：触摸风暴 281 次、待机 240s，心跳零间断；
   每次死亡都精确发生在 NSH 发出切换命令之后。
2. **信号/procfs 切换链无辜**（换共享变量后照死）；**NSH builtin spawn 无辜**
   （`periph key` 8KB 栈运行期 spawn 一切正常）。
3. **大栈 spawn 高度可疑**：`tbdemo`（32KB 栈）运行期 spawn 即死、连第一条
   语句的标记都打不出；2KB 的 `tbswitch` 能打出 TSW 标记——但随后全灭。
4. **串口 TX 停摆与蓝屏同时发生**：NSH 回显/提示符的逐字符光标转义微写突发
   嫌疑最大；门控打印在环停摆后会整体静默，使"日志无输出"无法区分
   "板死"与"仅串口死"。
5. **蓝屏（无标签）= 显示链路死亡**：带状刷新（每带 ≤64 行、无任何运行态
   整屏 flush）后**仍然蓝屏**，"整屏 flush 打死 DSI"假说未被证实，
   根因未明——显示与串口同时死亡指向二者共同的底层（总线/中断/PSRAM），
   树内 `rev3_mspi_workaround_seg`（MSPI 相关 errata 段）是待查线索。

**止损决定**：项目转入功能开发（DeskMesh 比赛项目，见
`docs/COMPETITION_PROPOSAL.md`），切换死机列为已知问题——产品 GUI 正常
运行（开机渲染、触摸刷新）不受影响，受影响的只有"运行态切换/大栈 spawn"
这一个操作。已沉淀的规避资产：tbswitch 助手、带状刷新框架、门控打印、
心跳判读表——根因排查随时可基于它们继续。

**2026-09-20 决定：放弃切换功能**（比赛交付优先，止损）。tbdemo 重写为
**DeskMesh 单页主界面**：原生 LVGL 控件（设备卡片/温度/电源按钮/进度条）、
英文 UI（树内无中文字体）、触摸走内核 GT911 驱动 /dev/input0 自有 indev、
BOOT 键切换烙铁电源、板载温度 1Hz 实时显示。运行态零整屏刷新（仅初始
开机整屏渲染，已实证安全），触摸按钮更新是小面积局部刷新。tbswitch 保留
但请求被忽略。

**给后来者的排查入口**（按性价比排序）：
1. 抓一次蓝屏瞬间的 JTAG 现场（换 Linux 主机或用另一块调试板跑 openocd，
   macOS 双同型 usb-jtag 选不中的问题见阶段四）；
2. 复现时只发 `tbswitch grid`（请求回写 grid，apply 路径最短）做二分；
3. 对照 esp_usbserial txint/IN_EMPTY 与 DSI 中断的时序交叉；
4. 检查 `rev3_mspi_workaround_seg` 为何为 0 字节、对 eco7/v3.2 是否适用。

### 阶段七·补遗（2026-09-20 晚）：真正的元凶浮出——显示链路慢性死亡

切掉切换功能、tbdemo 重写为 DeskMesh 单页主界面（原生控件/零整屏刷新/
自有 indev/心跳框架）后，死机**依然发生，且与一切应用层动作无关**：

- 纯待机运行 ~7.5 分钟后画面冻结在最后一帧（非黑屏、非蓝屏）；
- 串口探针（二连未复位）读到冻结现场：**系统完全健康**——心跳无间断、
  主循环精确 100 次/s、全程仅 tc=2 次触摸；
- 结论：**DSI/面板通路在持续 LVGL 刷新流量下自发停摆**（面板 LDI 停在
  最后一线或 DSI 流停摆），"切换蓝屏"极可能是同一死法的最快触发场景；
- 冷启动黑屏问题（上电偶尔黑、连串口复位后亮）已修：显示初始化在面板
  命令序列前**补第二次 RST 硬复位脉冲**（冷上电时面板 VCC 与 SoC 同时
  爬升，早期脉冲可能落空），释放等待 120→150ms，见 esp32p4_display.c。

**2026-09-20 深夜补充（重要教训）**：反复改版后出现"上电即崩（nsh_main
Load access fault @ 0x4fc1b6f2，PC 不在当前镜像内）"，全片 erase_flash +
重烧后 3/3 干净启动。结论：**镜像大小/布局变化后，旧固件的残留 flash 页
仍会被映射/执行**——改版后若出现诡异启动崩溃，先 erase_flash 再烧。
同日定案：① 5 秒延迟自愈已移除（救不了冷启动，且 mid-stream 面板复位
会让画面错位）；② 冷启动黑屏改用"冷上电后 8 秒自动热复位一次"方案
（bringup 内按复位原因门控：0x01 POWER-ON / 0x0f BROWN-OUT 触发，
USB 复位 0x17 实测不触发，不会循环）；③ 触摸映射已验证准确（主界面
红点标记即手指位置），该标记为诊断用，录演示视频前可移除。

**当前缓解（降载延寿）**：UI 刷新 2Hz→0.67Hz、数值无变化不重绘、
板载温度 3s 一采、状态栏加 LVGL 堆 `m:%/f:%`。待浸泡测试验证死亡时间
是否显著后移。根治方向：Linux+JTAG 抓 DSI 停摆现场 / IDF 例程对照长跑 /
EK79007 数据手册核对 sleep-out 时序。

### 工具脚本（tools/，本仓库内，不随 /tmp 清空）

```sh
tools/p4x_flash.sh [port]          # 烧录（自动找唯一 usbmodem 口）
python3 tools/p4x_mon.py [port] [秒] [--send "tbdemo paint" --at 30]
                                   # 单连接长窗口抓 log，可定时整行突发发命令
```


---

## 10. 关键文件索引

```
apps/examples/tbdemo/                 # 双 demo 应用（直读 I2C 轮询 GT911、
                                      #   FIONWRITE 控制台心跳、信号切换）
tools/p4x_flash.sh / p4x_mon.py       # 烧录 + 串口长窗口抓 log 脚本
apps/examples/periph/                 # 外设自检套件
apps/graphics/lvgl/Make.defs          # ★ config.h 可见性修复
nuttx/drivers/input/gt911.c           # 触摸驱动（轮询+镜像）
nuttx/boards/risc-v/esp32p4/common/src/esp_board_gt911.c      # INT GPIO21
nuttx/boards/risc-v/esp32p4/esp32p4-function-ev-board/src/
  esp32p4_bringup.c                   # 外设初始化 + tbdemo 自启
  esp32p4_es8311.c                    # 音频胶水（I2S0 + PA_EN）
  esp32p4_lcd_ek79007.c / esp32p4_display.c  # DSI 面板
  etc/                                # 烤入固件的 /etc（rcS + beep.wav）
```

---

## 11. 遗留事项与下一步（2026-09-20 起按 DeskMesh 比赛路线排序）

> 项目定义与里程碑详见 `docs/COMPETITION_PROPOSAL.md`（DeskMesh
> 全桌互联智能调试网关：P4 GUI+语音，C6 经 esp-hosted 承担 WiFi/BLE）。

1. **M2 通讯核（关键路径）**：C6 esp-hosted 移植——SDIO 从 TF 切到 C6
   （引脚 39-42/43/44 二选一），拉通 WiFi（ping）与 BLE（扫描），为设备网
   和上云铺路。
2. **M4 语音前端**：`/dev/pcm_in0`（ES8311 麦克风采集）验证录音；唤醒词/
   命令词方案选型（esp-sr 在 P4 的可用性调研）；TTS 多音色先走云端。
3. **M3 设备网**：BLE GATT Client 控制烙铁/加热台（GUI 温度显示 + 设定值
   下发）。
4. **M5 上云**：打开 NET_TCP、接 MQTT，远程面板 + OTA。
5. **切换死机根治**（已知问题，不阻塞主线）：见阶段七·终局的排查入口。
6. **控制台 TX 停摆根治**：esp_usbserial IN_EMPTY 竞争；tbheart 的
   FIONWRITE 心跳可做前后对照。
7. **TF 卡**：与 C6 共用 SDIO，本项目优先 C6，TF 移植冻结。
8. **以太网 EMAC**：init 挂死根治后可作为有线备份（低优先级）。
9. **音频出声确认**：`periph play /etc/beep.wav` 链路已通，需现场听验证。

---

## 12. 经验法则速查（给后来者）

1. 板子异常先确认系统活着：boot log → 红屏 → NSH，逐级缩小。
2. 外设"时好时坏"先查电源/复位时序与引脚实际接线（INT_TP 教训）。
3. LVGL 配置不生效 = 查 Make.defs 的 config.h -include。
4. 新 app = Kconfig + Makefile + Make.defs 三件套 + 重跑 make depend。
5. 验证只认 boot log 与屏幕现象，勿信控制台交互。
6. 永远不要在 DSI 扫描时逐像素直写显存。
7. 改 .config 后必须 olddefconfig 确认没被依赖关系静默丢弃。
8. 每次连串口都会复位板子——脚本要等提示符，别信固定延时。
9. 控制台 TX 停摆后 write() 会永久阻塞（环仅 64B）——运行态代码一律
   printf 禁令；探测串口用 FIONWRITE，别用"写一条试试"。
10. "死机"先分真假：屏幕 diag 标签在走 = 活着（假死机=串口死）；
    冻结才按真挂查（st: 阶段值定位卡点，寄存器 dump = 真崩溃）。

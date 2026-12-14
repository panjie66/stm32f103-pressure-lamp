# 压力感应灯带 · STM32F103C8T6 + WS2812B(144) + 薄膜压力传感器 + DFPlayer mini

![MCU](https://img.shields.io/badge/MCU-STM32F103C8T6-green)
![LED](https://img.shields.io/badge/LED-WS2812B%20x144-orange)
![IDE](https://img.shields.io/badge/IDE-Keil%20MDK%205.14%20(AC5)-blue)
![License](https://img.shields.io/badge/license-MIT-yellow)

> 薄膜压力传感器受压 → 灯带**呼吸灯（有节奏）**；
> 第二次受压 → 变**金黄 + 翠绿双流星跑马灯（长拖尾、慢速）**，同时 DFPlayer 播放音乐、**音量 30**；
> 再压一次回到呼吸灯（音乐停），两态来回切。

---

## 1. 现在是什么状态

| 项 | 状态 |
|---|---|
| Keil 工程 | `MDK\Project.uvprojx`，本机（MDK 5.14 + AC5）实测**全量重编译 0 Error 0 Warning** |
| 编译器 | ARMCC 5.05u1（AC5），工程锁定 `uAC6=0`，不要换成 AC6 |
| 器件包 | `Keil.STM32F1xx_DFP.2.4.0`（本机 `G:\keil5\ARM\PACK` 已装），Device = **STM32F103C8** |
| 产物 | 编译在 `MDK\Objects\`；仓库内另附已编译好的 **`firmware\Project.hex`** 可直接烧录 |
| 资源占用 | Flash **6260 B / 64KB（9.6%）**；RAM **10752 B / 20KB（52.5%，含 1KB 栈）** |
| 离线校验 | `_chk/verify.py` **95 项全部 PASS**（见 `_chk/verify-report.md`） |
| 上板实测 | **已通过**（2026-11-27 实测）：烧录、压力触发、呼吸灯、跑马灯、DFPlayer 放音乐（音量 30）全部正常。注意：DFPlayer 必须**独立 5V 供电并与 STM32 共地**，详见 §8 |

编译记录见 `docs/build-log.txt`；效果预览见下方 `docs/preview.png` / `preview.gif`。

![效果预览](docs/preview.png)

---

## 2. 你的需求 → 实现对照

| 需求 | 实现 |
|---|---|
| 灯带 DIN 接 PA0 | `PA0 = TIM2_CH1`，硬件 PWM + DMA 打 800kHz WS2812B 波形，144 颗刷新一帧约 4.4ms |
| DFPlayer RX 接 PA1、TX 接 PA2 | PA1 用**软件串口**发 9600-8N1 命令（PA1 在 F103C8 上没有 USART 复用，只能软串口）；PA2 配置成上拉输入备用，本工程不解析回包 |
| 压力 DO 接 PA3、AO 接 PA4 | DO = PA3 上拉输入 + 上电自动识别极性 + 5 取 3 消抖；AO = PA4 / `ADC1_IN4`，12 位采样 + 低通平滑 |
| 受压 → 呼吸灯要有节奏 | 256 点"双跳心跳"包络（咚-哒…咚-哒），**亮暗分明**（谷值约 4%、峰值 82%~100%、对比 25:1）；压力越大呼吸越快、峰值越亮（节奏已按《高山流水》调慢：周期 4.8s→2.8s） |
| 第二次受压 → 跑马灯 + 放音乐、音量 30 | **金黄 + 翠绿两颗流星**（单色，不再是彩虹），每颗 30 颗平方衰减拖尾，10 灯/秒慢速绕圈；DFPlayer 播 TF 根目录 `0001.mp3`，音量 30；曲目自然放完后 1 秒内自动重播（PA7 接 BUSY 才有）；若命令没生效最多重试 2 次就停，不会反复重启 |
| （和用户确认）第三次受压 | 回到呼吸灯、音乐停；第 4 次又跑马灯+音乐，两态来回切 |

---

## 3. 接线（详细版见 [docs/WIRING.md](docs/WIRING.md)）

| STM32F103C8T6 | 接到 | 方向 | 备注 |
|---|---|---|---|
| **PA0** | WS2812B 灯带 `DIN` | 出 | 中间串 **330Ω** |
| **PA1** | DFPlayer mini `RX` | 出 | 软件串口 9600，建议串 **1kΩ** |
| **PA2** | DFPlayer mini `TX` | 入 | 上拉输入，本工程不解析（可悬空不接，但建议接上） |
| **PA3** | 压力模块 `DO` | 入 | 3.3V 逻辑，**不要**给模块供 5V |
| **PA4** | 压力模块 `AO` | 入 | 模拟量，电压必须 ≤3.3V |
| 3.3V / GND | 压力模块 VCC / GND | — | 模块用 3.3V 供电 |
| 5V / GND | 灯带 5V / GND、DFPlayer VCC / GND | — | **所有 GND 必须共地** |
| **PA7** | DFPlayer mini `BUSY` | 入 | 播放状态输出：曲目自然放完后 1 秒内自动重播（不接则自动禁用该功能） |
| PA13 / PA14 | ST-Link `SWDIO` / `SWCLK` | — | 烧录用，另接 GND、3.3V |

> ⚠️ 144 颗 WS2812B 全白约 **8.6A**。本工程呼吸灯峰值约 4A、跑马灯约 1.5A，
> 建议 **5V / ≥5A（最好 10A）** 独立电源，灯带两端都注电，入口并 470~1000µF 电解。
> 绝对不能从 STM32 板子的 3.3V 或 ST-Link 取电。

---

## 4. 三步上手

### 4.1 打开 Keil 工程并编译

双击工程根目录的 **`open-in-keil.bat`**（或直接双击 `MDK\Project.uvprojx`），Keil 打开后：

1. `F7` 编译 → 底部出现 `0 Error(s), 0 Warning(s)`
2. 接好 ST-Link（`SWDIO→PA13`、`SWCLK→PA14`、`GND→GND`、`3.3V→3.3V`）
3. `F8` 下载 → `Programming Done` / `Verify OK`

> `F8` 报 `Target DLL has been cancelled`：ST-Link 没接 NRST 时，
> `Alt+F7 → Debug → ST-Link Debugger → Settings → Reset` 改成 **`SYSRESETREQ`**（软复位）。

**不想开 Keil 也能烧**：双击工程根目录 **`flash.bat`**（需要系统里有 `st-flash`，
可到 [stlink releases](https://github.com/stlink-org/stlink/releases) 下载并把 bin 目录加进 PATH），
它会把已编译好的 `firmware\Project.hex` 烧进去；成功标志 `Flash written and verified! jolly good!`。

### 4.2 准备 TF 卡和喇叭

- TF 卡：**FAT32**，音乐放**根目录**，命名 `0001.mp3`（曲目号 = 文件名数字）。
  想放多首就 `0001.mp3`、`0002.mp3`…（不同批次模块对循环命令支持有差异，短片段会自动重播兜底）。
- 喇叭：接 DFPlayer 的 `SPK_1` / `SPK_2`，3W 以内。
- DFPlayer 用 **5V 供电**，模块 VCC-GND 之间就近并 470µF 以上电解。

### 4.3 上电测试（按这个顺序验，每步都有明确判据）

| 步骤 | 操作 | 应该看到 |
|---|---|---|
| 1 | 只接 ST-Link，烧录 | Keil 提示 `Programming Done` / `Verify OK` |
| 2 | 上电（灯带 5V 后上更安全） | 灯带全灭，静静等 2 秒 |
| 3 | 按一下薄膜传感器（松手） | 灯带开始**暖琥珀色呼吸**：一下强拍、一下弱拍，有节奏 |
| 4 | 用力按住再松手 | 呼吸明显变快、变亮（AO 压力强度起作用） |
| 5 | 再按一次 | 变成**金黄+翠绿双流星跑马灯（长拖尾）**，同时喇叭开始放音乐（音量 30） |
| 6 | 再按一次 | 回到呼吸灯，音乐停 |
| 7 | 再按一次 | 又跑马灯 + 音乐 …… 两态来回切 |

> 上电后 2 秒内 DFPlayer 正在启动，这期间按压只会排队，不会丢；音乐最晚约 2.2s 后出声。
> DFPlayer 上电时可能自己先响 1~2 秒（模块自带的自动播放），固件初始化完成后会主动发停止命令，
> 待机状态是静音的。

---

## 5. 参数怎么改（只改 `Core\board.h`）

| 宏 | 默认 | 作用 |
|---|---|---|
| `LED_COUNT` | `144` | 灯珠数量。换灯带只改这里（`LED_MARQ_SPACING` 建议取它的一半） |
| `LED_GLOBAL_BRIGHT` | `200` | 整体亮度 0~255。电源不够大就调小 |
| `LED_BREATH_R/G/B` | `255/150/40` | 呼吸灯颜色（暖琥珀），改这里换色 |
| `LED_BREATH_SLOW_MS` / `FAST_MS` | `4800` / `2800` | 没压力 / 满压力时一次呼吸的周期（ms）。已按《高山流水》调慢，改小 = 更快 |
| `LED_BREATH_PEAK_MIN/MAX` | `210` / `255` | 呼吸峰值亮度范围。MIN 调低会更暗更柔，调高更"亮得清楚" |
| `LED_MARQ_TAIL_LEN` / `SPACING` | `30` / `72` | 拖尾长度（灯珠数）/ 两颗流星间距（建议 = 灯珠数的一半） |
| `LED_MARQ_STEP_MS` | `100` | 前进一颗灯珠的时间（ms），越大越慢（水流感） |
| `LED_MARQ_COLOR1/2` | 金黄 / 翠绿 | 两颗流星的颜色，改 RGB 即可换色 |
| `DFP_VOLUME` | `30` | 音量（模块上限就是 30） |
| `DFP_TRACK_DEFAULT` | `1` | 播放曲目号（对应 `0001.mp3`） |
| `DFP_LOOP_ALL` | `1` | 1=整卡循环播放；0=只放一首就停 |
| `DFP_BUSY_ENABLE` | `1` | 1 = 用 PA7 读 BUSY 做"放完自动重播"；不接 BUSY 线时改成 0 |
| `DFP_BOOT_MS` | `2000` | 上电后等模块启动的时间，音乐不出来可试 2500 |

想改"第几次按压进入哪个模式"，改 `App\app.c` 里的 `app_on_press()` 即可；
想改压力消抖强度/ADC 平滑，改 `Drivers\pressure.c` 顶部常量。

---

## 6. 目录结构

```
stm32f103-pressure-lamp/
├─ Core/                    系统层
│  ├─ stm32f10x.h / core_cm3.h / system_stm32f10x.c/h / startup_stm32f10x_md.s   ST 原版，勿改
│  ├─ board.h               ★ 引脚与全部可调参数的唯一定义处
│  ├─ clock.c/.h            72MHz 时钟（HSE 失效自动退 64MHz）
│  ├─ delay.c/.h            SysTick 1ms 时基
│  └─ main.c                入口
├─ Drivers/
│  ├─ ws2812.c/.h           TIM2_CH1 PWM + DMA1_CH2 打 WS2812B 波形
│  ├─ led_effect.c/.h       呼吸灯（心跳曲线表）/ 金黄+翠绿双流星跑马灯
│  ├─ softuart.c/.h         PA1 软件串口 TX，9600-8N1，DWT 计时
│  ├─ dfplayer.c/.h         DFPlayer 10 字节命令帧 + 上电静默 + 命令队列 + BUSY 自动重播
│  └─ pressure.c/.h         PA3 DO 消抖 + PA4 ADC1_IN4 压力强度
├─ App/
│  └─ app.c/.h              ★ 三态状态机（待机 / 呼吸 / 跑马+音乐）
├─ MDK/                     Keil 工程 Project.uvprojx（Objects、Listings 是本地编译产物，不入库）
├─ firmware/Project.hex     ★ 已编译好的固件（可直接烧录）
├─ docs/                    接线表、DFPlayer 协议、编译记录、效果预览图
├─ _chk/                    离线校验脚本、预览生成脚本、校验报告
├─ tools/encoding.py        UTF-8/GBK 互转（老版 Keil 显示中文注释用）
├─ open-in-keil.bat         双击打开 Keil 工程
├─ flash.bat                一键烧录 hex（需 st-flash）
├─ LICENSE                  MIT
└─ .gitignore
```

---

## 7. 实现要点（几个必须知道的设计取舍）

1. **WS2812 用硬件 PWM + DMA，不 bit-bang**：`TIM2_CH1` 出 800kHz，`DMA1_Channel2`（TIM2_UP 固定映射）
   逐位喂 `CCR1`。`T0H/T1H` 由 `clock_tim2_hz()` 运行期推导，72MHz（`T0H=375ns/T1H=792ns`）
   和 HSE 失效降级的 64MHz（`375/797ns`）都在 WS2812B 容差内。整帧 DMA 搬运不占 CPU、不怕中断。
2. **PA1 为什么是软件串口**：F103C8 的 `USART2_TX` 固定在 PA2、`USART2_RX` 固定在 PA3，
   重映射在 PD5/PD6（LQFP48 封装没有），PA1 没有任何 USART 复用功能。
   DFPlayer 只需要"收命令"，所以用 GPIO 逐位发送 + DWT 周期计数器计时：
   72MHz 下一位 7500 周期 = 104.167µs，误差 **0.000%**；发送 10 字节帧期间关中断（约 10.4ms）。
3. **跑马灯 = 两颗流星 + 长拖尾**：一颗金黄、一颗翠绿，相距 72 颗（半条灯带），各自带 30 颗平方衰减拖尾，
   每 100ms 才前进一颗灯珠（约 10 灯/秒，慢速水流感）。拖尾方向在亮头后面，绕圈跑；
   两颗流星不重叠，任意时刻亮灯数恒为 60 颗（校验脚本逐相位验证过）。
4. **压力 DO 极性自适应**：不同压力模块受压输出可能是高也可能低，固件上电先采 20 次判断
   "无压力电平"，之后 `受压 = 电平 != 空闲电平`，再做 5 取 3 消抖（约 50ms）；
   吸附/长按只算一次，松手再按才算下一次。
5. **音乐不会和主循环打架**：DFPlayer 上电 2s 内命令只进 4 深队列不发；初始化完成后自动
   "选 TF 卡 → 音量 30 → 整卡循环 → 停止（待机静音）"，之后每 60ms 最多发一帧，发送后不同步等回包，
   任何异常输入都不会卡死。点播后若曲目自然放完（BUSY 回到空闲电平），1 秒内自动重发
   "音量+播放"把它重新拉起；只在"确实播出来过"之后才重播，命令没生效最多重试 2 次就放弃，
   避免反复重启把音乐弄成"一闪一闪"。BUSY 无效时会自动禁用这套逻辑。

---

## 8. 排查手册

| 现象 | 先查这些 |
|---|---|
| 灯带乱闪 / 颜色错 / 不亮 | ① 所有 GND 是否共地；② 灯带 5V 电源是否够（144 颗要 ≥5A）；③ PA0→DIN 是否串了 330Ω；④ 3.3V 数据高电平对 WS2812B 的 VIH(≈3.5V) 偏低：可给灯带供 4.5V（串 1N4148），或加 74AHCT125/74HCT245 抬高 |
| 灯带只亮一部分 / 最后一颗之后乱闪 | `LED_COUNT` 与实际灯珠数不一致，改 `board.h` |
| 按压没反应 | 用万用表量模块 `DO` 在受压/不受压时的电压变化；转模块上的电位器让"不受压时 DO 稳定在一种电平"；确认模块是 3.3V 供电 |
| 按压有反应但呼吸灯不"跟着压力变" | 量 `AO` 受压时电压是否有明显变化（应该在 0~3.3V 之间变化）；电位器调得太偏会导致 AO 变化很小 |
| 音乐放不了 / 只有时响一下 | ① **DFPlayer 必须独立 5V 供电**：如果 STM32 板只由 ST-Link 的 3.3V 线供电，板上"5V 引脚"是**没电的**，模块会靠 PA1/PA2 串口线漏电半工作（表现为偶尔回一帧、放不出声）；② **DFPlayer 的 GND 必须和 STM32 板 GND 连在一起**（少了这根线串口一定不通，实测踩过）；③ PA1→模块 RX、PA2←模块 TX 方向别接反；④ TF 卡 FAT32、音乐在根目录且命名 `0001.mp3`；⑤ 喇叭接 `SPK_1/SPK_2`；⑥ 等 2.2s |
| 音乐放一首就停 | 固件会在曲目自然放完后 1 秒内自动重播（需 PA7 接模块 BUSY；没接自动禁用）。若听到"每 10 秒断一下"说明 `0001.mp3` 只有约 10 秒，换完整曲目即可 |
| 音乐/指示灯一闪一闪 | 早期版本重播间隔太短会反复重启；现在只在自然放完后重播、最多重试 2 次。若仍异常，检查 DFPlayer 的 5V 供电和共地是否稳（供电不足时模块会反复复位） |
| 音乐有但音量小 | `DFP_VOLUME` 已是 30（上限）。DFPlayer 输出功率有限，换 3W 以内、阻抗匹配的喇叭 |
| Keil 下载报 `No Cortex-M Device found` | ST-Link 四根线/供电/驱动；换根 USB 线 |
| Keil 下载报 `Target DLL has been cancelled` | ST-Link 没接 NRST → Debug 设置里 Reset 选 `SYSRESETREQ` |
| 编译报找不到 `stm32f10x.h` | 器件包 `Keil.STM32F1xx_DFP 2.4.0` 没装；本机已装，换电脑时需在 Keil Pack Installer 里装 |
| 打开工程 target 变成 `ARMCM3` | 没装 STM32F1 器件包，uVision 把 target 改掉了；装包后在 `Options → Device` 重新选 `STM32F103C8` |

---

## 9. 离线校验与产物

```powershell
# 用带 Pillow 的 Python 跑时序/协议/状态机校验（不需要硬件）
python _chk/verify.py          # 95 项全 PASS，报告写到 _chk/verify-report.md
# 重新生成效果预览图
python _chk/make_preview.py    # 生成 docs/preview.png / preview.gif
```

- 编译记录：`docs/build-log.txt`（`Code=5696 RO-data=564 RW-data=104 ZI-data=10648`，0 Error 0 Warning）
- 固件：`firmware/Project.hex`（6364 字节；向量表 `SP=0x20002A00`、`Reset=0x08000189`，校验在 0x08000000）
- Keil 里生成的 hex 在 `MDK/Objects/Project.hex`（不入库）
- DFPlayer 协议速查（含本工程实际发送的十六进制帧）：[docs/DFPLAYER.md](docs/DFPLAYER.md)
- 接线细节：[docs/WIRING.md](docs/WIRING.md)

---

## 10. 想继续扩展时看这里

- **加"跟随音乐节拍"**：DFPlayer 的 `BUSY` 脚或 `DAC` 输出接 ADC/比较器，可做真实节拍同步；
  当前呼吸节奏是"压力驱动的心跳节奏"，不需要音频分析。
- **加多首/指定曲目**：改 `app.c` 里 `dfp_play_track(DFP_TRACK_DEFAULT)` 的曲目号，
  或按一下换下一首（`dfplayer.c` 里补 `0x01` 下一曲命令，协议表已列在 `docs/DFPLAYER.md`）。
- **加串口调试**：PA2 目前只做上拉输入，可以补一个"软串口接收"解析 DFPlayer 的 `0x3D`(播放完)/
  `0x40`(错误) 回包，把播放状态做进状态机。

---

## 11. 仓库说明

- **源码编码**：仓库内统一 **UTF-8**（GitHub 上中文注释正常显示）。
  Keil 5.14 默认按 ANSI 打开，中文注释可能乱码但**不影响编译**；想让它显示正常，在仓库根目录执行：

  ```bash
  python tools/encoding.py gbk    # 转成 GBK 给 Keil 显示
  python tools/encoding.py utf8   # 提交前转回 UTF-8
  ```

- **构建产物不入库**：`MDK/Objects/`、`MDK/Listings/` 已被 `.gitignore` 忽略；随仓库提供的
  已编译固件是 `firmware/Project.hex`（与 `docs/build-log.txt` 中那次构建一致）。

- **硬件限制说明**：DFPlayer mini 必须**独立 5V 供电并与 STM32 共地**，否则会出现"没声音/串口时灵时不灵"
  （这是本项目实测踩过最大的坑，详见 §8 排查手册）。

- **已知现象**：如果 TF 卡里的 `0001.mp3` 只有约 10 秒，会听到"放 10 秒 → 停约 1 秒 → 继续"，
  这是模块放完短文件后由固件自动重播（间隔 1 秒）；换成完整曲目即可无缝。

## License

[MIT](LICENSE) © 2026 __AUTHOR__

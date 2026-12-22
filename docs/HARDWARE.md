# 硬件与接线

## TM2872 模块与 S3203B 控制器

| 项目 | 记录 |
| --- | --- |
| 模块丝印 | Synaptics TM2872 |
| 模块标签 | TM-02872-001 |
| 照片中 PCB 标识 | 920-002556-01RevA |
| 控制器厂商 | Synaptics Incorporated |
| 控制器型号 / 封装 | S3203B / QFN-48，按项目作者提供的信息记录 |
| 运行时识别 | 0x2C，HID-RMI4，s3203_ver5，4029 × 2173 |

本项目连接完整触摸板模块；QFN-48 封装信息用于器件识别，控制器 48 引脚功能表需以厂家资料核对。

![触摸板背面](images/tm2872-back.png)

![控制器与模块标签](images/s3203b-closeup.png)

## 触摸板接口

| 自定义 J_TP 针号 | 信号 | 主控连接 | 模块端 |
| --- | --- | --- | --- |
| 1 | GND | GND | 待确认（不是T20） |
| 2 | 3V3 | 3.3V | T20（用户更正） |
| 3 | SDA | GPIO4 | T9 |
| 4 | SCL | GPIO5 | T10 |
| 5 | INT_N | GPIO6，输入预留 | T11，INT/ATTN |

此 5P 接口属于主板设计定义，不能按针号直接套到原厂 FPC。照片中的 FPC-6P 1.0mm 转接板需核对连接器触点面、排线同面/异面与每根导通关系。

- I²C0 首选 400kHz；仅在协议初始化失败时尝试 100kHz，运行中出错后进入重连流程。
- SDA/SCL 可预留各 4.7kΩ 上拉到 3.3V；装配前计入模块上的已有上拉。
- INT_N 按低电平有效的数据就绪通知规划，接线前核实模块实际电平和上下拉。
- 当前源码 `BOARD_TP_INT_GPIO=GPIO_NUM_NC`。GPIO6 的连接定义已预留，中断采集实现待从实物联调版本合入。

![引脚定义](images/tm2872-pinout.svg)

## ST7789 屏幕

| H1 / 蓝板针号 | 信号 | GPIO |
| --- | --- | --- |
| 1 | GND | GND |
| 2 | VCC | 3.3V |
| 3 | SCL / SCLK | GPIO12 |
| 4 | SDA / MOSI | GPIO11 |
| 5 | RESET / RST | GPIO14 |
| 6 | A0 / DC | GPIO13 |
| 7 | CS | GPIO10 |
| 8 | BL / BLK | GPIO9 |

屏幕的 SDA 是 SPI MOSI；与触摸板 I²C SDA 为两条独立信号线。SPI2 单向写、40MHz、RGB565，DMA 行缓冲 20480B。背光为 20kHz、10bit、默认85%，GPIO9控制模块背光电路；裸面板背光需配驱动电路。

当前蓝色 8P 测试屏使用 `BOARD_LCD_INVERT_COLOR=0`。正式 2.4 寸 IPS（AESL0240TC_IPS / RH24099）到货后，根据实际面板调整反显并验收颜色、方向和背光。

## 保留资源

I²S：GPIO15/16/17；八个实体按键：GPIO1/2/7/8/18/21/47/48，当前均为预留。
GPIO0/3/45/46、19/20、26～37、43/44在本板设计中保持为启动、USB、存储或UART资源，见 [资源表](RESOURCE_MAP.md)。

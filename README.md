# ESP32-S3 · Synaptics TM2872 / S3203B · ST7789

使用 ESP-IDF 和 FreeRTOS 驱动笔记本拆机触摸板，在 ST7789 屏幕上实现触控诊断、双指画板与触控贪吃蛇。

**版本状态：本仓库整理自现有 `sample_project` 目录，当前代码使用 I²C 轮询，INT 宏为 `GPIO_NUM_NC`。项目后续已有接入 INT 后流畅双指绘制的实物反馈与照片，该版本的中断实现尚未包含在本次源码快照中。**

![触摸板感应面](docs/images/tm2872-sensor.png)

## 硬件

| 部件 | 型号与说明 |
| --- | --- |
| 主控 | ESP32-S3，双核；Flash/PSRAM 容量按实际模组核对 |
| 触摸板模块 | Synaptics TM2872；照片标签 `TM-02872-001` |
| 触控控制器 | **Synaptics Incorporated S3203B，QFN-48 封装**（项目作者提供的器件信息） |
| 已读出的设备信息 | I²C 地址 `0x2C`；HID-RMI4；固件 ID `s3203_ver5`；坐标量程 `4029 × 2173` |
| 当前测试屏 | 蓝色 8P ST7789 TFT，240 × 320，3.3V |
| 目标屏幕 | 2.4 寸 IPS，面板标识 `AESL0240TC_IPS / RH24099`，转接板待验收 |

`TM2872` 是模块标识，`S3203B` 是控制器型号，`s3203_ver5` 是固件报告的产品字符串。坐标量程是原始计数，不是屏幕像素数。

## 功能

- RMI4 / HID-RMI4 / 通用 I²C-HID 探测，优先识别 `0x20 / 0x2C`。
- 触点坐标、Z 值、相对位移与 SW1 按键；软件最多保存五个槽位，画板同时绘制两个触点。
- Dashboard：连接状态、协议、坐标、错误计数与映射雷达。
- Canvas：双指独立轨迹、五色画笔、清屏。
- Snake：滑动/短按转向、暂停与重开、圆润蛇身与步间动画。
- 默认方向 `V-180`；六种方向预设；`PAGE / ACT / DIR` 触控快捷栏。
- 触摸采集、状态控制、显示三个任务；SPI2 + GDMA 显示与 LEDC 背光。

## 接线速查

所有电源和信号使用 3.3V 系统。针号是项目自定义主板接口，原厂 FPC 针序见实际板卡核对结果。

| 触摸板信号 | ESP32-S3 | 模块测试点 |
| --- | --- | --- |
| GND | GND | 待确认（不是T20） |
| 3V3 | 3.3V | T20（用户更正） |
| SDA | GPIO4 | T9 |
| SCL | GPIO5 | T10 |
| INT_N | GPIO6，预留输入 | T11，INT/ATTN |

| 屏幕 8P 针号 | 标识 | ESP32-S3 |
| --- | --- | --- |
| 1 | GND | GND |
| 2 | VCC | 3.3V |
| 3 | SCL / SCLK | GPIO12 |
| 4 | SDA / MOSI | GPIO11 |
| 5 | RESET / RST | GPIO14 |
| 6 | A0 / DC | GPIO13 |
| 7 | CS | GPIO10 |
| 8 | BL / BLK | GPIO9 |

SDA/SCL 预留外部上拉，结合模块已有电阻和波形确定。当前首选 400kHz，初始化失败回退 100kHz。完整接线、电平和屏幕配置见 [硬件说明](docs/HARDWARE.md) 与 [触摸板接口](docs/TOUCHPAD_INTERFACE.md)。

## 编译与烧录

参考环境：ESP-IDF **v5.5.4**，目标 `esp32s3`。在已激活 ESP-IDF 环境的终端中执行：

```sh
idf.py set-target esp32s3
idf.py build
idf.py -p PORT flash monitor
```

将 `PORT` 替换成实际串口，例如 Windows 的 `COM12` 或 Linux 的 `/dev/ttyACM0`。退出 monitor 使用 `Ctrl+]`。

仓库保留 `sdkconfig.defaults`；首次构建自动生成 `sdkconfig` 和 `build/`。当前默认 Flash 配置为 2MB，并不代表实物容量。完整步骤与测试命令见 [开发指南](docs/BUILD_AND_TEST.md)。

## 操作

| 页面 | 单击 SW1 | ACT | PAGE / 双击 SW1 |
| --- | --- | --- | --- |
| Dashboard | 切换方向 | 清零错误计数 | 下一页 |
| Snake | 暂停 / 继续 / 重开 | 同左 | 下一页 |
| Canvas | 清屏 | 更换画笔颜色 | 下一页 |

`DIR` 在各页面切换方向。主映射区约占触摸板长边的 67.4%（以当前量程计算）；其余长度分配给隔离区与快捷栏，画板顶部标题区不绘制。详见 [应用流程](docs/APPLICATION_FLOW.md)。

## 目录

```text
main/                  应用入口与 9 个 C 文件的构建白名单
inc/config/            引脚和任务参数
inc/bsp/  src/bsp/     ESP-IDF 硬件适配
inc/drivers/ src/drivers/  触摸协议、图形与字库
inc/app/  src/app/     状态、任务、贪吃蛇引擎
tests/                 纯 C 桌面回归
docs/                  硬件、架构、构建、版本和开发记录
sdkconfig.defaults     可复现配置入口
```

## 验证与后续工作

用户已反馈触摸板基础采集、临时屏显示，以及后续 INT 版本的流畅双指操作；本快照的构建和桌面测试结果见 [整理与验证记录](docs/RELEASE_PREPARATION.md)。后续优先合入实际验证过的 INT 实现，再复测高速轨迹、断线重连及正式 IPS 屏。

保留的原始说明已归档到 [历史记录](docs/history/PROJECT_PROGRESS_2026-12-07.md)，当前行为以源码与本 README 为准。

## 来源与许可

源码注释中记录了 Linux RMI4、VoodooRMI 等参考，字库的独立许可尚待核对。项目作者尚未选定仓库级开源许可证；来源状态与待办见 [第三方说明](docs/THIRD_PARTY_NOTICES.md)。

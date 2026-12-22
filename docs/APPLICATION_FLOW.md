# 事件流、状态机与页面切换说明

当前快照使用10ms目标周期的轮询采集，INT实现待合入。

## 1. 运行数据流

```text
app_touch 采集任务（Core 0, 10ms 目标周期, 独占 I2C0）
  ├─ 扫描 0x20/0x2C -> 自动识别 RMI4-I2C / HID-RMI4(0x0F) / I2C-HID
  └─ 发送 APP_EVT_TP_CONNECTED / APP_EVT_TP_SAMPLE / APP_EVT_TP_ERROR
        ↓
s_event_queue（深度 16，按值复制；满队自动计数 queue_drop_count）
        ↑
其他输入模块调用 app_request_page()
        ↓
app_ctrl 控制任务（Core 0, 唯一持有并更新 app_state_t）
  ├─ 批量归并队列事件 + 每 2000ms 执行过期超时检查
  └─ xQueueOverwrite() 原子发布完整快照
        ↓
s_snapshot_queue（深度 1，覆盖最新一致性状态）
        ↓
app_disp 显示任务（Core 1, 10ms 检查周期, 独占 SPI2+GDMA 与 LEDC）
  └─ app_get_snapshot() (xQueuePeek) -> 校验 tp_sample_valid 与过期时间 -> 渲染当前页面
```

## 2. 逻辑页面与交互约定

- **`APP_PAGE_DASHBOARD`（默认首页，诊断仪表盘）**：实时展示连接状态（`READY` / `STALE` / `OFFLINE`）、I²C 地址、传输协议（`RMI4-I2C` / `HID-RMI4` / `I2C-HID`）、固件产品号、最大量程、多指数量、原始坐标 `(X, Y, Z)`、相对位移 `(dX, dY)`、底部微动开关 `SW1` 状态以及错误/超时/丢包计数。
- **`APP_PAGE_SNAKE`（触控贪吃蛇）**：`snake_game.c` 纯 C 引擎，碰撞仍使用 `22×26` 网格；显示采用连续圆润蛇身、四子像素边缘采样与步间位置插值。`app_disp` 每至少20ms检查一次动画，通过10行条带合成与哈希差分仅上传变化区域，不分配整屏缓冲。支持原有连续滑动转向（12px 阈值）与短按点击导向，逻辑步长仍为145ms → 60ms；实际帧率待实物验证。
- **`APP_PAGE_CANVAS`（1:1 画板页）**：支持同时绘制两个有效触点，各槽位分别维护轨迹与抬手状态，使用不同画笔颜色。快捷栏、页头与过期数据不绘制；方向切换、清屏与切页会重置轨迹，避免跨触点连线。`ACT` 循环5种画笔颜色。
- **方案 1 触摸映射（`app_state.c::update_scheme1_mapping`，由 `app_ctrl` 计算后写入快照）**：触摸板短边 → 屏宽 240px，长边按 1:1 等比例截取一段 → 映射区高 300px；剩余约 32.6% 长度（按当前4029×2173量程计算）为底部快捷栏 `PAGE / ACT / DIR`（屏幕 `y=300~319` 显示 HUD）。6 种方向预设 `app_tp_orient_t` 可运行时切换；只有在快捷栏落指才会触发虚拟键。
- **按键交互**：
  - **默认方向 `V-180`**：用户于2026-12-08确认，开机使用 `APP_TP_ORIENT_V_CCW`；仍可用SW1/DIR循环调整。
  - **双击 `SW1`（380ms 内）或快捷栏 `PAGE`**：`DASHBOARD → SNAKE → CANVAS` 循环切页（切出 Snake 时自动暂停）。
  - **单击 `SW1`**：Dashboard 切换方向预设；Snake 暂停/继续/重开；Canvas 清屏。
  - **快捷栏 `ACT`**：Dashboard 错误计数清零；Snake 暂停/继续/重开；Canvas 换色。**快捷栏 `DIR`**：任意页切换方向预设。

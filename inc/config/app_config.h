/**
 * @file app_config.h
 * @brief 应用层 FreeRTOS 任务周期、栈深、优先级、队列容量与超时阈值集中配置
 *
 * 注意：ESP-IDF FreeRTOS 中 xTaskCreate 栈大小单位为字节 (Bytes)，不同于原生 ARM CM4 端口的 32位字。
 */

#ifndef APP_CONFIG_H
#define APP_CONFIG_H

/* 任务采样与刷新周期 (毫秒，100Hz 采样与刷新检查) */
#define APP_TOUCH_POLL_PERIOD_MS        10U     /* 100Hz 触摸板高速采样周期 */
#define APP_TOUCH_RECONNECT_MS          2000U   /* 触摸板离线/出错时限速重连间隔 */
#define APP_TOUCH_STALE_TIMEOUT_MS      500U    /* 快照样本过期判定阈值 */
#define APP_MONITOR_REPORT_PERIOD_MS    2000U   /* 状态机周期诊断日志间隔 */
#define APP_DISPLAY_REFRESH_PERIOD_MS   10U     /* 100Hz 脏行增量刷新周期 */

/* 任务优先级（数值越大优先级越高：采集 > 控制状态机 > 显示） */
#define APP_TASK_PRIO_TOUCH             5U
#define APP_TASK_PRIO_CONTROL           4U
#define APP_TASK_PRIO_DISPLAY           3U

/* 任务栈大小 (Bytes) 与双核绑定 (Core 0: 输入与状态机, Core 1: SPI DMA 渲染) */
#define APP_TASK_STACK_TOUCH            4096U
#define APP_TASK_STACK_CONTROL          4096U
#define APP_TASK_STACK_DISPLAY          6144U

#define APP_TASK_CORE_TOUCH             0
#define APP_TASK_CORE_CONTROL           0
#define APP_TASK_CORE_DISPLAY           1

/* 队列容量配置 */
#define APP_EVENT_QUEUE_LENGTH          16U     /* 输入/系统事件队列深度（按值复制） */
#define APP_SNAPSHOT_QUEUE_LENGTH       1U      /* 最新状态快照单元素覆盖队列 */

#endif /* APP_CONFIG_H */

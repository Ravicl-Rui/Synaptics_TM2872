/**
 * @file app_tasks.h
 * @brief 应用层队列与三任务（采集/状态机/显示）一次性创建入口
 */

#ifndef APP_TASKS_H
#define APP_TASKS_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 创建 app_events 队列、app_snapshot 单元素队列及三个常驻任务
 *        本函数仅允许在启动阶段调用一次，不提供运行期热重建
 */
bool app_tasks_init(void);

#ifdef __cplusplus
}
#endif

#endif /* APP_TASKS_H */

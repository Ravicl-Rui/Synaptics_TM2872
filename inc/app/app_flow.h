/**
 * @file app_flow.h
 * @brief 跨任务页面切换请求与最新快照非阻塞读取公共接口
 */

#ifndef APP_FLOW_H
#define APP_FLOW_H

#include <stdbool.h>
#include "app/app_state.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 请求切换显示页面（仅限任务上下文调用，严禁在 ISR 调用）
 * @return true 表示请求成功入队；队列满时返回 false
 */
bool app_request_page(app_page_t target_page);

/**
 * @brief 非阻塞复制最新完整状态快照（内部调用 xQueuePeek，不消费队列元素）
 * @return true 成功取得有效快照
 */
bool app_get_snapshot(app_state_t *out_snapshot);

#ifdef __cplusplus
}
#endif

#endif /* APP_FLOW_H */

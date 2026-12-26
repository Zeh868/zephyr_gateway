/**
 * @file uart_json_cmd.h
 * @brief 控制台 UART JSON 命令模块
 *
 * 独占控制台 UART 接收：以 `{` 开头的行按 JSON 命令处理，
 * 其余行转交 shell 执行。
 */

#ifndef UART_JSON_CMD_H
#define UART_JSON_CMD_H

#include <zeplod/module_base.h>

#ifdef __cplusplus
extern "C" {
#endif

const module_interface_t* uart_json_cmd_get_interface(void);

#ifdef __cplusplus
}
#endif

#endif /* UART_JSON_CMD_H */

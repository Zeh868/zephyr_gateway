/**
 * @file    uart_json_cmd.h
 * @brief   控制台 UART JSON 命令模块
 *
 * 独占控制台 UART 接收：以 `{` 开头的行按 JSON 命令处理，
 * 其余行转交 shell 执行。
 *
 * @author  硬核嵌入式 （china_qzh@163.com）
 * @version 1.0.0
 * @date    2026-12-26
 *
 * 变更记录：
 *   1.0.0  2026-12-26  首版：控制台 UART JSON 命令 ping / status / set_interval。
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

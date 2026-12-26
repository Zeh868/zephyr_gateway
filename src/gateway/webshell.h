/**
 * @file    webshell.h
 * @brief   本地 Shell 命令面板模块
 *
 * 声明本地 Shell 命令面板模块接口。实现见 webshell.c。
 *
 * @author  硬核嵌入式 （china_qzh@163.com）
 * @version 1.0.0
 * @date    2026-12-26
 *
 * 变更记录：
 *   1.0.0  2026-12-26  首版文件头。
 */

#ifndef WEBSHELL_H
#define WEBSHELL_H

#include <zeplod/module_base.h>

#ifdef __cplusplus
extern "C" {
#endif

const module_interface_t* webshell_get_interface(void);

#ifdef __cplusplus
}
#endif

#endif /* WEBSHELL_H */

/**
 * @file    uart_json_cmd.c
 * @brief   控制台 UART JSON 命令模块实现
 *
 * 按行接收控制台输入。JSON 行支持 ping / status / set_interval；
 * 非 JSON 行转交 dummy shell backend 执行，并把输出回写到 UART。
 *
 * @author  硬核嵌入式 （china_qzh@163.com）
 * @version 1.0.0
 * @date    2026-12-26
 *
 * 变更记录：
 *   1.0.0  2026-12-26  首版：控制台 UART JSON 命令 ping / status / set_interval。
 */

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/shell/shell.h>
#include <zephyr/shell/shell_dummy.h>
#include <zephyr/sys/printk.h>

#include <ctype.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <zeplod/app_config.h>
#include <zeplod/module_manager.h>

#include "gateway_config.h"
#include "uart_json_cmd.h"

#if GATEWAY_DATA_SIMULATOR_ENABLE
#include "data_simulator.h"
#endif
#if GATEWAY_MQTT_ENABLE
#include "protocol_mqtt.h"
#endif
#if GATEWAY_CLOUD_UPLOAD_ENABLE
#include "cloud_provider.h"
#include "cloud_upload.h"
#endif

LOG_MODULE_REGISTER(uart_json_cmd, CONFIG_SYS_LOG_LEVEL);

/* =============================================================================
 * 配置
 * ============================================================================= */

#define UART_JSON_LINE_MAX          192
#define UART_JSON_RESP_MAX          512
#define UART_JSON_POLL_IDLE_MS      10
#define UART_JSON_THREAD_PRIORITY   GATEWAY_THREAD_PRIORITY_DEFAULT
#define UART_JSON_THREAD_STACK_SIZE GATEWAY_THREAD_STACK_SIZE_LARGE
#define UART_JSON_INTERVAL_MIN_MS   1000U
#define UART_JSON_INTERVAL_MAX_MS   60000U
#define UART_JSON_CMD_NAME_MAX      24
#define UART_JSON_BACKSPACE         0x08
#define UART_JSON_DEL               0x7F
#define UART_JSON_SHELL_CHUNK_MAX   96U

#if DT_HAS_CHOSEN(zephyr_console)
#define UART_JSON_HAS_CONSOLE 1
static const struct device* const g_uart_dev = DEVICE_DT_GET(DT_CHOSEN(zephyr_console));
#else
#define UART_JSON_HAS_CONSOLE 0
#endif

/* =============================================================================
 * 内部类型
 * ============================================================================= */

typedef enum {
    UART_JSON_CMD_UNKNOWN = 0,
    UART_JSON_CMD_PING,
    UART_JSON_CMD_STATUS,
    UART_JSON_CMD_SET_INTERVAL,
} uart_json_cmd_id_t;

typedef struct {
    module_status_t status;
    struct k_thread thread;
    K_KERNEL_STACK_MEMBER(stack, UART_JSON_THREAD_STACK_SIZE);
    char            line[UART_JSON_LINE_MAX];
    size_t          line_len;
    bool            line_overflow;
    uint8_t         last_nl;
} uart_json_cmd_cb_t;

/* =============================================================================
 * 静态变量
 * ============================================================================= */

static uart_json_cmd_cb_t g_ujc;

/* =============================================================================
 * 前向声明
 * ============================================================================= */

static void uart_json_thread(void* p1, void* p2, void* p3);
static void uart_json_write(const char* text);
static void uart_json_write_line(const char* text);
static void uart_json_write_shell_output(const char* output, size_t output_len);
static void uart_json_handle_line(char* line, size_t len);
static void uart_json_handle_json(const char* line, size_t len);
static void uart_json_handle_shell(const char* line);
static uart_json_cmd_id_t uart_json_parse_cmd(const char* json, char* cmd_out, size_t cmd_out_len);
static int  uart_json_parse_ms(const char* json, uint32_t* ms_out);
static const char* uart_json_skip_ws(const char* p);
static const char* uart_json_find_key(const char* json, const char* key);
static const char* uart_json_module_status_str(const char* module_name);
static void uart_json_reply_error(const char* cmd, const char* reason);

/* =============================================================================
 * 模块接口实现
 * ============================================================================= */

int uart_json_cmd_init(void* config)
{
    ARG_UNUSED(config);

#if !UART_JSON_HAS_CONSOLE
    LOG_ERR("未配置 zephyr,console，无法启动 UART JSON 命令");
    return -ENODEV;
#else
    if (!device_is_ready(g_uart_dev)) {
        LOG_ERR("控制台 UART 未就绪");
        return -ENODEV;
    }

    memset(&g_ujc, 0, sizeof(g_ujc));
    g_ujc.status = MODULE_STATUS_INITIALIZED;
    LOG_INF("UART JSON 命令模块初始化完成");
    return 0;
#endif
}

int uart_json_cmd_start(void)
{
    if (g_ujc.status != MODULE_STATUS_INITIALIZED && g_ujc.status != MODULE_STATUS_STOPPED) {
        return -EALREADY;
    }

    g_ujc.status = MODULE_STATUS_RUNNING;
    g_ujc.line_len = 0;
    g_ujc.line_overflow = false;
    g_ujc.last_nl = 0;

    k_thread_create(&g_ujc.thread, g_ujc.stack, K_THREAD_STACK_SIZEOF(g_ujc.stack), uart_json_thread, NULL, NULL,
                    NULL, UART_JSON_THREAD_PRIORITY, 0, K_FOREVER);
    k_thread_name_set(&g_ujc.thread, "uart_json");
    k_thread_start(&g_ujc.thread);

    uart_json_write_line("uart json ready: {\"cmd\":\"ping\"}");
    LOG_INF("UART JSON 命令模块已启动");
    return 0;
}

int uart_json_cmd_stop(void)
{
    if (g_ujc.status != MODULE_STATUS_RUNNING) {
        return 0;
    }

    g_ujc.status = MODULE_STATUS_STOPPED;
    k_thread_join(&g_ujc.thread, K_FOREVER);
    LOG_INF("UART JSON 命令模块已停止");
    return 0;
}

int uart_json_cmd_shutdown(void)
{
    uart_json_cmd_stop();
    g_ujc.status = MODULE_STATUS_UNINITIALIZED;
    return 0;
}

void uart_json_cmd_on_event(const event_t* event, void* user_data)
{
    ARG_UNUSED(event);
    ARG_UNUSED(user_data);
}

module_status_t uart_json_cmd_get_status(void)
{
    return g_ujc.status;
}

int uart_json_cmd_control(int cmd, void* arg)
{
    ARG_UNUSED(cmd);
    ARG_UNUSED(arg);
    return -ENOTSUP;
}

/* =============================================================================
 * 模块接口声明与自动注册
 * ============================================================================= */

static const char* const uart_json_cmd_deps[] = {NULL};

DECLARE_MODULE_INTERFACE_WITH_DEPS(uart_json_cmd, uart_json_cmd_deps);

const module_interface_t* uart_json_cmd_get_interface(void)
{
    return &uart_json_cmd_interface;
}

static int uart_json_cmd_auto_register(void)
{
    uint32_t module_id;

    if (module_manager_register(uart_json_cmd_get_interface(), NULL, &module_id) != 0) {
        LOG_ERR("UART JSON 命令模块注册失败");
        return -EIO;
    }

    LOG_INF("UART JSON 命令模块已注册 (id=%u)", module_id);
    return 0;
}

SYS_INIT(uart_json_cmd_auto_register, POST_KERNEL, GATEWAY_INIT_PRIO_UART_JSON_CMD);

/* =============================================================================
 * 内部函数
 * ============================================================================= */

/**
 * @brief 向控制台写出字符串
 *
 * 走 printk，以便与日志输出共用 CONFIG_PRINTK_SYNC 串行化。
 *
 * @param text 以 NUL 结尾的字符串；NULL 时直接返回
 */
static void uart_json_write(const char* text)
{
    if (text == NULL || !UART_JSON_HAS_CONSOLE) {
        return;
    }

    printk("%s", text);
}

/**
 * @brief 向控制台写出一行
 *
 * 正文与换行放在同一次 printk 中，避免 CONFIG_PRINTK_SYNC 释放后被日志插入。
 *
 * @param text 以 NUL 结尾的字符串
 */
static void uart_json_write_line(const char* text)
{
    if (text == NULL || !UART_JSON_HAS_CONSOLE) {
        return;
    }

    printk("%s\n", text);
}

/**
 * @brief 按行回写 dummy shell 输出，避免一次 printk 长时间关中断
 *
 * @param output     shell 输出缓冲，允许为 NULL
 * @param output_len 输出长度
 */
static void uart_json_write_shell_output(const char* output, size_t output_len)
{
    size_t i = 0;
    size_t line_start = 0;

    if (output == NULL || output_len == 0U || !UART_JSON_HAS_CONSOLE) {
        return;
    }

    while (i < output_len) {
        size_t line_len;

        if (output[i] != '\n') {
            i++;
            continue;
        }

        line_len = i - line_start;
        while (line_len > UART_JSON_SHELL_CHUNK_MAX) {
            printk("%.*s", (int)UART_JSON_SHELL_CHUNK_MAX, &output[line_start]);
            line_start += UART_JSON_SHELL_CHUNK_MAX;
            line_len -= UART_JSON_SHELL_CHUNK_MAX;
        }
        printk("%.*s\n", (int)line_len, &output[line_start]);
        line_start = i + 1U;
        i++;
    }

    if (line_start < output_len) {
        size_t line_len = output_len - line_start;

        while (line_len > UART_JSON_SHELL_CHUNK_MAX) {
            printk("%.*s", (int)UART_JSON_SHELL_CHUNK_MAX, &output[line_start]);
            line_start += UART_JSON_SHELL_CHUNK_MAX;
            line_len -= UART_JSON_SHELL_CHUNK_MAX;
        }
        printk("%.*s\n", (int)line_len, &output[line_start]);
    }
}

/**
 * @brief UART 接收线程：按字节组行并分发
 */
static void uart_json_thread(void* p1, void* p2, void* p3)
{
    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    while (g_ujc.status == MODULE_STATUS_RUNNING) {
        unsigned char byte = 0;
        int           ret = uart_poll_in(g_uart_dev, &byte);

        if (ret != 0) {
            k_msleep(UART_JSON_POLL_IDLE_MS);
            continue;
        }

        if (byte == '\r' || byte == '\n') {
            /* 对齐 Zephyr shell：单独 CR/LF 结束一行，CRLF/LFCR 只提交一次 */
            if (g_ujc.last_nl != 0U && byte != g_ujc.last_nl) {
                continue;
            }
            g_ujc.last_nl = byte;
            uart_json_write("\n");
            if (g_ujc.line_overflow) {
                uart_json_reply_error("unknown", "line_too_long");
            } else if (g_ujc.line_len > 0U) {
                g_ujc.line[g_ujc.line_len] = '\0';
                uart_json_handle_line(g_ujc.line, g_ujc.line_len);
            }
            g_ujc.line_len = 0;
            g_ujc.line_overflow = false;
            continue;
        }

        g_ujc.last_nl = 0U;

        if (byte == UART_JSON_BACKSPACE || byte == UART_JSON_DEL) {
            if (g_ujc.line_len > 0U && !g_ujc.line_overflow) {
                g_ujc.line_len--;
                uart_json_write("\b \b");
            }
            continue;
        }

        printk("%c", byte);

        if (g_ujc.line_overflow) {
            continue;
        }

        if (g_ujc.line_len + 1U >= UART_JSON_LINE_MAX) {
            g_ujc.line_overflow = true;
            continue;
        }

        g_ujc.line[g_ujc.line_len] = (char)byte;
        g_ujc.line_len++;
    }
}

/**
 * @brief 按首个非空白字符分流 JSON 与 shell 行
 *
 * @param line 已 NUL 结尾的一行
 * @param len  行长度，不含 NUL
 */
static void uart_json_handle_line(char* line, size_t len)
{
    const char* p = uart_json_skip_ws(line);

    if (*p == '{') {
        uart_json_handle_json(line, len);
        return;
    }

    uart_json_handle_shell(line);
}

/**
 * @brief 处理一行 JSON 命令
 *
 * @param line JSON 文本
 * @param len  文本长度
 */
static void uart_json_handle_json(const char* line, size_t len)
{
    char               cmd_name[UART_JSON_CMD_NAME_MAX];
    uart_json_cmd_id_t cmd_id;
    char               resp[UART_JSON_RESP_MAX];
    int                n;

    printk("RX(%u): %s\n", (unsigned int)len, line);

    cmd_id = uart_json_parse_cmd(line, cmd_name, sizeof(cmd_name));
    switch (cmd_id) {
    case UART_JSON_CMD_PING:
        uart_json_write_line("{\"cmd\":\"ping\",\"result\":\"ok\"}");
        break;

    case UART_JSON_CMD_STATUS: {
        const char* mqtt_str = "disabled";
        uint32_t    upload_ok = 0;
        uint32_t    upload_fail = 0;
        uint32_t    cached = 0;
        uint8_t     provider_count = 0;
        const char* provider_name = "";
        const char* provider_state = "disabled";

#if GATEWAY_MQTT_ENABLE
        mqtt_str = protocol_mqtt_is_connected() ? "connected" : "disconnected";
#endif
#if GATEWAY_CLOUD_UPLOAD_ENABLE
        cloud_upload_get_stats(&upload_ok, &upload_fail, &cached);
        provider_count = cloud_provider_get_count();
        if (provider_count > 0U) {
            const cloud_provider_t* provider = cloud_provider_get_by_index(0);
            if (provider != NULL) {
                provider_name = (provider->name != NULL) ? provider->name : "";
                provider_state = cloud_provider_status_str(provider);
            }
        }
#endif
        n = snprintf(resp, sizeof(resp),
                     "{\"cmd\":\"status\",\"mqtt\":\"%s\",\"upload_ok\":%lu,\"upload_fail\":%lu,"
                     "\"cached\":%lu,\"provider\":\"%s\",\"provider_state\":\"%s\","
                     "\"modules\":{\"protocol_modbus\":\"%s\",\"network_manager\":\"%s\","
                     "\"protocol_mqtt\":\"%s\",\"anomaly_detection\":\"%s\",\"cloud_upload\":\"%s\","
                     "\"offline_cache\":\"%s\",\"data_simulator\":\"%s\"}}",
                     mqtt_str, (unsigned long)upload_ok, (unsigned long)upload_fail, (unsigned long)cached,
                     provider_name, provider_state, uart_json_module_status_str("protocol_modbus"),
                     uart_json_module_status_str("network_manager"), uart_json_module_status_str("protocol_mqtt"),
                     uart_json_module_status_str("anomaly_detection"), uart_json_module_status_str("cloud_upload"),
                     uart_json_module_status_str("offline_cache"), uart_json_module_status_str("data_simulator"));
        if (n < 0 || (size_t)n >= sizeof(resp)) {
            uart_json_reply_error("status", "resp_overflow");
            break;
        }
        uart_json_write_line(resp);
        break;
    }

    case UART_JSON_CMD_SET_INTERVAL: {
        uint32_t ms = 0;
        int      ret;

        {
            int parse_ret = uart_json_parse_ms(line, &ms);

            if (parse_ret == -ERANGE) {
                uart_json_reply_error("set_interval", "ms_out_of_range");
                break;
            }
            if (parse_ret == -ENOENT) {
                uart_json_reply_error("set_interval", "missing_ms");
                break;
            }
            if (parse_ret != 0) {
                uart_json_reply_error("set_interval", "invalid_ms");
                break;
            }
        }
        if (ms < UART_JSON_INTERVAL_MIN_MS || ms > UART_JSON_INTERVAL_MAX_MS) {
            uart_json_reply_error("set_interval", "ms_out_of_range");
            break;
        }

#if GATEWAY_DATA_SIMULATOR_ENABLE
        ret = data_simulator_control(SIM_CMD_SET_INTERVAL, &ms);
        if (ret != 0) {
            uart_json_reply_error("set_interval", "sim_failed");
            break;
        }
#else
        uart_json_reply_error("set_interval", "sim_disabled");
        break;
#endif

#if GATEWAY_CLOUD_UPLOAD_ENABLE
        ret = cloud_upload_set_interval(ms);
        if (ret != 0) {
            uart_json_reply_error("set_interval", "upload_failed");
            break;
        }
#endif
        n = snprintf(resp, sizeof(resp), "{\"cmd\":\"set_interval\",\"result\":\"ok\",\"ms\":%lu}",
                     (unsigned long)ms);
        if (n < 0 || (size_t)n >= sizeof(resp)) {
            uart_json_reply_error("set_interval", "resp_overflow");
            break;
        }
        uart_json_write_line(resp);
        break;
    }

    default:
        uart_json_reply_error((cmd_name[0] != '\0') ? cmd_name : "unknown", "unknown_cmd");
        break;
    }
}

/**
 * @brief 把非 JSON 行交给 dummy shell 执行并回写输出
 *
 * @param line shell 命令行
 */
static void uart_json_handle_shell(const char* line)
{
#if defined(CONFIG_SHELL) && defined(CONFIG_SHELL_BACKEND_DUMMY)
    const struct shell* sh = shell_backend_dummy_get_ptr();
    const char*         output;
    size_t              output_len = 0;
    int                 ret;

    if (sh == NULL) {
        uart_json_write_line("shell backend unavailable");
        return;
    }

    shell_backend_dummy_clear_output(sh);
    ret = shell_execute_cmd(sh, line);
    output = shell_backend_dummy_get_output(sh, &output_len);
    if (output != NULL && output_len > 0U) {
        uart_json_write_shell_output(output, output_len);
        if (output_len >= (CONFIG_SHELL_BACKEND_DUMMY_BUF_SIZE - 1U)) {
            uart_json_write_line("shell output truncated");
        }
    }
    if (ret != 0 && output_len == 0U) {
        uart_json_write_line("shell command failed");
    }
#else
    ARG_UNUSED(line);
    uart_json_write_line("shell backend unavailable");
#endif
}

/**
 * @brief 从 JSON 中解析 cmd 字段
 *
 * @param json        JSON 文本
 * @param cmd_out     输出命令名缓冲
 * @param cmd_out_len 缓冲容量，含 NUL
 * @return 命令枚举；无法解析时返回 UART_JSON_CMD_UNKNOWN
 */
static uart_json_cmd_id_t uart_json_parse_cmd(const char* json, char* cmd_out, size_t cmd_out_len)
{
    const char* p;
    size_t      i = 0;

    if (cmd_out == NULL || cmd_out_len == 0U) {
        return UART_JSON_CMD_UNKNOWN;
    }
    cmd_out[0] = '\0';

    p = uart_json_find_key(json, "cmd");
    if (p == NULL) {
        return UART_JSON_CMD_UNKNOWN;
    }

    p = uart_json_skip_ws(p);
    if (*p != ':') {
        return UART_JSON_CMD_UNKNOWN;
    }
    p = uart_json_skip_ws(p + 1);
    if (*p != '"') {
        return UART_JSON_CMD_UNKNOWN;
    }
    p++;

    while (*p != '\0' && *p != '"' && (i + 1U) < cmd_out_len) {
        cmd_out[i] = *p;
        i++;
        p++;
    }
    cmd_out[i] = '\0';

    if (*p != '"') {
        cmd_out[0] = '\0';
        return UART_JSON_CMD_UNKNOWN;
    }

    if (strcmp(cmd_out, "ping") == 0) {
        return UART_JSON_CMD_PING;
    }
    if (strcmp(cmd_out, "status") == 0) {
        return UART_JSON_CMD_STATUS;
    }
    if (strcmp(cmd_out, "set_interval") == 0) {
        return UART_JSON_CMD_SET_INTERVAL;
    }
    return UART_JSON_CMD_UNKNOWN;
}

/**
 * @brief 从 JSON 中解析 ms 整数字段
 *
 * @param json   JSON 文本
 * @param ms_out 输出毫秒值
 * @return 0 成功；-ENOENT 缺字段；-ERANGE 溢出；-EINVAL 非法
 */
static int uart_json_parse_ms(const char* json, uint32_t* ms_out)
{
    const char* p;
    uint32_t    value = 0;
    bool        has_digit = false;

    if (ms_out == NULL) {
        return -EINVAL;
    }

    p = uart_json_find_key(json, "ms");
    if (p == NULL) {
        return -ENOENT;
    }

    p = uart_json_skip_ws(p);
    if (*p != ':') {
        return -EINVAL;
    }
    p = uart_json_skip_ws(p + 1);

    while (*p >= '0' && *p <= '9') {
        uint32_t digit = (uint32_t)(*p - '0');
        if (value > (UART_JSON_INTERVAL_MAX_MS / 10U)) {
            return -ERANGE;
        }
        value = (value * 10U) + digit;
        has_digit = true;
        p++;
    }

    if (!has_digit) {
        return -EINVAL;
    }

    *ms_out = value;
    return 0;
}

/**
 * @brief 跳过空白字符
 *
 * @param p 输入指针，允许为 NULL
 * @return 第一个非空白字符位置；p 为 NULL 时返回 NULL
 */
static const char* uart_json_skip_ws(const char* p)
{
    if (p == NULL) {
        return NULL;
    }
    while (*p != '\0' && isspace((unsigned char)*p) != 0) {
        p++;
    }
    return p;
}

/**
 * @brief 查找 JSON 键，返回键名结束后的位置
 *
 * @param json JSON 文本
 * @param key  不含引号的键名
 * @return 键名后第一个字符；未找到返回 NULL
 */
static const char* uart_json_find_key(const char* json, const char* key)
{
    char        pattern[UART_JSON_CMD_NAME_MAX + 3];
    const char* p;
    int         n;

    if (json == NULL || key == NULL) {
        return NULL;
    }

    n = snprintf(pattern, sizeof(pattern), "\"%s\"", key);
    if (n < 0 || (size_t)n >= sizeof(pattern)) {
        return NULL;
    }

    p = strstr(json, pattern);
    if (p == NULL) {
        return NULL;
    }
    return p + (size_t)n;
}

/**
 * @brief 查询模块状态字符串
 *
 * @param module_name 模块注册名
 * @return 状态字符串；未注册返回 "N/A"
 */
static const char* uart_json_module_status_str(const char* module_name)
{
    uint32_t      module_id;
    module_info_t info;

    module_id = module_manager_get_id_by_name(module_name);
    if (module_id == 0U) {
        return "N/A";
    }
    if (module_manager_get_module_info(module_id, &info) != 0) {
        return "N/A";
    }

    switch (info.status) {
    case MODULE_STATUS_RUNNING:
        return "RUNNING";
    case MODULE_STATUS_INITIALIZED:
        return "INITIALIZED";
    case MODULE_STATUS_STOPPED:
        return "STOPPED";
    case MODULE_STATUS_ERROR:
        return "ERROR";
    default:
        return "UNKNOWN";
    }
}

/**
 * @brief 回写 JSON 错误
 *
 * @param cmd    命令名
 * @param reason 错误原因
 */
static void uart_json_reply_error(const char* cmd, const char* reason)
{
    char resp[UART_JSON_RESP_MAX];
    int  n;

    n = snprintf(resp, sizeof(resp), "{\"cmd\":\"%s\",\"result\":\"error\",\"reason\":\"%s\"}",
                 (cmd != NULL) ? cmd : "unknown", (reason != NULL) ? reason : "unknown");
    if (n < 0 || (size_t)n >= sizeof(resp)) {
        uart_json_write_line("{\"cmd\":\"unknown\",\"result\":\"error\",\"reason\":\"resp_overflow\"}");
        return;
    }
    uart_json_write_line(resp);
}

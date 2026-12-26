/**
 * @file cloud_upload.h
 * @brief 云数据上传模块
 *
 * 订阅传感器数据和异常事件，格式化为 JSON，通过 cloud_provider 抽象层
 * 向所有已注册的云平台 Provider 分发数据。
 */

#ifndef CLOUD_UPLOAD_H
#define CLOUD_UPLOAD_H

#include <zeplod/module_base.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 控制命令 */
#define CLOUD_CMD_GET_STATS    1
#define CLOUD_CMD_FORCE_UPLOAD 2
#define CLOUD_CMD_SET_INTERVAL 3

/** 上传周期合法范围，与 Kconfig GATEWAY_CLOUD_UPLOAD_INTERVAL_MS 一致 */
#define CLOUD_UPLOAD_INTERVAL_MIN_MS 1000U
#define CLOUD_UPLOAD_INTERVAL_MAX_MS 60000U

const module_interface_t* cloud_upload_get_interface(void);

/** 获取上传统计 */
void cloud_upload_get_stats(uint32_t* success_count, uint32_t* fail_count, uint32_t* cached_count);

/**
 * @brief 设置传感器遥测上传周期
 *
 * @param interval_ms 上传周期，单位毫秒，范围 [CLOUD_UPLOAD_INTERVAL_MIN_MS, CLOUD_UPLOAD_INTERVAL_MAX_MS]
 * @return 0 成功；-EINVAL 周期超出范围
 */
int cloud_upload_set_interval(uint32_t interval_ms);

#ifdef __cplusplus
}
#endif

#endif /* CLOUD_UPLOAD_H */

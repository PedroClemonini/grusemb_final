#ifndef LOGGER_H
#define LOGGER_H

#include "app_types.h"

void app_log(app_log_level_t level, const char *tag, const char *format, ...)
    __attribute__((format(printf, 3, 4)));

#define APP_LOGD(tag, ...) app_log(APP_LOG_DEBUG, tag, __VA_ARGS__)
#define APP_LOGI(tag, ...) app_log(APP_LOG_INFO,  tag, __VA_ARGS__)
#define APP_LOGW(tag, ...) app_log(APP_LOG_WARN,  tag, __VA_ARGS__)
#define APP_LOGE(tag, ...) app_log(APP_LOG_ERROR, tag, __VA_ARGS__)

void logger_start(void);

#endif

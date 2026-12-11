/*
 * web_server.h — Embedded HTTP control, config, snapshot download & OTA server.
 */

#ifndef WEB_SERVER_H
#define WEB_SERVER_H

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t web_server_start(void);
esp_err_t web_server_stop(void);
bool web_server_is_running(void);
int64_t web_server_last_activity_us(void);

#ifdef __cplusplus
}
#endif

#endif /* WEB_SERVER_H */

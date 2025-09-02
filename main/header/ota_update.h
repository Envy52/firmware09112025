#ifndef OTA_UPDATE_H
#define OTA_UPDATE_H


#ifdef __cplusplus
extern "C" {
#endif


#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_log.h"
#include "esp_http_client.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"


esp_err_t start_ota_update(void);


#ifdef __cplusplus
}
#endif

#endif 




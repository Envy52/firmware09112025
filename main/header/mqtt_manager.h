#ifndef MQTT_MANAGER_H
#define MQTT_MANAGER_H

#include "esp_err.h"
#include <stdbool.h>
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/queue.h"

// --- НАЧАЛО ИСПРАВЛЕНИЯ ---
#ifdef __cplusplus
extern "C" {
#endif
// -------------------------

// Биты событий для FSM.
#define MQTT_CONNECTED_BIT    BIT0
#define MQTT_FAIL_BIT         BIT1

// Структура для безопасной передачи сообщений.
typedef struct {
    char *topic;
    char *payload;
} mqtt_message_t;

// ... (все объявления ваших функций без изменений) ...
esp_err_t mqtt_manager_init_and_start(const char *imei);
esp_err_t mqtt_manager_stop(void);
bool wifi_mqtt_is_connected(void);
esp_err_t wifi_mqtt_publish(const char *topic, const char *data, int qos);
EventGroupHandle_t mqtt_manager_get_event_group(void);
QueueHandle_t mqtt_manager_get_message_queue(void);

// --- КОНЕЦ ИСПРАВЛЕНИЯ ---
#ifdef __cplusplus
}
#endif
// ------------------------

#endif // MQTT_MANAGER_H

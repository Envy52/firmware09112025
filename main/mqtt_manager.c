/*
 * mqtt_manager.c
 *
 *  Created on: 29 авг. 2025 г.
 *      Author: Javoxir Abdumannonov
 */

#include "mqtt_manager.h"
#include "wifi_connect.h"
#include "esp_log.h"
#include "mqtt_client.h"
#include <string.h>

// --- НАСТРОЙКИ MQTT ---
#define MQTT_BROKER_URL "mqtt://aquabox-client.uz" //aqua-vita.xyz //aquabox-client.uz
#define MQTT_USERNAME   "aqua_box"
#define MQTT_PASSWORD   "1e[WKX30B[bK"
#define INCOMING_MSG_QUEUE_SIZE 10 // Размер буфера сообщений
// --------------------

EventGroupHandle_t wifi_event_group;
static const char *TAG = "MQTT_MANAGER";

// Ресурсы модуля, полностью скрытые от внешнего мира.
static esp_mqtt_client_handle_t client = NULL;
static EventGroupHandle_t mqtt_event_group = NULL;
static QueueHandle_t incoming_msg_queue = NULL;
static bool mqtt_connected_status = false;
static char device_imei[20];


// Единственный обработчик всех событий MQTT. Его задача - быть быстрым.
static void mqtt_event_handler(void *handler_args, esp_event_base_t base, int32_t event_id, void *event_data)
{
    esp_mqtt_event_handle_t event = event_data;

    switch ((esp_mqtt_event_id_t)event->event_id) {
    case MQTT_EVENT_CONNECTED:
        ESP_LOGI(TAG, "MQTT_EVENT_CONNECTED");
        mqtt_connected_status = true;

        char topic_command[64], topic_payment[64];
        snprintf(topic_command, sizeof(topic_command), "command/%s", device_imei);
        snprintf(topic_payment, sizeof(topic_payment), "payment/%s", device_imei);

        esp_mqtt_client_subscribe(client, topic_command, 1);
        esp_mqtt_client_subscribe(client, topic_payment, 1);

        xEventGroupSetBits(mqtt_event_group, MQTT_CONNECTED_BIT);
        break;

    case MQTT_EVENT_DISCONNECTED:
        ESP_LOGW(TAG, "MQTT_EVENT_DISCONNECTED");
        mqtt_connected_status = false;
        break;

    case MQTT_EVENT_DATA: {
        ESP_LOGI(TAG, "MQTT_EVENT_DATA: Сообщение получено, отправка в очередь...");

        mqtt_message_t msg;
        msg.topic = malloc(event->topic_len + 1);
        msg.payload = malloc(event->data_len + 1);

        if (!msg.topic || !msg.payload) {
            ESP_LOGE(TAG, "Критическая ошибка: не удалось выделить память для сообщения!");
            free(msg.topic); free(msg.payload);
            return;
        }

        memcpy(msg.topic, event->topic, event->topic_len);
        msg.topic[event->topic_len] = '\0';
        memcpy(msg.payload, event->data, event->data_len);
        msg.payload[event->data_len] = '\0';

        // Отправляем копию данных в очередь. Не блокируем, если очередь полна.
        if (xQueueSend(incoming_msg_queue, &msg, 0) != pdTRUE) {
            ESP_LOGE(TAG, "Очередь сообщений переполнена! Сообщение отброшено.");
            free(msg.topic);
            free(msg.payload);
        }
        break;
    }

    case MQTT_EVENT_ERROR:
        ESP_LOGE(TAG, "MQTT_EVENT_ERROR");
        xEventGroupSetBits(mqtt_event_group, MQTT_FAIL_BIT);
        break;

    default: break;
    }
}

// ---- Реализация публичных функций ----

esp_err_t mqtt_manager_init_and_start(const char *imei) {
    if (client) mqtt_manager_stop();

    mqtt_event_group = xEventGroupCreate();
    incoming_msg_queue = xQueueCreate(INCOMING_MSG_QUEUE_SIZE, sizeof(mqtt_message_t));
    if (!mqtt_event_group || !incoming_msg_queue) {
        ESP_LOGE(TAG, "Не удалось создать ресурсы FreeRTOS.");
        return ESP_FAIL;
    }

    strncpy(device_imei, imei, sizeof(device_imei) - 1);
    device_imei[sizeof(device_imei) - 1] = '\0';

    esp_mqtt_client_config_t mqtt_cfg = {
           .broker.address.uri = MQTT_BROKER_URL,
           .credentials = {
               .client_id = device_imei,
               .username = MQTT_USERNAME,
               .authentication = {
                   .password = MQTT_PASSWORD,
               },
           },
       };

    client = esp_mqtt_client_init(&mqtt_cfg);
    ESP_ERROR_CHECK(esp_mqtt_client_register_event(client, ESP_EVENT_ANY_ID, mqtt_event_handler, NULL));
    ESP_ERROR_CHECK(esp_mqtt_client_start(client));

    ESP_LOGI(TAG, "Запуск MQTT клиента для IMEI: %s", device_imei);
    return ESP_OK;
}

esp_err_t mqtt_manager_stop(void) {
    if (client) {
        esp_mqtt_client_stop(client);
        esp_mqtt_client_destroy(client);
        client = NULL;
        mqtt_connected_status = false;
    }
    if (incoming_msg_queue) {
        mqtt_message_t msg;
        while(xQueueReceive(incoming_msg_queue, &msg, 0) == pdTRUE) {
            free(msg.topic); free(msg.payload);
        }
        vQueueDelete(incoming_msg_queue);
        incoming_msg_queue = NULL;
    }
    if (mqtt_event_group) {
        vEventGroupDelete(mqtt_event_group);
        mqtt_event_group = NULL;
    }
    return ESP_OK;
}

bool wifi_mqtt_is_connected(void) {
    return mqtt_connected_status && is_wifi_connected();
}

esp_err_t wifi_mqtt_publish(const char *topic, const char *data, int qos) {
    if (!wifi_mqtt_is_connected()) return ESP_FAIL;
    int msg_id = esp_mqtt_client_publish(client, topic, data, 0, qos, 0);
    return (msg_id != -1) ? ESP_OK : ESP_FAIL;
}

EventGroupHandle_t mqtt_manager_get_event_group(void) { return mqtt_event_group; }
QueueHandle_t mqtt_manager_get_message_queue(void) { return incoming_msg_queue; }

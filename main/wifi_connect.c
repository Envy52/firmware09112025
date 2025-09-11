/*
 * wifi_connect.c
 */
#include "wifi_connect.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include <string.h>

// Замените на ваши данные
#define WIFI_SSID      "AquaBox"
#define WIFI_PASS      "917967474"
#define WIFI_MAXIMUM_RETRY 5

/* Группа событий для синхронизации с задачей WIFI_task */
extern EventGroupHandle_t wifi_event_group;

/* Биты событий */
const int WIFI_CONNECTED_BIT = BIT0;
const int WIFI_FAIL_BIT = BIT1;

static const char *TAG = "WIFI_CONNECT";
static int s_retry_num = 0;
static bool wifi_connected_status = false;

/* Обработчик событий Wi-Fi */
static void event_handler(void* arg, esp_event_base_t event_base,
                                int32_t event_id, void* event_data)
{
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        esp_wifi_connect(); // Попытка подключения при старте станции
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_connected_status = false;
        if (s_retry_num < WIFI_MAXIMUM_RETRY) {
            esp_wifi_connect();
            s_retry_num++;
            ESP_LOGI(TAG, "Повторная попытка подключения к точке доступа...");
        } else {
            ESP_LOGE(TAG, "Не удалось подключиться к точке доступа после %d попыток.", WIFI_MAXIMUM_RETRY);
            xEventGroupSetBits(wifi_event_group, WIFI_FAIL_BIT); // Сигнал о неудаче
        }
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t* event = (ip_event_got_ip_t*) event_data;
        ESP_LOGI(TAG, "Получен IP-адрес:" IPSTR, IP2STR(&event->ip_info.ip));
        s_retry_num = 0;
        wifi_connected_status = true;
        xEventGroupSetBits(wifi_event_group, WIFI_CONNECTED_BIT); // Сигнал об успешном подключении
    }
}

/**
 * @brief Инициализирует Wi-Fi драйверы и регистрирует обработчики событий.
 * Вызывается один раз в app_main.
 */
void wifi_driver_init_and_handlers(void)
{
    wifi_event_group = xEventGroupCreate();

    // Инициализация сетевого интерфейса (обязательно)
    // ESP_ERROR_CHECK(esp_netif_init()); -- Уже вызывается в app_main
    // ESP_ERROR_CHECK(esp_event_loop_create_default()); -- Уже вызывается в app_main

    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    // Регистрация обработчиков событий
    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &event_handler, NULL, NULL));

    ESP_LOGI(TAG, "Драйверы и обработчики Wi-Fi инициализированы.");
}

/**
 * @brief Начинает процесс подключения к Wi-Fi. Неблокирующая функция.
 */
void wifi_start_connecting(void)
{
    s_retry_num = 0; // Сбрасываем счетчик попыток при каждом новом запуске

    // Очищаем биты перед началом нового цикла подключения
    xEventGroupClearBits(wifi_event_group, WIFI_CONNECTED_BIT | WIFI_FAIL_BIT);

    wifi_config_t wifi_config = {
        .sta = {
            .ssid = WIFI_SSID,
            .password = WIFI_PASS,
        },
    };
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(ESP_IF_WIFI_STA, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());

    ESP_LOGI(TAG, "Процесс подключения к Wi-Fi запущен.");
}

/**
 * @brief Возвращает текущий статус подключения Wi-Fi.
 */
bool is_wifi_connected(void)
{
    return wifi_connected_status;
}


void wifi_deinitialize(void) {
    ESP_LOGI(TAG, "Деинициализация Wi-Fi...");
    esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, &event_handler);
    esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, &event_handler);
    esp_wifi_deinit();
    vEventGroupDelete(wifi_event_group);
    wifi_event_group = NULL;
}

void wifi_stop(void)
{
    ESP_LOGI(TAG, "Остановка Wi-Fi стека...");
    esp_wifi_stop();
}
/**
 * @brief Предоставляет доступ к группе событий для внешних задач (FSM).
 */
EventGroupHandle_t get_wifi_event_group(void)
{
    return wifi_event_group;
}

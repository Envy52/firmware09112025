#ifndef WIFI_CONNECT_H
#define WIFI_CONNECT_H



#include <stdbool.h>
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"



#ifdef __cplusplus
extern "C" {
#endif
// Объявляем биты событий как extern, чтобы они были доступны в WIFI_task
extern const int WIFI_CONNECTED_BIT;
extern const int WIFI_FAIL_BIT;

/**
 * @brief Инициализирует Wi-Fi драйверы и обработчики. Вызывать один раз.
 */
void wifi_driver_init_and_handlers(void);

/**
 * @brief Запускает неблокирующий процесс подключения к Wi-Fi.
 */
void wifi_start_connecting(void);

/**
 * @brief Проверяет, подключен ли Wi-Fi.
 * @return true, если подключен, иначе false.
 */
bool is_wifi_connected(void);
void wifi_stop(void);
void wifi_deinitialize(void);

/**
 * @brief Возвращает хэндл группы событий Wi-Fi.
 * @return EventGroupHandle_t.
 */
EventGroupHandle_t get_wifi_event_group(void);


#ifdef __cplusplus
}
#endif

#endif // WIFI_CONNECT_H



/*
 * control_unit.h
 *
 *  Created on: 18 дек. 2024 г.
 *      Author: hp
 */

#ifndef MAIN_HEADER_CONTROL_UNIT_H_
#define MAIN_HEADER_CONTROL_UNIT_H_

#ifdef __cplusplus
extern "C" {
#endif


#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

// Пины подключения
#define FLOW_SENSOR_PIN 34
#define OZON_BUTTON_PIN 33
#define PUMP_PIN 32
#define START_BUTTON_PIN 27
#define STOP_BUTTON_PIN 26
#define OZON_PIN            19
#define INCASHMENT_BUTTON_PIN 39


extern int CALIBRATION_FACTOR;  // Импульсы на литр

extern int32_t last_pulse_count;

// Глобальные переменные
extern bool pump_running; // Добавлено для отслеживания состояния насоса
extern float remaining_liters; // Оставшийся объем воды для отображения

extern volatile int total_cash;  

extern float sold_litres;     // Всего куплено (не уменьшаем)
extern float remaining_liters;     // Остаток (уменьшается в процессе пролива)
//bool  pump_running    = false;    // Флаг: работает ли помпа
extern int litres_price;

void update_total_cash();



// Прототипы функций
void control_unit_init(void);
void mqtt_poll_and_dispatch(void);
void inactivity_display_callback(TimerHandle_t xTimer);
void mqtt_watchdog_callback(TimerHandle_t xTimer);
void delete_timers(void);
void update_total_cash();
void inactivity_timer_callback(TimerHandle_t xTimer);
void update_total_cash();
void idle_refresh_timer_callback(TimerHandle_t xTimer);
void perform_soft_reset();
#ifdef __cplusplus
}
#endif


#endif /* MAIN_HEADER_CONTROL_UNIT_H_ */

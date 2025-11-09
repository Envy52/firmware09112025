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


#define FLOW_SENSOR_PIN 34
#define OZON_BUTTON_PIN 33
#define PUMP_PIN 32
#define START_BUTTON_PIN 27
#define STOP_BUTTON_PIN 26
#define OZON_PIN            19
#define INCASHMENT_BUTTON_PIN 39


typedef enum {
    EVENT_START_PUMP,
    EVENT_STOP_PUMP,
    EVENT_OZON_START,
    EVENT_FLOW_PULSE,
    EVENT_REGISTER_FIRST,
    EVENT_ENCASHMENT,
    EVENT_OTA_UPDATE,
    EVENT_BILL_INSERTED,
    EVENT_RESET_ATM
} water_event_t;


extern int CALIBRATION_FACTOR;

extern int32_t last_pulse_count;


extern bool pump_running;
extern float remaining_liters;

extern volatile int total_cash;  

extern float sold_litres;
extern float remaining_liters;
extern int litres_price;

void update_total_cash();



void control_unit_init(void);
void check_registration();
void mqtt_poll_and_dispatch(void);
void inactivity_display_callback(TimerHandle_t xTimer);
void mqtt_watchdog_callback(TimerHandle_t xTimer);
void delete_timers(void);
void update_total_cash();
void inactivity_timer_callback(TimerHandle_t xTimer);
void update_total_cash();
void idle_refresh_timer_callback(TimerHandle_t xTimer);
void perform_soft_reset();
void update_calibration_factor(int new_factor);
#ifdef __cplusplus
}
#endif


#endif /* MAIN_HEADER_CONTROL_UNIT_H_ */

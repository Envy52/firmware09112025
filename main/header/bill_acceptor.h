/*
 * bill_acceptor.h
 *
 *  Created on: 6 нояб. 2024 г.
 *      Author: javamaks
 */

#ifndef MAIN_HEADER_BILL_ACCEPTOR_H_
#define MAIN_HEADER_BILL_ACCEPTOR_H_


#ifdef __cplusplus
extern "C" {
#endif

#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_timer.h"
//#define ENABLE_PIN 13
#define ENABLE_PIN GPIO_NUM_13
	
void bill_counter_init(void);
int bill_counter_get_total(void);
void bill_counter_reset(void);


#ifdef __cplusplus
}
#endif

#endif /* MAIN_HEADER_BILL_ACCEPTOR_H_ */

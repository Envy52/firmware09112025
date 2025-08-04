#ifndef MAIN_HEADER_TDS_H_
#define MAIN_HEADER_TDS_H_

#ifdef __cplusplus
extern "C" {
#endif

#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_adc/adc_oneshot.h"

#define ADC_CHANNEL ADC_CHANNEL_7 // GPIO35 для ADC1
#define ADC_UNIT ADC_UNIT_1       // Для ADC1




void tds_init(void);
float tds_get_value(void);


#ifdef __cplusplus
}
#endif


#endif /* MAIN_HEADER_TDS_H_ */

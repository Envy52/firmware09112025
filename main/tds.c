#include "tds.h"
#include "esp_log.h"
#include "esp_adc/adc_oneshot.h"

#define ADC_CHANNEL ADC_CHANNEL_7 // GPIO35 для ADC1
#define ADC_UNIT ADC_UNIT_1       // Для ADC1

static const char *TAG = "TDS_SENSOR";
static adc_oneshot_unit_handle_t adc_handle;

void tds_init(void)
{
    adc_oneshot_unit_init_cfg_t init_config = {
        .unit_id = ADC_UNIT,
        .ulp_mode = ADC_ULP_MODE_DISABLE,
    };
    esp_err_t ret = adc_oneshot_new_unit(&init_config, &adc_handle);
    if (ret != ESP_OK)
    {
        ESP_LOGE(TAG, "Failed to initialize ADC unit: %s", esp_err_to_name(ret));
        return;
    }

    adc_oneshot_chan_cfg_t config = {
        .bitwidth = ADC_BITWIDTH_DEFAULT,
        .atten = ADC_ATTEN_DB_12, // напряжения до 3.3В
    };
    ret = adc_oneshot_config_channel(adc_handle, ADC_CHANNEL, &config);
    if (ret != ESP_OK)
    {
        ESP_LOGE(TAG, "Failed to configure ADC channel: %s", esp_err_to_name(ret));
    }
}

float tds_get_value(void)
{
    const int samples = 10;
    float total_voltage = 0.0;

    for (int i = 0; i < samples; i++)
    {
        int raw = 0;
        if (adc_oneshot_read(adc_handle, ADC_CHANNEL, &raw) == ESP_OK)
        {
            total_voltage += ((float)raw / 4095) * 3.3;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    float average_voltage = total_voltage / samples;
    float calibration_coefficient = 500; // Подстройте на основе тестов
    float tds_value = average_voltage * calibration_coefficient;

    if (tds_value < 0 || tds_value > 2000) // Ограничиваем диапазон
    {
        tds_value = 0;
    }

    ESP_LOGI(TAG, "Voltage: %.2f V, TDS: %.2f ppm", average_voltage, tds_value);
    return tds_value;
}


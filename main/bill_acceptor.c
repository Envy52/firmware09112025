
#include "bill_acceptor.h"
#include <stddef.h>
#include <string.h>             
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_log.h"
#include "driver/pulse_cnt.h"
#include "driver/gpio.h"
#include "control_unit.h"
#include "freertos/portmacro.h"
#include "freertos/timers.h"
#include "control_unit.h"
static const char *TAG = "BillCounter";
extern TimerHandle_t inactivity_timer;
extern char current_language[];
int delta_pulse_count;
extern int banknotes_count;
extern bool ozon_allowed;
#define PCNT_HIGH_LIMIT  10000
#define PCNT_LOW_LIMIT   -10000
#define BILL_ACCEPTOR_GPIO 25
#define ENABLE_PIN 13   

volatile unsigned int total_bills = 0;
int16_t last_pulse_count_bill = 0;
static pcnt_unit_handle_t bill_pcnt_unit;
 
static void configure_enable_pin(void) {
    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << ENABLE_PIN),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE
    };
    gpio_config(&io_conf);

    ESP_LOGI(TAG, "Activating bill acceptor on GPIO %d", ENABLE_PIN);
    vTaskDelay(pdMS_TO_TICKS(2000));
    gpio_set_level(ENABLE_PIN, 0); 
}

static int64_t last_edge_time_us = 0;
static bool pulse_valid = false;

static void IRAM_ATTR bill_acceptor_isr_handler(void* arg) {
    int64_t now = esp_timer_get_time(); 
    int level = gpio_get_level(BILL_ACCEPTOR_GPIO);

    if (level == 1) {  
        last_edge_time_us = now;
    } else {           
        int64_t duration = now - last_edge_time_us;
        if (duration >= 45000 && duration <= 200000) {
            pulse_valid = true;
        } else {
            pulse_valid = false;
            ESP_EARLY_LOGW(TAG, "Rejected pulse: %lld us", duration);
        }
    }
}

void bill_counter_init(void)
{
    configure_enable_pin();

    ESP_LOGI(TAG, "Initializing PCNT unit");
    pcnt_unit_config_t unit_config = {
        .high_limit = PCNT_HIGH_LIMIT,
        .low_limit = PCNT_LOW_LIMIT,
    };
    ESP_ERROR_CHECK(pcnt_new_unit(&unit_config, &bill_pcnt_unit));

    pcnt_glitch_filter_config_t filter_config = {
        .max_glitch_ns = 2500  // 20 мкс
    };
    ESP_ERROR_CHECK(pcnt_unit_set_glitch_filter(bill_pcnt_unit, &filter_config));

    // Канал
    pcnt_chan_config_t chan_config = {
        .edge_gpio_num = BILL_ACCEPTOR_GPIO,
        .level_gpio_num = -1
    };
    pcnt_channel_handle_t pcnt_channel = NULL;
    ESP_ERROR_CHECK(pcnt_new_channel(bill_pcnt_unit, &chan_config, &pcnt_channel));

    // Фронт INCREASE, спад HOLD
    ESP_ERROR_CHECK(pcnt_channel_set_edge_action(
        pcnt_channel,
        PCNT_CHANNEL_EDGE_ACTION_INCREASE,
        PCNT_CHANNEL_EDGE_ACTION_HOLD
    ));

    // Уровень — игнорируем
    ESP_ERROR_CHECK(pcnt_channel_set_level_action(
        pcnt_channel,
        PCNT_CHANNEL_LEVEL_ACTION_KEEP,
        PCNT_CHANNEL_LEVEL_ACTION_KEEP
    ));

    // Включаем счётчик
    ESP_ERROR_CHECK(pcnt_unit_enable(bill_pcnt_unit));
    ESP_ERROR_CHECK(pcnt_unit_clear_count(bill_pcnt_unit));
    ESP_ERROR_CHECK(pcnt_unit_start(bill_pcnt_unit));

    // Настройка GPIO ISR
    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << BILL_ACCEPTOR_GPIO),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_ANYEDGE
    };
    gpio_config(&io_conf);
    gpio_install_isr_service(0);
    gpio_isr_handler_add(BILL_ACCEPTOR_GPIO, bill_acceptor_isr_handler, NULL);

    ESP_LOGI(TAG, "Bill acceptor initialized in FAST mode with protection.");
}

int bill_counter_get_total(void)
{
    int current_pulse_count = 0;
    ESP_ERROR_CHECK(pcnt_unit_get_count(bill_pcnt_unit, &current_pulse_count));

    delta_pulse_count = current_pulse_count - last_pulse_count_bill;

    if (delta_pulse_count > 0)
    {
		if (inactivity_timer) xTimerReset(inactivity_timer, 0);
        ESP_LOGI(TAG, "Impulses received: %d (cur=%d, last=%d)",
                 delta_pulse_count, current_pulse_count, last_pulse_count_bill);
        ozon_allowed = true;

        if (strcmp(current_language, "tr") == 0) {
            int sum_local = 0;

            while (delta_pulse_count > 0)
            {
                if (delta_pulse_count >= 100) {
                    sum_local        += 100;
                    delta_pulse_count -= 100;
                } else if (delta_pulse_count >= 50) {
                    sum_local        += 50;
                    delta_pulse_count -= 50;
                } else if (delta_pulse_count >= 20) {
                    sum_local        += 20;
                    delta_pulse_count -= 20;
                } else if (delta_pulse_count >= 10) {
                    sum_local        += 10;
                    delta_pulse_count -= 10;
                } else {
                    sum_local        += 5;
                    delta_pulse_count -= 1;
                }
            }

            total_bills += sum_local;
            ESP_LOGI(TAG, "Added %d to total (TR). New total: %d", sum_local, total_bills);
        }
        else if (strcmp(current_language, "uz") == 0) {
            while (delta_pulse_count > 0) {
                if (delta_pulse_count >= 100) {
                    total_bills      += 100000;
                    delta_pulse_count -= 100;
                    ESP_LOGI(TAG, "Adding 100000 sum (100 impulses)");
                } else if (delta_pulse_count >= 50) {
                    total_bills      += 50000;
                    delta_pulse_count -= 50;
                    ESP_LOGI(TAG, "Adding 50000 sum (50 impulses)");
                } else if (delta_pulse_count >= 20) {
                    total_bills      += 20000;
                    delta_pulse_count -= 20;
                    ESP_LOGI(TAG, "Adding 20000 sum (20 impulses)");
                } else if (delta_pulse_count >= 10) {
                    total_bills      += 10000;
                    delta_pulse_count -= 10;
                    ESP_LOGI(TAG, "Adding 10000 sum (10 impulses)");
                } else if (delta_pulse_count >= 5) {
                    total_bills      += 5000;
                    delta_pulse_count -= 5;
                    ESP_LOGI(TAG, "Adding 5000 sum (5 impulses)");
                } else if (delta_pulse_count >= 1) {
                    total_bills      += 1000;
                    delta_pulse_count -= 1;
                    ESP_LOGI(TAG, "Adding 1000 sum (1 impulse)");
                }
            }

            ESP_LOGI(TAG, "New total (UZ): %d", total_bills);
        }
        else {
            ESP_LOGW(TAG, "Unknown language '%s', no pulses added.", current_language);
        }
        last_pulse_count_bill = current_pulse_count;
        update_total_cash();
    }

    return total_bills;
}

void bill_counter_reset(void)
{
    total_bills = 0;
    if (bill_pcnt_unit) {
        ESP_ERROR_CHECK(pcnt_unit_clear_count(bill_pcnt_unit));
    }
    last_pulse_count_bill = 0;
    ESP_LOGI(TAG, "Bill counter reset: value and PCNT cleared.");
}
/*void bill_counter_reset(void)
{
    total_bills = 0;
    int current = 0;
    ESP_ERROR_CHECK(pcnt_unit_get_count(bill_pcnt_unit, &current));
    last_pulse_count_bill = current;
    ESP_ERROR_CHECK(pcnt_unit_clear_count(bill_pcnt_unit));

    ESP_LOGI(TAG, "Bill counter reset (soft reset only).");
}
*/





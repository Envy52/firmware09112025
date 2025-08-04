#include "coin_counter.h"
#include <stddef.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_log.h"
#include "driver/pulse_cnt.h"
#include "driver/gpio.h"
#include "control_unit.h"

static const char *TAG = "CoinCounter";

#define PCNT_HIGH_LIMIT 10000
#define PCNT_LOW_LIMIT  -10000

#define COIN_ACCEPTOR_GPIO 15
#define ENABLE_PIN 2

static int total_coins = 0;
static int last_pulse_count1 = 0;
static pcnt_unit_handle_t pcnt_unit;

// Функция для настройки пина Enable
static void configure_enable_pin(void) {
    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << ENABLE_PIN),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE
    };
    gpio_config(&io_conf);

    ESP_LOGI(TAG, "Activating coin acceptor on GPIO%d", ENABLE_PIN);
    gpio_set_level(ENABLE_PIN, 1);
}

// Инициализация счетчика
void coin_counter_init(void) {
    ESP_LOGI(TAG, "Configuring enable pin for coin acceptor");
    configure_enable_pin();

    ESP_LOGI(TAG, "Initializing PCNT unit");
    pcnt_unit_config_t unit_config = {
        .high_limit = PCNT_HIGH_LIMIT,
        .low_limit = PCNT_LOW_LIMIT,
    };
    ESP_ERROR_CHECK(pcnt_new_unit(&unit_config, &pcnt_unit));

    ESP_LOGI(TAG, "Configuring glitch filter");
    pcnt_glitch_filter_config_t filter_config = {
        .max_glitch_ns = 1000
    };
    ESP_ERROR_CHECK(pcnt_unit_set_glitch_filter(pcnt_unit, &filter_config));

    ESP_LOGI(TAG, "Setting up PCNT channel");
    pcnt_chan_config_t chan_config = {
        .edge_gpio_num = COIN_ACCEPTOR_GPIO,
        .level_gpio_num = -1
    };
    pcnt_channel_handle_t pcnt_channel = NULL;
    ESP_ERROR_CHECK(pcnt_new_channel(pcnt_unit, &chan_config, &pcnt_channel));

    ESP_LOGI(TAG, "Setting actions for PCNT channel");
    ESP_ERROR_CHECK(pcnt_channel_set_edge_action(pcnt_channel, PCNT_CHANNEL_EDGE_ACTION_INCREASE, PCNT_CHANNEL_EDGE_ACTION_HOLD));
    ESP_ERROR_CHECK(pcnt_channel_set_level_action(pcnt_channel, PCNT_CHANNEL_LEVEL_ACTION_KEEP, PCNT_CHANNEL_LEVEL_ACTION_KEEP));

    ESP_LOGI(TAG, "Enabling PCNT unit");
    ESP_ERROR_CHECK(pcnt_unit_enable(pcnt_unit));
    ESP_LOGI(TAG, "Clearing PCNT counter");
    ESP_ERROR_CHECK(pcnt_unit_clear_count(pcnt_unit));
    ESP_LOGI(TAG, "Starting PCNT unit");
    ESP_ERROR_CHECK(pcnt_unit_start(pcnt_unit));
}

// Получение общего количества монет
int coin_counter_get_total(void) {
    int current_pulse_count = 0;
    int delta_pulse_count = 0;

    ESP_ERROR_CHECK(pcnt_unit_get_count(pcnt_unit, &current_pulse_count));
    delta_pulse_count = current_pulse_count - last_pulse_count1;

    if (delta_pulse_count > 0) {
        ESP_LOGI(TAG, "Impulses received: %d", delta_pulse_count);

        while (delta_pulse_count > 0) {
            if (delta_pulse_count >= 10) {
                total_coins += 1000;
                delta_pulse_count -= 10;
                ESP_LOGI(TAG, "Adding 1000 sum (10 impulses)");
            } else if (delta_pulse_count >= 5) {
                total_coins += 500;
                delta_pulse_count -= 5;
                ESP_LOGI(TAG, "Adding 500 sum (5 impulses)");
            } else if (delta_pulse_count >= 2) {
                total_coins += 200;
                delta_pulse_count -= 2;
                ESP_LOGI(TAG, "Adding 200 sum (2 impulses)");
            } else if (delta_pulse_count >= 1) {
                total_coins += 100;
                delta_pulse_count -= 1;
                ESP_LOGI(TAG, "Adding 100 sum (1 impulse)");
            }
        }

        last_pulse_count1 = current_pulse_count; // Обновляем последнее значение
        update_total_cash();
    }

    return total_coins;
}


void coin_counter_reset(void)
{
    total_coins = 0;
    if (pcnt_unit) {
        ESP_ERROR_CHECK(pcnt_unit_clear_count(pcnt_unit));
    }
    last_pulse_count1 = 0;
    ESP_LOGI(TAG, "Coin counter reset: value and PCNT cleared.");
}


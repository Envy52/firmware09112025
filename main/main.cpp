#include <stdio.h>
#include <string.h>
#include <inttypes.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_system.h"
#include "nvs_flash.h"
#include "driver/gpio.h"
#include "sdkconfig.h"
#include "driver/uart.h"
#include "dht22.h"
#include "lcd.h"
#include "tds.h"
#include "sim800l.h"
#include "coin_counter.h" 
#include "bill_acceptor.h"
#include "control_unit.h"
#include "cJSON.h"
#include "mqtt_client.h"
#include "ota_update.h"
#include "esp_task_wdt.h"
#include "freertos/timers.h"
#include "freertos/semphr.h"
#include "bill_acceptor_ict104u.h"

extern volatile bool motor_failure;
extern volatile bool checksum_error;
extern volatile bool bill_jam;
extern volatile bool bill_acceptor_enabled;
extern volatile bool bill_acceptor_inhibit_status;

//extern void start_ota_update(void);
extern volatile bool ota_requested;

volatile bool terminate_read_task = false; 
volatile bool terminate_read_task_payment = false;
volatile bool terminate_publish_task = false;
volatile bool terminate_sim800l_task = false;



TaskHandle_t lcd_task_handle = NULL;
volatile bool terminate_lcd_task = false;

TaskHandle_t dht_task_handle = NULL;
volatile bool terminate_dht_task = false;

TaskHandle_t tds_task_handle = NULL;
volatile bool terminate_tds_task = false;

TaskHandle_t water_system_task_handle = NULL;
volatile bool terminate_water_system_task = false;



QueueHandle_t mqttQueueDevice = NULL;
QueueHandle_t mqttQueuePayment = NULL;
SemaphoreHandle_t uart_mutex;


extern volatile bool start_pressed;
extern volatile int g_sim800_signal_dbm;

TaskHandle_t sim800l_task_handle = NULL;
TaskHandle_t read_task_handle = NULL;
TaskHandle_t publish_task_handle = NULL;
TaskHandle_t read_task_payment_handle = NULL;

typedef enum {
    STATE_INIT,
    STATE_SIM800L_INIT,
    STATE_MQTT_CONNECT,
    STATE_REGISTER,
    STATE_SUBSCRIBE,
    STATE_START_TASKS,
    STATE_MONITOR,
    STATE_ERROR_RETRY, 
    STATE_OTA_SHUTDOWN_WORKERS, 
    STATE_OTA_PREPARE_NETWORK,
    STATE_OTA_LAUNCH 
} sim_state_t;

#define TOPIC_SIZE 128
#define MQTT_QUEUE_LENGTH 50
#define MQTT_MESSAGE_SIZE 1024
extern char date[DATE_BUFFER_SIZE];
extern int delta_pulse_count;
QueueHandle_t mqttQueue;

extern TimerHandle_t mqtt_watchdog_timer;
static char *mqtt_sub_topic = NULL;


/*typedef enum {
    STATE_INIT,
    STATE_SIM800L_INIT,
    STATE_MQTT_CONNECT,
    STATE_RUNNING,
    STATE_ERROR,
    STATE_RESTART
} sim_state_t;
*/

extern RTC_DATA_ATTR bool first_boot;
extern char last_4_digits[];
extern float sold_litres;
char help_telephone[30] = "+998974143137";
extern int sum_totalcash; 

extern int litres_price; 
float version = 1.0;
static const char *TAG = "Main";
float pending_liters; 
extern int new_total;

/*int sum_totalcash = 0;*/
extern int sum_totalcash; 
volatile float deposit_cash = 0.0f;  
float spent_cash = 0.0f;  
extern int new_total;

#define MQTT_TOPIC "devices"
#define MQTT_TRANSACTION_TOPIC "transaction"
#define MQTT_ONLINE_TOPIC "device/"
#define MQTT_ENCASHMENT_TOPIC "encashment"
#define GPIO_NUM_XX 23

static float current_temperature = 0.0;
static float current_humidity = 0.0;
static float current_tds = 0.0;
int banknotes_count = 0; 
volatile int total_cash = 0;
int sum_cash = 0;
int status_atm = 1;
char status[100] = "";

extern "C" void update_total_cash();

void LCD_Task(void *pvParameter) {
	int minutes_of_updates = 0;
    while (1) {
        if (terminate_lcd_task) {
            ESP_LOGI("LCD_Task", "Shutting down...");
            lcd_task_handle = NULL;
            vTaskDelete(NULL);
        }
        volatile int coins     = coin_counter_get_total();
	    volatile int banknotes = get_ict104u_total_bills();
	    //bill_counter_get_total();
	    new_total = coins + banknotes;
	    ESP_LOGI(TAG, "update_total_cash: coins=%d, banknotes=%d, old total=%d, new_total=%d",
	             coins, banknotes, total_cash, new_total);   
	    //update_total_cash();
        menu_display();
        minutes_of_updates++;
        vTaskDelay(pdMS_TO_TICKS(30)); 
        switch (current_menu_state) {
            case MENU_IDLE:
                vTaskDelay(pdMS_TO_TICKS(1000));
                break;
            case MENU_PAYMENT:
                vTaskDelay(pdMS_TO_TICKS(100));
                break;
            case MENU_RUNNING:
                vTaskDelay(pdMS_TO_TICKS(5));
                break;
            case MENU_THANK:
            	vTaskDelay(pdMS_TO_TICKS(3000));
            	break;
            case MENU_INIT:
                vTaskDelay(pdMS_TO_TICKS(1000));
                break;
            case MENU_FILL:
            	vTaskDelay(pdMS_TO_TICKS(3000));
                break;
            default:
                vTaskDelay(pdMS_TO_TICKS(1000));
                break;
        }
    }
}
//DHT22
void DHT_task(void *pvParameter)
{
    setDHTgpio(GPIO_NUM_14);
    ESP_LOGI(TAG, "Starting DHT Task");
    while (1)
    {
		if (terminate_dht_task) {
            ESP_LOGI("DHT_task", "Shutting down...");
            dht_task_handle = NULL;
            vTaskDelete(NULL);
        }
        int ret = readDHT();

        if (ret == 0)  
        {
            current_humidity = getHumidity();
            current_temperature = getTemperature();
            ESP_LOGI(TAG, "Humidity: %.1f%%, Temperature: %.1f°C", current_humidity, current_temperature);
        }
        else
        {
            ESP_LOGE(TAG, "Failed to read DHT sensor. Error code: %d", ret);
        }

        vTaskDelay(pdMS_TO_TICKS(2000)); 
    }
}

void CoinTestTask(void *pvParameter)
{
    while (1)
    {
        int coins = coin_counter_get_total();
        ESP_LOGI("CoinTest", "Coins counted: %d", coins);
        vTaskDelay(pdMS_TO_TICKS(1000)); 
    }
}

void TDS_task(void *pvParameter)
{
    ESP_LOGI(TAG, "Starting TDS Task");

    while (1)
    {
		if (terminate_tds_task) {
            ESP_LOGI("TDS_task", "Shutting down...");
            tds_task_handle = NULL;
            vTaskDelete(NULL);
        }
        float tds_value = tds_get_value(); 

        if (tds_value >= 0 && tds_value <= 5000)
        {
            ESP_LOGI(TAG, "TDS Value: %.2f ppm", tds_value);
            current_tds = tds_value;
        }
        else
        {
            ESP_LOGE(TAG, "Failed to get TDS value");
        }

        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

//volatile bool terminate_read_task = false;

void read_task(void *pvParameter) {
	esp_task_wdt_reset();
    char msg[MQTT_MESSAGE_SIZE];
    while (1) {
		if (terminate_read_task) {
            ESP_LOGI(TAG, "read_task shutting down gracefully...");
            read_task_handle = NULL; 
            vTaskDelete(NULL);
        }
        if (xQueueReceive(mqttQueueDevice, msg, portMAX_DELAY)) {
            ESP_LOGI(TAG, "📥 DEVICE: %s", msg);
            parse_incoming_json(msg);
            esp_task_wdt_reset();
        }
        //read_task_handle = NULL;
        //vTaskDelay(pdMS_TO_TICKS(100));
    }
}

//volatile bool terminate_read_task_payment = false;

void read_task_payment_online(void *pvParameter) {
	esp_task_wdt_reset();
    char msg[MQTT_MESSAGE_SIZE];
    while (1) {
		if (terminate_read_task_payment) {
            ESP_LOGI(TAG, "read_task_payment shutting down gracefully...");
            read_task_payment_handle = NULL;
            vTaskDelete(NULL);
        }
        if (xQueueReceive(mqttQueuePayment, msg, portMAX_DELAY)) {
            ESP_LOGI(TAG, "📥 PAYMENT: %s", msg);
            parse_incoming_payment(msg);
            esp_task_wdt_reset();
        }
        //read_task_payment_handle = NULL;
        //vTaskDelay(pdMS_TO_TICKS(100));
    }
}

//volatile bool terminate_publish_task = false;

void publish_task(void *pvParameter)
{
	esp_task_wdt_reset();
    while (true)
    {
		/*if (bill_jam) {
			strcpy(status, "Bill_Jam");
		if (bill_jam) {
			strcpy(status, "Bill Jam");
		} else if (bill_acceptor_enabled) {
				strcpy(status, "Bill_Acceptor_Enable");
		}
		else if (bill_acceptor_inhibit_status) {
				strcpy(status, "Bill_Acceptor_Inhibit");
		}else {
			strcpy(status, "None");
		}
		*/
		if (terminate_publish_task) {
            ESP_LOGI(TAG, "publish shutting down gracefully...");
            publish_task_handle = NULL;
            vTaskDelete(NULL);
        }
		esp_task_wdt_reset();
        const TickType_t publishDelayMs = 15000;
        /*
        
        //ШАГ 1: Доотправка сохранённой транзакции
        char *pending_tx = load_transaction_from_nvs();
        if (pending_tx) {
            ESP_LOGW(TAG, "Неотправленная транзакция найдена. Повторная попытка...");

            char topic_buf[64];
            snprintf(topic_buf, sizeof(topic_buf), "%s", MQTT_TRANSACTION_TOPIC);

            if (mqtt_publish(topic_buf, pending_tx)) {
                ESP_LOGI(TAG, "Повторная отправка транзакции прошла успешно");
                delete_transaction_from_nvs();
            } else {
				int count_fail_trans = 0;
				if (count_fail_trans >= 3){
					ESP_LOGI(TAG, "Повторная отправка транзакции 3 раза не смога отправиться");
                    delete_transaction_from_nvs();
                    count_fail_trans = 0;
				}
                ESP_LOGE(TAG, "Повторная отправка транзакции снова не удалась");
            }

            free(pending_tx);
        }*/
        
        g_sim800_signal_dbm = sim800_quality_of_signal();
        int coins_count = coin_counter_get_total();
        int banknotes_count = 0;
        //bill_counter_get_total();
        new_total = coins_count + banknotes_count;

        float sold_litres = (litres_price > 0) ? (float)total_cash / litres_price : 0.0f;
        esp_task_wdt_reset();


        int needed = snprintf(NULL, 0,
            "{\"imei\":\"%s\", \"humidity\":\"%.1f\", "
            "\"temperature\":\"%.1f\", \"tds\":\"%.2f\", \"coins\":\"%d\", "
            "\"banknotes\":\"%d\", \"total_cash\":\"%d\", \"sold_litres\":\"%.2f\", "
            "\"litres_price\":\"%d\", \"signal_quality\":\"%d\", \"amount_money\":\"%d\", \"status_atm\":\"%s\"}",
            imei,
            current_humidity,
            current_temperature,
            current_tds,
            coins_count,
            banknotes_count,
            new_total,
            sold_litres,
            litres_price,
            g_sim800_signal_dbm,
            sum_totalcash,
            status
        );
        esp_task_wdt_reset();

        if (needed <= 0) {
            ESP_LOGE(TAG, "Error calculating JSON size.");
            vTaskDelay(pdMS_TO_TICKS(publishDelayMs));
            continue;
        }
		esp_task_wdt_reset();
        char *json_data = (char *)malloc(needed + 1);
        if (!json_data) {
            ESP_LOGE(TAG, "Failed to allocate memory for JSON data.");
            vTaskDelay(pdMS_TO_TICKS(publishDelayMs));
            continue;
        }
		esp_task_wdt_reset();
        snprintf(json_data, needed + 1,
            "{\"imei\":\"%s\", \"humidity\":\"%.1f\", "
            "\"temperature\":\"%.1f\", \"tds\":\"%.2f\", \"coins\":\"%d\", "
            "\"banknotes\":\"%d\", \"total_cash\":\"%d\", \"sold_litres\":\"%.2f\", "
            "\"litres_price\":\"%d\", \"signal_quality\":\"%d\",\"amount_money\":\"%d\", \"status_atm\":\"%s\"}",
            imei,
            current_humidity,
            current_temperature,
            current_tds,
            coins_count,
            banknotes_count,
            new_total,
            sold_litres,
            litres_price,
            g_sim800_signal_dbm,
            sum_totalcash, 
            status
        );
        esp_task_wdt_reset();
        ESP_LOGI(TAG, "Publishing data: %s", json_data);
        char topic_buf[32];                            
		snprintf(topic_buf, sizeof(topic_buf), "%s%s",  MQTT_ONLINE_TOPIC, imei);
        if (mqtt_publish(topic_buf, json_data)) {
            ESP_LOGI(TAG, "Data published successfully.");
        } else {
            ESP_LOGE(TAG, "Failed to publish data.");
        }
        free(json_data);
        if (new_total > 0 ) { //&& start_pressed
            send_transaction_message_once();
            start_pressed = false;
        }
        //send_heartbeat_message();
        
        vTaskDelay(pdMS_TO_TICKS(publishDelayMs));
    }

    vTaskDelete(NULL);
    esp_task_wdt_reset(); 
}



void SIM800L_task(void *pvParameter)
{
    esp_task_wdt_reset();
    vTaskDelay(pdMS_TO_TICKS(2000));

    sum_totalcash = load_sum_totalcash();
    ESP_LOGI(TAG, "sum_totalcash = %d", sum_totalcash);

    if (store_sum_totalcash(sum_totalcash) == ESP_OK) {
        ESP_LOGI(TAG, "sum_totalcash сохранен в память!");
    } else {
        ESP_LOGE(TAG, "Error storing sum_totalcash!");
    }

    mqttQueue = xQueueCreate(MQTT_QUEUE_LENGTH, MQTT_MESSAGE_SIZE);
    if (!mqttQueue) {
        ESP_LOGE(TAG, "Failed to create MQTT message queue");
        vTaskDelete(NULL);
    }

    const TickType_t oneMinute = pdMS_TO_TICKS(60000);
    sim_state_t state = STATE_INIT;
    TickType_t startAttemptTime = 0;
    char *sub_topic = NULL;
    int topicNeeded = 0;

    while (1) {
		// --- ПРАВИЛЬНОЕ МЕСТО ДЛЯ ПРОВЕРКИ ЗАВЕРШЕНИЯ ---
        if (terminate_sim800l_task) {
            ESP_LOGI(TAG, "sim800l_task shutting down gracefully...");
            // Обнуляем хэндл ПЕРЕД удалением
            sim800l_task_handle = NULL; 
            vTaskDelete(NULL); // И удаляем задачу
        }
        esp_task_wdt_reset();

        switch (state) {
            case STATE_INIT:
                vTaskDelay(pdMS_TO_TICKS(2000));
                startAttemptTime = xTaskGetTickCount();
                state = STATE_SIM800L_INIT;
                break;

            case STATE_SIM800L_INIT:
                ESP_LOGI(TAG, "Initializing SIM800L...");
                if (!sim800l_init()) {
                    ESP_LOGE(TAG, "SIM800L init failed");
                    if ((xTaskGetTickCount() - startAttemptTime) > oneMinute) {
                        ESP_LOGW(TAG, "SIM800L init timeout > 1 min, resetting...");
                        restart_sim800l();
                        vTaskDelay(pdMS_TO_TICKS(15000));
                    }
                    vTaskDelay(pdMS_TO_TICKS(5000));
                    state = STATE_INIT;
                    break;
                }
                state = STATE_MQTT_CONNECT;
                startAttemptTime = xTaskGetTickCount();
                break;

            case STATE_MQTT_CONNECT:
                ESP_LOGI(TAG, "Connecting to MQTT broker...");
                if (!mqtt_connect()) {
                    ESP_LOGE(TAG, "MQTT connect failed");
                    if ((xTaskGetTickCount() - startAttemptTime) > oneMinute) {
                        ESP_LOGW(TAG, "MQTT timeout > 1 min, resetting...");
                        restart_sim800l();
                        vTaskDelay(pdMS_TO_TICKS(5000));
                    }
                    vTaskDelay(pdMS_TO_TICKS(5000));
                    state = STATE_INIT;
                    break;
                }
                state = STATE_REGISTER;
                break;

            case STATE_REGISTER:
            	mqttQueueDevice = xQueueCreate(MQTT_QUEUE_LENGTH, MQTT_MESSAGE_SIZE);
				mqttQueuePayment = xQueueCreate(MQTT_QUEUE_LENGTH, MQTT_MESSAGE_SIZE);
				
				if (!mqttQueueDevice || !mqttQueuePayment) {
				    ESP_LOGE(TAG, "Failed to create MQTT queues");
				    vTaskDelete(NULL);
				}
                if (!sim800l_get_imei_to_variable()) {
                    ESP_LOGE(TAG, "Failed to retrieve IMEI");
                } else {
                    ESP_LOGI(TAG, "IMEI: %s", imei);
                }
                state = STATE_SUBSCRIBE;
                break;

            	case STATE_SUBSCRIBE:
				{
				    char topic_device[64];
				    char topic_payment[64];
				
				    snprintf(topic_device, sizeof(topic_device), "device/%s", imei);
				    snprintf(topic_payment, sizeof(topic_payment), "payment/%s", imei);  //полный путь 
				    //snprintf(topic_payment, sizeof(topic_payment), "payment/%.4s", imei + strlen(imei) - 4); // последние 4
				
				    ESP_LOGI(TAG, "Subscribing to topics: %s and %s", topic_device, topic_payment);
				
				    if (!mqtt_subscribe(topic_device) || !mqtt_subscribe(topic_payment)) {
				        ESP_LOGE(TAG, "Subscription failed");
				        vTaskDelay(pdMS_TO_TICKS(5000));
				        state = STATE_INIT;
				        break;
				    }
				
				    state = STATE_START_TASKS;
				    break;
				}

            case STATE_START_TASKS:
			    xTaskCreatePinnedToCore(read_task, "read_task", 10000, NULL, 8, &read_task_handle, 1);
			    xTaskCreatePinnedToCore(read_task_payment_online, "read_task_payment", 8192, NULL, 8, &read_task_payment_handle, 1);
			    xTaskCreatePinnedToCore(publish_task, "publish_task", 12000, NULL, 7, &publish_task_handle, 1);
			    state = STATE_MONITOR;
			break;


            case STATE_MONITOR:
            	mqtt_poll_and_dispatch();
                vTaskDelay(pdMS_TO_TICKS(1000));
                esp_task_wdt_reset();
                break;

            default:
                ESP_LOGE(TAG, "Unknown FSM state!");
                state = STATE_INIT;
                break;
        }
        //sim800l_task_handle = NULL;
    }
}
/*void check_inhibit_on_boot()
{
    bool inhibit_on = load_inhibit_flag();
    if (inhibit_on) {
        ESP_LOGW(TAG, "Inhibit mode ON -> Machine locked");

        gpio_set_level(ENABLE_PIN, 1);
        lcd_set_menu_state(MENU_INHIBIT);

        while (load_inhibit_flag()) {
            vTaskDelay(pdMS_TO_TICKS(1000));
        }

        ESP_LOGI(TAG, "Inhibit OFF -> Machine unlocked");
        gpio_set_level(ENABLE_PIN, 0);
        lcd_set_menu_state(MENU_IDLE);
    } else {
        ESP_LOGI(TAG, "Inhibit mode OFF -> Normal start");
    }
}
*/

extern "C" void app_main()
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);
    
    check_inhibit_on_boot();
    uart_mutex = xSemaphoreCreateMutex();
	if (!uart_mutex) {
	    ESP_LOGE(TAG, "Failed to create UART mutex!");
	    return;
	}
    ESP_LOGI(TAG, "NVS");
    esp_log_level_set("*", ESP_LOG_INFO);
    esp_rom_gpio_pad_select_gpio(GPIO_NUM_14);
    uart_flush(UART_PORT);
    lcd_init();
    load_apn_from_nvs();
    tds_init();
    //init_uart_ict_protocol();
    sim800l_uart_init();
    load_price_from_nvs(); 
    load_filter_from_nvs(date, DATE_BUFFER_SIZE);
    load_saved_language();
    ESP_LOGI(TAG, "coin counter...");
    coin_counter_init();
    ESP_LOGI(TAG, "bill acceptor...");
    //bill_counter_init();
    ESP_LOGI(TAG, "LCD2004...");
    //ESP_ERROR_CHECK(lcd_init());
    vTaskDelay(pdMS_TO_TICKS(350)); 
    esp_task_wdt_reset(); 
    vTaskDelay(pdMS_TO_TICKS(60));
    menu_display();
    control_unit_init();

    ESP_LOGI(TAG, "All systems initialized successfully");
    xTaskCreatePinnedToCore(&LCD_Task, "LCD_task", 10000 , NULL, 6, &lcd_task_handle, 1);
    xTaskCreate(&DHT_task, "DHT_task", 4096, NULL, 2, &dht_task_handle);
    xTaskCreate(&TDS_task, "TDS_task", 4096, NULL, 2, &tds_task_handle); 
    xTaskCreatePinnedToCore(&SIM800L_task, "SIM800L_task", 25000, NULL, 7, &sim800l_task_handle, 1);
	xTaskCreate(bill_acceptor_task, "bill_acceptor_task", 4096, NULL, 11, NULL);
	//xTaskCreate(bill_acceptor_task, "bill_acceptor_task", 4096, NULL, 5, NULL);
}
void setup() {

}
void loop() {
    
}

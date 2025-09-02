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
#include "ota_update.h"
#include "esp_task_wdt.h"
#include "freertos/timers.h"
#include "freertos/semphr.h"
#include "bill_acceptor_ict104u.h"
#include "header/mqtt_manager.h"
#include "wifi_connect.h"
#include "mqtt_manager.h"
#include "esp_netif.h"
#include "esp_event.h"
#include <string.h>


extern EventGroupHandle_t wifi_event_group; // Объявляем, что группа событий существует
extern const int WIFI_CONNECTED_BIT;
extern const int WIFI_FAIL_BIT;



volatile bool terminate_transaction_error_task = false;


extern volatile bool motor_failure;
extern volatile bool bill_jam;
extern volatile bool bill_acceptor_inhibit_status;
extern volatile bool bill_sensor_problem;
extern volatile bool bill_stacker_open_problem;


extern volatile bool ota_requested;

volatile bool terminate_read_task = false; 
volatile bool terminate_read_task_payment = false;
volatile bool terminate_publish_task = false;
volatile bool terminate_sim800l_task = false;

TaskHandle_t transaction_error_task_handle = NULL;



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
QueueHandle_t mqttQueueTransactionError = NULL;
SemaphoreHandle_t uart_mutex;


int retry_count;

static int pending_tx_retry_count = 0;


extern volatile bool start_pressed;
extern volatile int g_sim800_signal_dbm;

TaskHandle_t sim800l_task_handle = NULL;
TaskHandle_t read_task_handle = NULL;
TaskHandle_t publish_task_handle = NULL;
TaskHandle_t read_task_payment_handle = NULL;

/*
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
*/



typedef enum {
    STATE_START,
    STATE_SIM_UART_INIT,
    STATE_SIM_GET_IMEI,
    STATE_WIFI_CONNECT,
    STATE_MQTT_CONNECT,
    STATE_SUCCESS,
    STATE_FAILURE,
    STATE_WAIT_AND_RETRY
} network_init_state_t;


#define MAX_RETRIES 5
#define RETRY_DELAY_MS 5000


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
//extern int sum_totalcash;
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


void uart_parse_uart(void *pvParameter){


}


void LCD_Task(void *pvParameter) {
	int minutes_of_updates = 0;
    while (1) {
        if (terminate_lcd_task) {
            ESP_LOGI("LCD_Task", "Shutting down...");
            lcd_task_handle = NULL;
            vTaskDelete(NULL);
        }
        volatile int coins     = coin_counter_get_total();
        //Pulse Mode
	    //volatile int banknotes = bill_counter_get_total();

        //ICT104U Mode
	    volatile int banknotes = get_ict104u_total_bills();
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

/*void read_task(void *pvParameter) {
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
    }
}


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
    }
}*/


void publish_task(void *pvParameter)
{
	//esp_task_wdt_reset();
    while (true)
    {
		if (bill_jam) {
			strcpy(status, "bill_jam");
		}else if (bill_sensor_problem) {
			strcpy(status, "bill_sensor_problem");
		}else if (bill_acceptor_inhibit_status) {
			strcpy(status, "bill_inhibit_status");
		}else if(bill_stacker_open_problem){
			strcpy(status, "bill_stacker_open");
		}else if(motor_failure){
			strcpy(status, "motor_failure");
		}
		else {
			strcpy(status, "none");
		}

        const TickType_t publishDelayMs = 15000;
        
        if (wifi_mqtt_is_connected()) {
            char *pending_tx = load_first_transaction_from_queue();
            if (pending_tx) {
                ESP_LOGI(TAG, "Найдена транзакция в очереди, попытка отправки #%d: %s", pending_tx_retry_count + 1, pending_tx);
                const char *publish_topic;

                if (strstr(pending_tx, "\"aquabox\"") != NULL) {
                    publish_topic = MQTT_TRANSACTION_TOPIC;
                } else {
                    publish_topic = MQTT_ENCASHMENT_TOPIC;
                }

                ESP_LOGI(TAG, "Сообщение определено для топика: %s", publish_topic);
                if (wifi_mqtt_publish(publish_topic, pending_tx, 0) == ESP_OK) {
                    ESP_LOGI(TAG, "Сообщение успешно отправлено. Удаляем из очереди.");
                    delete_first_transaction_from_queue();
                    pending_tx_retry_count = 0;
                } else {
                    pending_tx_retry_count++;
                    ESP_LOGE(TAG, "Не удалось отправить сообщение. Количество попыток: %d.", pending_tx_retry_count);

                    if (pending_tx_retry_count >= 1) {
                         ESP_LOGE(TAG, "Сообщение удалено из очереди после %d неудачных попыток", pending_tx_retry_count);
                         delete_first_transaction_from_queue();
                         pending_tx_retry_count = 0;
                    }
                }

                free(pending_tx);
                vTaskDelay(pdMS_TO_TICKS(2000));
            }
        }
                /*if (wifi_mqtt_is_connected()) {
                    char *pending_tx = load_first_transaction_from_queue();
                    if (pending_tx) {
                        ESP_LOGI(TAG, "Найдена транзакция, попытка отправки #%d: %s", pending_tx_retry_count + 1, pending_tx);

                        if (wifi_mqtt_publish(MQTT_TRANSACTION_TOPIC, pending_tx, 0) == ESP_OK) {

                            ESP_LOGI(TAG, "Транзакция успешно отправлена. Удаляем из очереди.");
                            delete_first_transaction_from_queue();
                            pending_tx_retry_count = 0;
                        } else {
                            pending_tx_retry_count++;
                            ESP_LOGE(TAG, "Не удалось отправить транзакцию. Количество попыток: %d.", pending_tx_retry_count);


                            if (pending_tx_retry_count >= 1) {
                                 ESP_LOGE(TAG, "Транзакция удалена из очереди после %d неудачных попыток", pending_tx_retry_count);
                                 delete_first_transaction_from_queue();
                                 pending_tx_retry_count = 0;
                            }
                        }
                        free(pending_tx);
                        vTaskDelay(pdMS_TO_TICKS(2000));
                    }
                }*/
        /*if (wifi_mqtt_is_connected()){
        	char *pending_tx = load_first_transaction_from_queue();
        	if(pending_tx){
        		ESP_LOGI(TAG, "Найдена транзакция, отправка: %s", pending_tx);

        		if(wifi_mqtt_publish(MQTT_TRANSACTION_TOPIC, pending_tx, 1)){
        			ESP_LOGI(TAG, "Транзакция отправлена, удаляем из очереди.");

        			delete_first_transaction_from_queue();
        		}
        		else{
        			ESP_LOGW(TAG, "Ошибка в отправке транзакции");
        		}
        		free(pending_tx);
        	}
        }*/
        ////Все правильно!!!!!!
        /*char *pending_tx = load_first_transaction_from_queue();

        if (pending_tx) {
            char topic_buf[64];
            snprintf(topic_buf, sizeof(topic_buf), "%s", MQTT_TRANSACTION_TOPIC);

            if (mqtt_publish(topic_buf, pending_tx)) {
                ESP_LOGI(TAG, "SUCCESS: Transaction confirmed. Deleting from queue.");
                delete_first_transaction_from_queue();
                pending_tx_retry_count = 0;
            } else {
                pending_tx_retry_count++;
                ESP_LOGE(TAG, "FAILURE: Transaction publish failed. Attempt #%d.", pending_tx_retry_count);

                if (pending_tx_retry_count >= 2) {
                     ESP_LOGE(TAG, "Transaction deleted from queue after %d failed attempts to unblock others.", pending_tx_retry_count);
                     delete_first_transaction_from_queue();
                     pending_tx_retry_count = 0;
                }
            }

            free(pending_tx);
            vTaskDelay(pdMS_TO_TICKS(5000));
            continue;
        } else {
            pending_tx_retry_count = 0;
        }*/
        
        //g_sim800_signal_dbm = sim800_quality_of_signal();
        int coins_count = coin_counter_get_total();
        //Pulse Mode
        //volatile int banknotes_count = bill_counter_get_total();

        //ICT104U Mode
        volatile int banknotes_count = get_ict104u_total_bills();
        new_total = coins_count + banknotes_count;

        float sold_litres = (litres_price > 0) ? (float)total_cash / litres_price : 0.0f;
        //esp_task_wdt_reset();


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
        //esp_task_wdt_reset();

        if (needed <= 0) {
            ESP_LOGE(TAG, "Error calculating JSON size.");
            vTaskDelay(pdMS_TO_TICKS(publishDelayMs));
            continue;
        }
		//esp_task_wdt_reset();
        char *json_data = (char *)malloc(needed + 1);
        if (!json_data) {
            ESP_LOGE(TAG, "Failed to allocate memory for JSON data.");
            vTaskDelay(pdMS_TO_TICKS(publishDelayMs));
            continue;
        }
		//esp_task_wdt_reset();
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
        //esp_task_wdt_reset();
        ESP_LOGI(TAG, "Publishing data: %s", json_data);
        char topic_buf[32];                            
		snprintf(topic_buf, sizeof(topic_buf), "%s%s",  MQTT_ONLINE_TOPIC, imei);

		if(wifi_mqtt_publish(topic_buf, json_data, 0) != ESP_OK){
			ESP_LOGE(TAG, "Отправка не удалась");
		}
        /*if (mqtt_publish(topic_buf, json_data)) {
            ESP_LOGI(TAG, "Data published successfully.");
        } else {
            ESP_LOGE(TAG, "Failed to publish data.");
        }*/
        free(json_data);
        /*if (new_total > 0 && start_pressed) { //&& start_pressed
            send_transaction_message_once();
            start_pressed = false;
        }*/

        if (terminate_publish_task) {
                    ESP_LOGI(TAG, "publish shutting down");
                    publish_task_handle = NULL;
                    vTaskDelete(NULL);
                }
        //send_heartbeat_message();
        
        vTaskDelay(pdMS_TO_TICKS(publishDelayMs));
    }

    vTaskDelete(NULL);
    //esp_task_wdt_reset();
}


/*
void SIM800L_task(void *pvParameter)
{
    esp_task_wdt_reset();
    vTaskDelay(pdMS_TO_TICKS(2000));
    //bool is_first_run = true;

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
        if (terminate_sim800l_task) {
            ESP_LOGI(TAG, "sim800l_task shutting down gracefully...");
            sim800l_task_handle = NULL;
            vTaskDelete(NULL);
        }
        esp_task_wdt_reset();

        switch (state) {
            case STATE_INIT:
                vTaskDelay(pdMS_TO_TICKS(2000));
                startAttemptTime = xTaskGetTickCount();
                state = STATE_SIM800L_INIT;
                break;

            case STATE_SIM800L_INIT:
                ESP_LOGI(TAG, "STATE: Initializing SIM800L...");
                if (!sim800l_init()) {
                    ESP_LOGE(TAG, "SIM800L init failed, retrying...");
                    vTaskDelay(pdMS_TO_TICKS(5000));
                    state = STATE_INIT;
                    break;
                }
                ESP_LOGI(TAG, "STATE: SIM800L is ready. Getting IMEI before any MQTT activity.");
                if (!sim800l_get_imei_to_variable()) {
                    ESP_LOGE(TAG, "Failed to retrieve IMEI, retrying...");
                    vTaskDelay(pdMS_TO_TICKS(5000));
                    state = STATE_INIT;
                    break;
                }
                ESP_LOGI(TAG, "STATE: IMEI received: %s. Proceeding to MQTT connect.", imei);
                state = STATE_MQTT_CONNECT;
                startAttemptTime = xTaskGetTickCount();
                break;

            case STATE_MQTT_CONNECT:
                ESP_LOGI(TAG, "STATE: Connecting to MQTT broker...");
                if (!mqtt_connect()) {
                    ESP_LOGE(TAG, "MQTT connect failed, retrying...");
                    vTaskDelay(pdMS_TO_TICKS(5000));
                    state = STATE_INIT; // Начать сначала
                    break;
                }
                state = STATE_SUBSCRIBE;
                break;


            case STATE_SUBSCRIBE:
            {
                char topic_command[64];
                char topic_payment[64];

                snprintf(topic_command, sizeof(topic_command), "command/%s", imei);
                snprintf(topic_payment, sizeof(topic_payment), "payment/%s", imei);

                ESP_LOGI(TAG, "STATE: Subscribing to topics: %s and %s", topic_command, topic_payment);

                if (!mqtt_subscribe(topic_command) || !mqtt_subscribe(topic_payment)) {
                    ESP_LOGE(TAG, "Subscription failed, retrying...");
                    vTaskDelay(pdMS_TO_TICKS(5000));
                    state = STATE_INIT;
                    break;
                }

                state = STATE_START_TASKS;
                break;
            }

            case STATE_START_TASKS:
                ESP_LOGI(TAG, "STATE: Starting worker tasks (read/publish)...");

                if (mqttQueueDevice == NULL) mqttQueueDevice = xQueueCreate(MQTT_QUEUE_LENGTH, MQTT_MESSAGE_SIZE);
                if (mqttQueuePayment == NULL) mqttQueuePayment = xQueueCreate(MQTT_QUEUE_LENGTH, MQTT_MESSAGE_SIZE);

                if (!mqttQueueDevice || !mqttQueuePayment) {
                    ESP_LOGE(TAG, "Fatal: Failed to create MQTT queues");
                    vTaskDelete(NULL);
                }

                if (read_task_handle == NULL) {
                    xTaskCreatePinnedToCore(read_task, "read_task", 10000, NULL, 8, &read_task_handle, 1);
                }
                if (read_task_payment_handle == NULL) {
                    xTaskCreatePinnedToCore(read_task_payment_online, "read_task_payment_online", 8192, NULL, 8, &read_task_payment_handle, 1);
                }
                if (publish_task_handle == NULL) {
                    xTaskCreatePinnedToCore(publish_task, "publish_task", 12000, NULL, 7, &publish_task_handle, 1);
                }
                state = STATE_MONITOR;
                break;

            case STATE_MONITOR:
                // В этом состоянии просто циклически опрашиваем UART на предмет входящих данных
                mqtt_poll_and_dispatch();
                vTaskDelay(pdMS_TO_TICKS(200)); // Небольшая задержка, чтобы не загружать процессор
                esp_task_wdt_reset();
                break;

            default:
                ESP_LOGE(TAG, "Unknown FSM state! Resetting...");
                state = STATE_INIT;
                break;
        }
    }*/
    /*while (1) {
        if (terminate_sim800l_task) {
            ESP_LOGI(TAG, "sim800l_task shutting down gracefully...");
            sim800l_task_handle = NULL; 
            vTaskDelete(NULL);
        }
        esp_task_wdt_reset();

        switch (state) {
            case STATE_INIT:
            	if (!is_first_run) {
            		stop_worker_tasks_and_queues();
            	}
            	is_first_run = false;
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
				//mqttQueueTransactionError = xQueueCreate(MQTT_QUEUE_LENGTH, MQTT_MESSAGE_SIZE);
				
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
				    char topic_command[64];
				    char topic_payment[64];
				
				    snprintf(topic_command, sizeof(topic_command), "command/%s", imei);
				    snprintf(topic_payment, sizeof(topic_payment), "payment/%s", imei);  //полный путь 
				    //snprintf(topic_payment, sizeof(topic_payment), "payment/%.4s", imei + strlen(imei) - 4); // последние 4
				
				    ESP_LOGI(TAG, "Subscribing to topics: %s and %s", topic_command, topic_payment);
				
				    if (!mqtt_subscribe(topic_command) || !mqtt_subscribe(topic_payment)) {
				        ESP_LOGE(TAG, "Subscription failed");
				        vTaskDelay(pdMS_TO_TICKS(5000));
				        state = STATE_INIT;
				        break;
				    }
				
				    state = STATE_START_TASKS;
				    break;
				}

            case STATE_START_TASKS:
            	ESP_LOGI(TAG, "Resetting termination flags before starting tasks...");
            	terminate_read_task = false;
                terminate_read_task_payment = false;
            	terminate_publish_task = false;
            	terminate_transaction_error_task = false;
			    xTaskCreatePinnedToCore(read_task, "read_task", 10000, NULL, 8, &read_task_handle, 1);
			    xTaskCreatePinnedToCore(read_task_payment_online, "read_task_payment_online", 8192, NULL, 8, &read_task_payment_handle, 1);
			    xTaskCreatePinnedToCore(publish_task, "publish_task", 12000, NULL, 7, &publish_task_handle, 1);
			    state = STATE_MONITOR;
			break;


            case STATE_MONITOR:
            	mqtt_poll_and_dispatch();
                vTaskDelay(pdMS_TO_TICKS(100));
                esp_task_wdt_reset();
                break;

            default:
                ESP_LOGE(TAG, "Unknown FSM state!");
                state = STATE_INIT;
                break;
        }
    }*/
//}


/*void WIFI_task(void *pvParameters)
{
    network_init_state_t state = STATE_START;
    network_init_state_t state_before_retry = STATE_START;

    while (state != STATE_SUCCESS && state != STATE_FAILURE) {
        switch (state) {
            case STATE_START:
                ESP_LOGI(TAG, "FSM: Начало инициализации...");
                retry_count = 0;
                state = STATE_SIM_UART_INIT;
                break;

            case STATE_SIM_UART_INIT:
                ESP_LOGI(TAG, "FSM: Инициализация UART для SIM800L...");
                sim800l_uart_init();
                state = STATE_SIM_GET_IMEI;
                break;

            case STATE_SIM_GET_IMEI:
                ESP_LOGI(TAG, "FSM: Попытка #%d получения IMEI...", retry_count + 1);
                if (sim800l_get_imei_and_shutdown(imei, sizeof(imei))) {
                    ESP_LOGI(TAG, "FSM: IMEI успешно получен: %s", imei);
                    retry_count = 0;
                    state = STATE_WIFI_CONNECT;
                } else {
                    ESP_LOGE(TAG, "FSM: Не удалось получить IMEI.");
                    retry_count++;
                    state_before_retry = STATE_SIM_GET_IMEI;
                    state = STATE_WAIT_AND_RETRY;
                }
                break;

            case STATE_WIFI_CONNECT:
                            ESP_LOGI(TAG, "FSM: Запуск процесса подключения к Wi-Fi...");
                            wifi_start_connecting(); // Просто даем команду
                            state = STATE_SUCCESS; // Сразу переходим к запуску задач
                            break;
            case STATE_WIFI_CONNECT:
                 ESP_LOGI(TAG, "FSM: Попытка #%d подключения к Wi-Fi...", retry_count + 1);

                 // ИСПОЛЬЗУЕМ НОВУЮ, БЕЗОПАСНУЮ ДЛЯ ПОВТОРЕНИЯ ФУНКЦИЮ
                 if (wifi_connect_sta() == ESP_OK) {
                     ESP_LOGI(TAG, "FSM: Wi-Fi успешно подключен.");
                     retry_count = 0;
                     state = STATE_MQTT_CONNECT;
                 } else {
                     ESP_LOGE(TAG, "FSM: Не удалось подключиться к Wi-Fi.");
                     retry_count++;
                     state_before_retry = STATE_WIFI_CONNECT;
                     state = STATE_WAIT_AND_RETRY;
                 }
                break;
            case STATE_WIFI_CONNECT:
                ESP_LOGI(TAG, "FSM: Попытка #%d подключения к Wi-Fi...", retry_count + 1);
                if (wifi_init_sta() == ESP_OK) {
                    ESP_LOGI(TAG, "FSM: Wi-Fi успешно подключен.");
                    retry_count = 0;
                    state = STATE_MQTT_CONNECT;
                } else {
                    ESP_LOGE(TAG, "FSM: Не удалось подключиться к Wi-Fi.");
                    retry_count++;
                    state_before_retry = STATE_WIFI_CONNECT;
                    state = STATE_WAIT_AND_RETRY;
                }
                break;

            case STATE_MQTT_CONNECT:
                ESP_LOGI(TAG, "FSM: Попытка #%d подключения к MQTT брокеру...", retry_count + 1);
                if (wifi_mqtt_init(imei) == ESP_OK) {
                    ESP_LOGI(TAG, "FSM: MQTT клиент успешно запущен.");
                    vTaskDelay(pdMS_TO_TICKS(2000));
                    state = STATE_SUCCESS;
                } else {
                    ESP_LOGE(TAG, "FSM: Не удалось запустить MQTT клиент.");
                    retry_count++;
                    state_before_retry = STATE_MQTT_CONNECT;
                    state = STATE_WAIT_AND_RETRY;
                }
                break;

            case STATE_WAIT_AND_RETRY:
                if (retry_count >= MAX_RETRIES) {
                    ESP_LOGE(TAG, "FSM: Превышено максимальное количество попыток (%d).", MAX_RETRIES);
                    state = STATE_FAILURE;
                } else {
                    ESP_LOGI(TAG, "FSM: Ожидание %d мс перед повторной попыткой...", RETRY_DELAY_MS);
                    vTaskDelay(pdMS_TO_TICKS(RETRY_DELAY_MS));
                    state = state_before_retry;
                }
                break;

            default:
                ESP_LOGE(TAG, "FSM: Неизвестное состояние! Сброс.");
                state = STATE_START;
                break;
        }
    }


    if (state == STATE_SUCCESS) {
        ESP_LOGI(TAG, "--- Сетевая инициализация успешно завершена ---");
        xTaskCreatePinnedToCore(publish_task, "publish_task", 12000, NULL, 7, &publish_task_handle, 1);

    } else { // state == STATE_FAILURE
        ESP_LOGE(TAG, "--- Сетевая инициализация провалена. Перезагрузка устройства через 10 секунд. ---");
        vTaskDelay(pdMS_TO_TICKS(10000));
        esp_restart();
    }

    vTaskDelete(NULL);
}*/

void WIFI_task(void *pvParameters)
{
    network_init_state_t state = STATE_START;
    network_init_state_t state_before_retry = STATE_START;

    while (true) { // Бесконечный цикл, FSM будет работать постоянно
        switch (state) {
            case STATE_START: {
                ESP_LOGI(TAG, "FSM: Начало инициализации сетевых компонентов...");
                retry_count = 0;
                state = STATE_SIM_UART_INIT;
                break;
            }

            case STATE_SIM_UART_INIT: {
                ESP_LOGI(TAG, "FSM: Инициализация UART для SIM800L...");
                sim800l_uart_init(); // Перенесите вызов, если он нужен здесь
                state = STATE_SIM_GET_IMEI;
                break;
            }

            case STATE_SIM_GET_IMEI: {
                ESP_LOGI(TAG, "FSM: Попытка #%d получения IMEI...", retry_count + 1);
                if (sim800l_get_imei_and_shutdown(imei, sizeof(imei))) { // Убедитесь, что эта функция корректно работает
                    ESP_LOGI(TAG, "FSM: IMEI успешно получен: %s", imei);
                    retry_count = 0;
                    state = STATE_WIFI_CONNECT;
                } else {
                    ESP_LOGE(TAG, "FSM: Не удалось получить IMEI.");
                    retry_count++;
                    state_before_retry = STATE_SIM_GET_IMEI;
                    state = STATE_WAIT_AND_RETRY;
                }
                break;
            }

            case STATE_WIFI_CONNECT: {
                ESP_LOGI(TAG, "FSM: Запуск процесса подключения к Wi-Fi и ожидание IP...");
                wifi_start_connecting(); // Запускаем процесс подключения Wi-Fi

                // Ждем либо успешного подключения, либо слишком много неудачных попыток
                EventBits_t bits = xEventGroupWaitBits(wifi_event_group,
                                                       WIFI_CONNECTED_BIT | WIFI_FAIL_BIT,
                                                       pdTRUE, // Сбросить биты после чтения
                                                       pdFALSE, // Не дожидаться, пока оба бита будут установлены
                                                       portMAX_DELAY); // Ждать бесконечно

                if (bits & WIFI_CONNECTED_BIT) {
                    ESP_LOGI(TAG, "FSM: Wi-Fi успешно подключен.");
                    retry_count = 0;
                    state = STATE_MQTT_CONNECT;
                } else if (bits & WIFI_FAIL_BIT) {
                    ESP_LOGE(TAG, "FSM: Не удалось подключиться к Wi-Fi после многих попыток.");
                    // Здесь мы не увеличиваем retry_count, так как обработчик событий Wi-Fi уже управляет этим.
                    // Мы просто снова пытаемся установить соединение, если FSM возвращается в это состояние.
                    state_before_retry = STATE_WIFI_CONNECT;
                    state = STATE_WAIT_AND_RETRY; // Переходим к ожиданию и повторной попытке
                }
                break;

            }
/*
            case STATE_MQTT_CONNECT: {
                ESP_LOGI(TAG, "FSM: Попытка #%d подключения к MQTT брокеру...", retry_count + 1);
                if (wifi_mqtt_init(imei) == ESP_OK) { // Запускаем MQTT клиент
                    ESP_LOGI(TAG, "FSM: MQTT клиент запущен. Ожидание подключения...");
                    // Ждем, пока MQTT не подключится.
                    // Здесь можно использовать какой-то механизм ожидания от mqtt_manager,
                    // например, флаг и задержку.
                    // Для простоты, пока просто ждем некоторое время и проверяем статус.
                    vTaskDelay(pdMS_TO_TICKS(5000)); // Даем время MQTT для подключения
                    if (wifi_mqtt_is_connected()) {
                        ESP_LOGI(TAG, "FSM: MQTT клиент успешно подключен.");
                        retry_count = 0;
                        state = STATE_SUCCESS;
                    } else {
                        ESP_LOGE(TAG, "FSM: MQTT клиент не подключился после ожидания.");
                        retry_count++;
                        state_before_retry = STATE_MQTT_CONNECT;
                        state = STATE_WAIT_AND_RETRY;
                    }
                } else {
                    ESP_LOGE(TAG, "FSM: Не удалось запустить MQTT клиент.");
                    retry_count++;
                    state_before_retry = STATE_MQTT_CONNECT;
                    state = STATE_WAIT_AND_RETRY;
                }
                break;

            }

            case STATE_SUCCESS: {
                ESP_LOGI(TAG, "--- Сетевая инициализация успешно завершена ---");
                // Запускаем задачи, которые зависят от сети
                if (publish_task_handle == NULL) { // Запускаем только один раз
                    xTaskCreatePinnedToCore(publish_task, "publish_task", 12000, NULL, 7, &publish_task_handle, 1);
                }
                // Теперь WIFI_task может просто контролировать состояние,
                // или перейти в неактивное состояние.
                // Для этого примера, будем просто ждать и проверять статус.
                while (true) {
                    vTaskDelay(pdMS_TO_TICKS(10000)); // Периодически проверяем статус
                    if (!is_wifi_connected() || !wifi_mqtt_is_connected()) {
                        ESP_LOGW(TAG, "WIFI или MQTT отключились. Повторная инициализация сетевых служб.");
                        state = STATE_WIFI_CONNECT; // Или STATE_MQTT_CONNECT, если Wi-Fi еще жив
                        break; // Выходим из внутреннего цикла для перезапуска FSM
                    }
                }
                break;

            }*/

            case STATE_MQTT_CONNECT: {
                            ESP_LOGI(TAG, "FSM: Попытка #%d подключения к MQTT...", retry_count + 1);

                            if (mqtt_manager_init_and_start(imei) != ESP_OK) {
                                ESP_LOGE(TAG, "FSM: Критическая ошибка запуска MQTT.");
                                state_before_retry = STATE_MQTT_CONNECT;
                                state = STATE_WAIT_AND_RETRY;
                                retry_count++;
                                break;
                            }

                            ESP_LOGI(TAG, "FSM: Ожидание сигнала от MQTT клиента...");
                            EventGroupHandle_t mqtt_events = mqtt_manager_get_event_group();

                            EventBits_t bits = xEventGroupWaitBits(mqtt_events,
                                                                   MQTT_CONNECTED_BIT | MQTT_FAIL_BIT,
                                                                   pdTRUE, pdFALSE, pdMS_TO_TICKS(20000));

                            if (bits & MQTT_CONNECTED_BIT) {
                                ESP_LOGI(TAG, "FSM: MQTT успешно подключен.");
                                retry_count = 0;
                                state = STATE_SUCCESS;
                            } else {
                                ESP_LOGE(TAG, "FSM: MQTT не подключился.");
                                mqtt_manager_stop();
                                state_before_retry = STATE_MQTT_CONNECT;
                                state = STATE_WAIT_AND_RETRY;
                                retry_count++;
                            }
                            break;
                        }

                        case STATE_SUCCESS: {
                            ESP_LOGI(TAG, "--- СЕТЬ ГОТОВА К РАБОТЕ ---");

                            if (publish_task_handle == NULL) {
                                xTaskCreatePinnedToCore(publish_task, "publish_task", 12000, NULL, 7, &publish_task_handle, 1);
                            }

                            QueueHandle_t msg_queue = mqtt_manager_get_message_queue();
                            mqtt_message_t msg;
                            char topic_command[64], topic_payment[64];
                            snprintf(topic_command, sizeof(topic_command), "command/%s", imei);
                            snprintf(topic_payment, sizeof(topic_payment), "payment/%s", imei);

                            // --- Главный цикл мониторинга и обработки ---
                            while (true) {
                                // Эффективно ждем сообщения 1 секунду. Если придет раньше - проснемся.
                                // Если нет - просто проверим статус соединения.
                                if (xQueueReceive(msg_queue, &msg, pdMS_TO_TICKS(1000)) == pdTRUE) {
                                    // Сообщение получено! Обрабатываем.
                                    if (strcmp(msg.topic, topic_command) == 0) {
                                        parse_incoming_json(msg.payload);
                                    } else if (strcmp(msg.topic, topic_payment) == 0) {
                                        parse_incoming_payment(msg.payload);
                                    }
                                    // Освобождаем память, которую выделил для нас mqtt_manager.
                                    free(msg.topic);
                                    free(msg.payload);
                                }

                                // Проверяем статус соединения.
                                if (!wifi_mqtt_is_connected()) {
                                    ESP_LOGW(TAG, "Обнаружено отключение! Перезапуск сетевого стека...");

                                    if (publish_task_handle) { vTaskDelete(publish_task_handle); publish_task_handle = NULL; }

                                    mqtt_manager_stop();

                                    state = is_wifi_connected() ? STATE_MQTT_CONNECT : STATE_WIFI_CONNECT;
                                    break; // Выход из while(true) для перехода в новое состояние FSM.
                                }
                            }
                            break;
                        }

            case STATE_FAILURE: {
                ESP_LOGE(TAG, "--- Сетевая инициализация провалена. Перезагрузка устройства через 10 секунд. ---");
                vTaskDelay(pdMS_TO_TICKS(10000));
                esp_restart();
                break;

            }

            case STATE_WAIT_AND_RETRY: {
                if (retry_count >= MAX_RETRIES) {
                    ESP_LOGE(TAG, "FSM: Превышено максимальное количество попыток (%d).", MAX_RETRIES);
                    state = STATE_FAILURE;
                } else {
                    ESP_LOGI(TAG, "FSM: Ожидание %d мс перед повторной попыткой... (попытка %d)", RETRY_DELAY_MS, retry_count);
                    vTaskDelay(pdMS_TO_TICKS(RETRY_DELAY_MS));
                    state = state_before_retry;
                }
                break;
            }
            default: {
                ESP_LOGE(TAG, "FSM: Неизвестное состояние! Сброс.");
                state = STATE_START;
                break;
            }
        }
    }
    vTaskDelete(NULL);
}

extern "C" void app_main()
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);
    //ESP_ERROR_CHECK(nvs_flash_init());

    sum_totalcash = load_sum_totalcash();
    //delete_first_transaction_from_queue();
    ESP_LOGI(TAG, "Initial sum_totalcash loaded from NVS: %d", sum_totalcash);

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    check_inhibit_on_boot();
    uart_mutex = xSemaphoreCreateMutex();
	if (!uart_mutex) {
	    ESP_LOGE(TAG, "Failed to create UART mutex!");
	    return;
	}
    ESP_LOGI(TAG, "NVS");
    esp_log_level_set("*", ESP_LOG_INFO);
    esp_rom_gpio_pad_select_gpio(GPIO_NUM_14);
    //uart_flush(UART_PORT);
    //sim800l_uart_init();
    //sim800l_init();
    load_apn_from_nvs();
    tds_init();
    load_price_from_nvs(); 
    load_filter_from_nvs(date, DATE_BUFFER_SIZE);
    load_saved_language();
    ESP_LOGI(TAG, "coin counter...");
    coin_counter_init();
    ESP_LOGI(TAG, "bill acceptor...");
    //bill_counter_init();
    ESP_LOGI(TAG, "LCD2004...");
    ESP_ERROR_CHECK(lcd_init());
    menu_display();
    control_unit_init();

    //wifi_driver_init();
    wifi_driver_init_and_handlers();

    ESP_LOGI(TAG, "All systems initialized successfully");
    xTaskCreatePinnedToCore(WIFI_task, "WIFI_task", 10000, NULL, 10, NULL, 1);
    xTaskCreatePinnedToCore(&LCD_Task, "LCD_task", 10000 , NULL, 6, &lcd_task_handle, 1);
    xTaskCreate(&DHT_task, "DHT_task", 4096, NULL, 2, &dht_task_handle);
    xTaskCreate(&TDS_task, "TDS_task", 4096, NULL, 2, &tds_task_handle); 
    //xTaskCreatePinnedToCore(&SIM800L_task, "SIM800L_task", 20000, NULL, 7, &sim800l_task_handle, 1);
    //xTaskCreatePinnedToCore(publish_task, "pubNULLlish_task", 12000, NULL, 7, &publish_task_handle, 1);
	xTaskCreate(bill_acceptor_task, "bill_acceptor_task", 4096, NULL, 9, NULL);
	//xTaskCreate(bill_acceptor_task, "bill_acceptor_task", 4096, NULL, 5, NULL);
}


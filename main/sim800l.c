#include "sim800l.h"
#include "cJSON.h"
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "lcd.h"
#include "control_unit.h"
#include "bill_acceptor.h"
#include "sim800l.h"
#include "driver/gpio.h"
#include "ota_update.h"
#include "freertos/semphr.h"
#include "bill_acceptor_ict104u.h"
#include "header/mqtt_manager.h"
#include "esp_system.h"
#include "bill_acceptor_ict104u.h"

extern bill_acceptor_state_t current_state;

volatile payment_source_t current_payment_source = PAYMENT_SOURCE_UNDEFINED;
volatile int session_ewallet_amount = 0;


extern QueueHandle_t event_queue;
int new_calib_factor;


#define QUEUE_NAMESPACE "tx_queue"
#define MAX_QUEUE_SLOTS 20

char transaction_id[50] = {0};

extern float dispensed_liters;

volatile bool ota_requested = false;
SemaphoreHandle_t sim800_mutex = NULL; 

int added_cash;

extern TaskHandle_t water_system_task_handle;
extern TaskHandle_t tds_task_handle ;
extern TaskHandle_t dht_task_handle ;
extern TaskHandle_t lcd_task_handle ;

extern volatile bool terminate_lcd_task;
extern volatile bool terminate_dht_task;
extern volatile bool terminate_tds_task;
extern volatile bool terminate_water_system_task;

extern volatile bool terminate_read_task ; 
extern volatile bool terminate_read_task_payment ;
extern volatile bool terminate_publish_task;
extern volatile bool terminate_sim800l_task;
extern bool ozon_allowed;
extern TimerHandle_t inactivity_timer;
//int  = imei;

#define TOPIC_SIZE 128
#define MQTT_QUEUE_LENGTH 50
#define MQTT_MESSAGE_SIZE 1024

extern QueueHandle_t mqttQueueDevice;
extern QueueHandle_t mqttQueuePayment;
extern QueueHandle_t mqttQueueTransactionError;

extern TaskHandle_t sim800l_task_handle;
extern TaskHandle_t read_task_handle;
extern TaskHandle_t publish_task_handle;
extern TaskHandle_t read_task_payment_handle;

int count_fail_publish = 0;
volatile int g_sim800_signal_dbm = -120;

extern TimerHandle_t mqtt_watchdog_timer;
extern int CALIBRATION_FACTOR;
#define MQTT_TOPIC "devices"
#define MQTT_TRANSACTION_PUBACK "transaction_puback"
#define MQTT_TRANSACTION_TOPIC "transaction"
#define MQTT_ONLINE_TOPIC "device/"
#define MQTT_ENCASHMENT_TOPIC "encashment"

#define NVS_NAMESPACE "aquabox"
#define NVS_NAMESPACE1 "storage"
#define NVS_KEY "litres_price"
#define NVS_KEY_FILTER "filter_date"
#define NVS_KEY_LANGUAGE "interface_lang"
#define NVS_TRANSACTION "transaction"
extern TimerHandle_t payment_refresh_timer;
extern volatile int manual_added_cash;
extern volatile int deposit_cash; 
extern int spent_cash; 
extern volatile int new_total;
static const char *TAG = "SIM800L_MQTT";
extern int status_atm;
extern volatile int total_cash;
extern float sold_litres;
extern volatile int new_total;
char imei[16]; 
char last_4_digits[5]; 
bool transaction_sent = false;
bool encashment_sent = false;
int sum_totalcash = 0; 
extern int litres_price;
extern char current_language[3];
char apn[32]  = {0};
char apn_user[32] = {0};
char apn_pass[32] = {0};


#define NVS_QUEUE_KEY "tx_queue"
//extern uzs_nominal_t uz_bills;

void send_at_command(const char *command, char *response, int response_size, int timeout_ms, const char *expected_response);

void send_transaction_message_once() {
    if (!transaction_sent) {
        send_transaction_message();
        transaction_sent = true; 
    }
}
void reset_transaction_sent_flag(void) {
    transaction_sent = false;
    ESP_LOGI(TAG, "Флаг отправки транзакции сброшен для новой сессии.");
}

bool sim800l_get_imei_and_shutdown(char* imei_buffer, size_t buffer_size)
{
    char response[256];

    ESP_LOGI(TAG, "Включаем SIM800L для получения IMEI...");

    int retries = 10;
    bool ready = false;
    while(retries-- > 0) {
        send_at_command("AT", response, sizeof(response), 1000, "OK");
        if(strstr(response, "OK")) {
            ready = true;
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }

    if (!ready) {
        ESP_LOGE(TAG, "SIM800L не отвечает на AT-команды.");
        return false;
    }


    send_at_command("ATE0", response, sizeof(response), 1000, "OK");


    if (!sim800l_get_imei_to_variable()) {
        ESP_LOGE(TAG, "Не удалось получить IMEI.");
        return false;
    }

    strncpy(imei_buffer, imei, buffer_size - 1);
    imei_buffer[buffer_size - 1] = '\0';

    ESP_LOGI(TAG, "IMEI получен: %s. Отключаем модем.", imei_buffer);

    send_at_command("AT+CFUN=0", response, sizeof(response), 5000, "OK");

    // Если у вас есть пин управления питанием, можно полностью его выключить.
    // gpio_set_level(POWER_ENABLE_PIN, 0);

    return true;
}

static inline void uart_lock  (void) { xSemaphoreTakeRecursive(sim800_mutex, portMAX_DELAY); }
static inline void uart_unlock(void) { xSemaphoreGiveRecursive(sim800_mutex); }


static inline int sim800_write(const void *buf, size_t len)
{
    uart_lock();
    int r = uart_write_bytes(UART_PORT, buf, len);
    uart_unlock();
    return r;
}

static inline int sim800_read(void *buf, size_t len, TickType_t to)
{
    uart_lock();
    int r = uart_read_bytes(UART_PORT, buf, len, to);
    uart_unlock();
    return r;
}


static inline void sim800_flush(void)
{
    uart_lock();
    uart_flush(UART_PORT);
    uart_unlock();
}
static void send_puback(uint16_t packet_id)
{
    uint8_t puback_packet[4];
    puback_packet[0] = 0x40;
    puback_packet[1] = 0x02;
    puback_packet[2] = (packet_id >> 8) & 0xFF; // Packet ID MSB
    puback_packet[3] = packet_id & 0xFF;        // Packet ID LSB

    ESP_LOGI(TAG, "Отправка PUBACK для Packet ID: %d", packet_id);
    uart_write_bytes(UART_PORT, (const char *)puback_packet, 4);
}


void send_transaction_message_epay(int transaction_amount, int transaction_id) {
    //sum_totalcash = sum_totalcash + transaction_amount;
    /*esp_err_t err = store_sum_totalcash(sum_totalcash);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to store sum_totalcash in NVS!");
    }*/
    
    /*const char* type_cash_str;
    int report_amount;*/
    const char* money_source_str = "{}";
    const char* type_cash_str;
    int report_amount;
    
    switch (current_payment_source) {
        case PAYMENT_SOURCE_EWALLET:
        	default:
        	type_cash_str = "e-wallet"; 
            report_amount = session_ewallet_amount;
            strcpy(money_source_str, "{}");
    }

    float liters_sold_for_this_report = 0.0f;
    float dispensed_liters_for_this_report = 0.0f;

    char *topic_buffer = NULL;
    char *json_data = NULL;
    

    int topic_len = snprintf(NULL, 0, "%s", MQTT_TRANSACTION_TOPIC) + 1;
    topic_buffer = malloc(topic_len);

    int json_len = snprintf(NULL, 0,
        "{\"aquabox\":\"%s\", \"amount\":%d, \"liters_sold\":%.2f, \"dispensed_liters\":%.2f, \"amount_money\":%d, \"trans_id\":%d, \"type_cash\":\"e-wallet\", \"money_source\":%s}",
        imei, transaction_amount, liters_sold_for_this_report, dispensed_liters_for_this_report, sum_totalcash, transaction_id, money_source_str) + 1;
    json_data = malloc(json_len);

    if (!topic_buffer || !json_data) {
        ESP_LOGE(TAG, "Failed to allocate memory for e-pay transaction message!");
        free(topic_buffer);
        free(json_data);
        return;
    }

    snprintf(topic_buffer, topic_len, "%s", MQTT_TRANSACTION_TOPIC);
    snprintf(json_data, json_len,
        "{\"aquabox\":\"%s\", \"amount\":%d, \"liters_sold\":%.2f, \"dispensed_liters\":%.2f, \"amount_money\":%d, \"trans_id\":%d, \"type_cash\":\"e-wallet\", \"money_source\":%s}",
        imei, transaction_amount, liters_sold_for_this_report, dispensed_liters_for_this_report, sum_totalcash, transaction_id, money_source_str);

    ESP_LOGI(TAG, "Sending e-pay transaction message to topic: %s", topic_buffer);
    ESP_LOGI(TAG, "Payload: %s", json_data);

    add_transaction_to_queue(json_data);

    /*if (mqtt_publish_qos1(topic_buffer, json_data)) {
        ESP_LOGI(TAG, "E-pay transaction message sent successfully.");
        delete_transaction_from_nvs();
    } else {
        ESP_LOGE(TAG, "Failed to send e-pay transaction message.");
        //save_transaction_to_nvs(json_data);
        add_transaction_to_queue(json_data);
    }*/

    free(json_data);
    free(topic_buffer);
}


void send_transaction_puback(){
		char *topic_buffer = NULL;
	    char *json_data = NULL;

	    int topic_len = snprintf(NULL, 0, "%s", MQTT_TRANSACTION_PUBACK) + 1;
	    topic_buffer = malloc(topic_len);

	    int json_len = snprintf(NULL, 0,
	    		"{\"trans_id\":\"%s\"}",
		transaction_id) + 1;
	    json_data = malloc(json_len);

	    if (!topic_buffer || !json_data) {
	        ESP_LOGE(TAG, "Failed to allocate memory for transaction message!");
	        free(topic_buffer);
	        free(json_data);
	        return;
	    }

	    snprintf(topic_buffer, topic_len, "%s", MQTT_TRANSACTION_PUBACK);
	    snprintf(json_data, json_len,
	    	"{\"trans_id\":\"%s\"}",
	    	transaction_id);


	    free(json_data);
	    free(topic_buffer);
}

void send_transaction_message() {
    ESP_LOGI(TAG, "Финализация транзакции: sold_litres=%.2f, dispensed_liters=%.2f",
             sold_litres, dispensed_liters);

    const char* type_cash_str;
    int report_amount;
    char money_source_str[512];

    switch (current_payment_source) {
        case PAYMENT_SOURCE_DISTANT:
            ESP_LOGI(TAG, "Тип транзакции: БЕЗНАЛ");
            type_cash_str = "distance"; 
            report_amount = session_ewallet_amount;
            strcpy(money_source_str, "{}");
            break;
        case PAYMENT_SOURCE_EWALLET:
        	type_cash_str = "e-wallet"; 
            report_amount = session_ewallet_amount;
            strcpy(money_source_str, "{}");
            break;

        case PAYMENT_SOURCE_CASH:
        default: 
            ESP_LOGI(TAG, "Тип транзакции: НАЛИЧНЫЕ");
            type_cash_str = "cash";
            report_amount = new_total;

            if (new_total > 0) {
                sum_totalcash = sum_totalcash + new_total;
                esp_err_t err = store_sum_totalcash(sum_totalcash);
                if (err != ESP_OK) {
                    ESP_LOGE(TAG, "Не удалось сохранить sum_totalcash в NVS!");
                }
                ESP_LOGI(TAG, "Счетчик инкассации обновлен на %d. Новое значение: %d", new_total, sum_totalcash);
            }

            struct BanknoteCounts banknote_details;
            get_ict104u_banknote_details(&banknote_details);
            strcpy(money_source_str, "{");
            char temp_str[64];
            bool first_entry = true;

            if (banknote_details.count_1000 > 0)   { snprintf(temp_str, sizeof(temp_str), "\"banknote_1000\":%d", banknote_details.count_1000); strcat(money_source_str, temp_str); first_entry = false; }
            if (banknote_details.count_2000 > 0)   { if (!first_entry) strcat(money_source_str, ","); snprintf(temp_str, sizeof(temp_str), "\"banknote_2000\":%d", banknote_details.count_2000); strcat(money_source_str, temp_str); first_entry = false; }
            if (banknote_details.count_5000 > 0)   { if (!first_entry) strcat(money_source_str, ","); snprintf(temp_str, sizeof(temp_str), "\"banknote_5000\":%d", banknote_details.count_5000); strcat(money_source_str, temp_str); first_entry = false; }
            if (banknote_details.count_10000 > 0)  { if (!first_entry) strcat(money_source_str, ","); snprintf(temp_str, sizeof(temp_str), "\"banknote_10000\":%d", banknote_details.count_10000); strcat(money_source_str, temp_str); first_entry = false; }
            if (banknote_details.count_20000 > 0)  { if (!first_entry) strcat(money_source_str, ","); snprintf(temp_str, sizeof(temp_str), "\"banknote_20000\":%d", banknote_details.count_20000); strcat(money_source_str, temp_str); first_entry = false; }
            if (banknote_details.count_50000 > 0)  { if (!first_entry) strcat(money_source_str, ","); snprintf(temp_str, sizeof(temp_str), "\"banknote_50000\":%d", banknote_details.count_50000); strcat(money_source_str, temp_str); first_entry = false; }
            if (banknote_details.count_100000 > 0) { if (!first_entry) strcat(money_source_str, ","); snprintf(temp_str, sizeof(temp_str), "\"banknote_100000\":%d", banknote_details.count_100000); strcat(money_source_str, temp_str); first_entry = false; }
            if (banknote_details.count_200000 > 0) { if (!first_entry) strcat(money_source_str, ","); snprintf(temp_str, sizeof(temp_str), "\"banknote_200000\":%d", banknote_details.count_200000); strcat(money_source_str, temp_str); first_entry = false; }
            strcat(money_source_str, "}");
            break;
    }

    char *json_data = NULL;
    
    char trans_id_json_part[80] = ""; 

    if ((current_payment_source == PAYMENT_SOURCE_EWALLET || current_payment_source == PAYMENT_SOURCE_DISTANT) && strlen(transaction_id) > 0) {
        snprintf(trans_id_json_part, sizeof(trans_id_json_part), "\"trans_id\":\"%s\",", transaction_id);
    }
    int json_len = snprintf(NULL, 0,
        "{\"aquabox\":\"%s\", \"amount\":%d, \"liters_sold\":%.2f, \"dispensed_liters\":%.2f, \"amount_money\":%d,%s\"type_cash\":\"%s\", \"money_source\":%s}",
        imei, report_amount, sold_litres, dispensed_liters, sum_totalcash, trans_id_json_part, type_cash_str, money_source_str) + 1;
    
    json_data = malloc(json_len);


    snprintf(json_data, json_len,
        "{\"aquabox\":\"%s\", \"amount\":%d, \"liters_sold\":%.2f, \"dispensed_liters\":%.2f, \"amount_money\":%d,%s\"type_cash\":\"%s\", \"money_source\":%s}",
        imei, report_amount, sold_litres, dispensed_liters, sum_totalcash, trans_id_json_part, type_cash_str, money_source_str);

    ESP_LOGI(TAG, "Финальный JSON для отправки: %s", json_data);

    add_transaction_to_queue(json_data);

    free(json_data);
}
/*void send_transaction_message() {
	switch (current_payment_source) {
        case PAYMENT_SOURCE_EWALLET:
            ESP_LOGI(TAG, "Тип транзакции: БЕЗНАЛ");
            type_cash_str = "distant"; 
            report_amount = session_ewallet_amount; 
            strcpy(money_source_str, "{}");         
            break;

        case PAYMENT_SOURCE_CASH:
        default: 
            ESP_LOGI(TAG, "Тип транзакции: НАЛИЧНЫЕ");
            type_cash_str = "cash";
            report_amount = new_total; 
            
    int final_new_total = new_total;
    float final_sold_litres = sold_litres;
    float final_dispensed_liters = dispensed_liters;

    ESP_LOGI(TAG, "Финализация транзакции: Сумма=%d, Продано=%.2f, Налито=%.2f",
             final_new_total, final_sold_litres, final_dispensed_liters);

    sum_totalcash = sum_totalcash + final_new_total;
    esp_err_t err = store_sum_totalcash(sum_totalcash);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Не удалось сохранить sum_totalcash в NVS!");
    }

    struct BanknoteCounts banknote_details;
    get_ict104u_banknote_details(&banknote_details);

    char money_source_str[512] = "{";
    char temp_str[64];
    bool first_entry = true;


    if (banknote_details.count_1000 > 0)   { snprintf(temp_str, sizeof(temp_str), "\"banknote_1000\":%d", banknote_details.count_1000); strcat(money_source_str, temp_str); first_entry = false; }
    if (banknote_details.count_2000 > 0)   { if (!first_entry) strcat(money_source_str, ","); snprintf(temp_str, sizeof(temp_str), "\"banknote_2000\":%d", banknote_details.count_2000); strcat(money_source_str, temp_str); first_entry = false; }
    if (banknote_details.count_5000 > 0)   { if (!first_entry) strcat(money_source_str, ","); snprintf(temp_str, sizeof(temp_str), "\"banknote_5000\":%d", banknote_details.count_5000); strcat(money_source_str, temp_str); first_entry = false; }
    if (banknote_details.count_10000 > 0)  { if (!first_entry) strcat(money_source_str, ","); snprintf(temp_str, sizeof(temp_str), "\"banknote_10000\":%d", banknote_details.count_10000); strcat(money_source_str, temp_str); first_entry = false; }
    if (banknote_details.count_20000 > 0)  { if (!first_entry) strcat(money_source_str, ","); snprintf(temp_str, sizeof(temp_str), "\"banknote_20000\":%d", banknote_details.count_20000); strcat(money_source_str, temp_str); first_entry = false; }
    if (banknote_details.count_50000 > 0)  { if (!first_entry) strcat(money_source_str, ","); snprintf(temp_str, sizeof(temp_str), "\"banknote_50000\":%d", banknote_details.count_50000); strcat(money_source_str, temp_str); first_entry = false; }
    if (banknote_details.count_100000 > 0) { if (!first_entry) strcat(money_source_str, ","); snprintf(temp_str, sizeof(temp_str), "\"banknote_100000\":%d", banknote_details.count_100000); strcat(money_source_str, temp_str); first_entry = false; }
    if (banknote_details.count_200000 > 0) { if (!first_entry) strcat(money_source_str, ","); snprintf(temp_str, sizeof(temp_str), "\"banknote_200000\":%d", banknote_details.count_200000); strcat(money_source_str, temp_str); first_entry = false; }

    strcat(money_source_str, "}");

    char *topic_buffer = NULL;
    char *json_data = NULL;

    int topic_len = snprintf(NULL, 0, "%s", MQTT_TRANSACTION_TOPIC) + 1;
    topic_buffer = malloc(topic_len);

    int json_len = snprintf(NULL, 0,
    		"{\"aquabox\":\"%s\", \"amount\":%d, \"liters_sold\":%.2f, \"dispensed_liters\":%.2f, \"amount_money\":%d, \"type_cash\":\"cash\", \"money_source\":%s}",
        imei, final_new_total, final_sold_litres, final_dispensed_liters, sum_totalcash, money_source_str) + 1;
    json_data = malloc(json_len);

    if (!topic_buffer || !json_data) {
        ESP_LOGE(TAG, "Failed to allocate memory for transaction message!");
        free(topic_buffer);
        free(json_data);
        return;
    }

    snprintf(topic_buffer, topic_len, "%s", MQTT_TRANSACTION_TOPIC);
    snprintf(json_data, json_len,
        "{\"aquabox\":\"%s\", \"amount\":%d, \"liters_sold\":%.2f, \"dispensed_liters\":%.2f, \"amount_money\":%d, \"type_cash\":\"cash\", \"money_source\":%s}",
        imei, final_new_total, final_sold_litres, final_dispensed_liters, sum_totalcash, money_source_str);

    ESP_LOGI(TAG, "Сохранение транзакции в NVS перед отправкой: %s", json_data);

    //save_transaction_to_nvs(json_data);

    add_transaction_to_queue(json_data);


    free(json_data);
    free(topic_buffer);
}*/

/*void send_transaction_message() {
    sum_totalcash = sum_totalcash + new_total;
    esp_err_t err = store_sum_totalcash(sum_totalcash);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "sum_totalcash (%d) stored in NVS.", sum_totalcash);
    } else {
        ESP_LOGE(TAG, "Failed to store sum_totalcash in NVS!");
    }


    struct BanknoteCounts banknote_details;
    get_ict104u_banknote_details(&banknote_details);

    char money_source_str[512] = "{";
    char temp_str[64];
    bool first_entry = true;

    if (banknote_details.count_1000 > 0)   { snprintf(temp_str, sizeof(temp_str), "\"banknote_1000\":%d", banknote_details.count_1000); strcat(money_source_str, temp_str); first_entry = false; }
    if (banknote_details.count_2000 > 0)   { if (!first_entry) strcat(money_source_str, ","); snprintf(temp_str, sizeof(temp_str), "\"banknote_2000\":%d", banknote_details.count_2000); strcat(money_source_str, temp_str); first_entry = false; }
    if (banknote_details.count_5000 > 0)   { if (!first_entry) strcat(money_source_str, ","); snprintf(temp_str, sizeof(temp_str), "\"banknote_5000\":%d", banknote_details.count_5000); strcat(money_source_str, temp_str); first_entry = false; }
    if (banknote_details.count_10000 > 0)  { if (!first_entry) strcat(money_source_str, ","); snprintf(temp_str, sizeof(temp_str), "\"banknote_10000\":%d", banknote_details.count_10000); strcat(money_source_str, temp_str); first_entry = false; }
    if (banknote_details.count_20000 > 0)  { if (!first_entry) strcat(money_source_str, ","); snprintf(temp_str, sizeof(temp_str), "\"banknote_20000\":%d", banknote_details.count_20000); strcat(money_source_str, temp_str); first_entry = false; }
    if (banknote_details.count_50000 > 0)  { if (!first_entry) strcat(money_source_str, ","); snprintf(temp_str, sizeof(temp_str), "\"banknote_50000\":%d", banknote_details.count_50000); strcat(money_source_str, temp_str); first_entry = false; }
    if (banknote_details.count_100000 > 0) { if (!first_entry) strcat(money_source_str, ","); snprintf(temp_str, sizeof(temp_str), "\"banknote_100000\":%d", banknote_details.count_100000); strcat(money_source_str, temp_str); first_entry = false; }
    if (banknote_details.count_200000 > 0) { if (!first_entry) strcat(money_source_str, ","); snprintf(temp_str, sizeof(temp_str), "\"banknote_200000\":%d", banknote_details.count_200000); strcat(money_source_str, temp_str); first_entry = false; }


    strcat(money_source_str, "}");


    char *topic_buffer = NULL;
    char *json_data = NULL;

    int topic_len = snprintf(NULL, 0, "%s", MQTT_TRANSACTION_TOPIC) + 1;
    topic_buffer = malloc(topic_len);

    int json_len = snprintf(NULL, 0,
    		"{\"aquabox\":\"%s\", \"amount\":%d, \"liters_sold\":%.2f, \"dispensed_liters\":%.2f, \"amount_money\":%d, \"type_cash\":\"cash\", \"money_source\":%s}",
        imei, new_total, sold_litres, dispensed_liters, sum_totalcash, money_source_str) + 1;
    json_data = malloc(json_len);

    if (!topic_buffer || !json_data) {
        ESP_LOGE(TAG, "Failed to allocate memory for transaction message!");
        free(topic_buffer);
        free(json_data);
        return;
    }

    snprintf(topic_buffer, topic_len, "%s", MQTT_TRANSACTION_TOPIC);
    snprintf(json_data, json_len,
        "{\"aquabox\":\"%s\", \"amount\":%d, \"liters_sold\":%.2f, \"dispensed_liters\":%.2f, \"amount_money\":%d, \"type_cash\":\"cash\", \"money_source\":%s}",
        imei, new_total, sold_litres, dispensed_liters, sum_totalcash, money_source_str);

    ESP_LOGI(TAG, "Sending transaction message to topic: %s", topic_buffer);
    ESP_LOGI(TAG, "Payload: %s", json_data);

    if (mqtt_publish(topic_buffer, json_data)) {
        ESP_LOGI(TAG, "Transaction message sent successfully.");
        delete_transaction_from_nvs(json_data);
        reset_ict104u_banknote_counts();
    } else {
        ESP_LOGE(TAG, "Failed to send transaction message.");
        save_transaction_to_nvs(json_data);
    }

    free(json_data);
    free(topic_buffer);
}*/


static inline void parse_urc(const char *txt)
{
    if (strstr(txt, "CLOSED")        ||
        strstr(txt, "+PDP: DEACT")   ||
        strstr(txt, "+CIPRXGET: 4"))
    {
        ESP_LOGW(TAG, "URC: link lost – %s", txt);
        //net_lost();
    }
}


void restart_sim800l()
{
    ESP_LOGW("SIM800L", "⏱ Перезапуск SIM800L...");

    if (read_task_handle && xTaskGetCurrentTaskHandle() != read_task_handle) {
        vTaskDelete(read_task_handle);
    }
    read_task_handle = NULL;

    if (publish_task_handle && xTaskGetCurrentTaskHandle() != publish_task_handle) {
        vTaskDelete(publish_task_handle);
    }
    publish_task_handle = NULL;

    if (sim800l_task_handle && xTaskGetCurrentTaskHandle() != sim800l_task_handle) {
        vTaskDelete(sim800l_task_handle);
    }
    sim800l_task_handle = NULL;

    uart_flush(UART_PORT);

    // Перезапуск SIM800L
    gpio_set_level(GPIO_NUM_18, 1);  // RESET active
    vTaskDelay(pdMS_TO_TICKS(2500));
    gpio_set_level(GPIO_NUM_18, 0);  // RESET release
    vTaskDelay(pdMS_TO_TICKS(5000));

    if (new_total <= 0) {
        ESP_LOGW("SIM800L", "💥 Перезапуск всей системы после SIM800L...");
        perform_soft_reset();
        esp_restart();
        //sim800l_init();
    }
}

bool mqtt_is_connected() {
    char response[256];
    memset(response, 0, sizeof(response));

    ESP_LOGI(TAG, "Checking GPRS and MQTT connection status...");

    // Проверяем GPRS соединение
    send_at_command("AT+CGATT?", response, sizeof(response), 1000, "+CGATT:1");
    if (!strstr(response, "+CGATT:1")) {
        ESP_LOGE(TAG, "GPRS is not connected!");
        return false;
    }

    // Проверяем статус MQTT
    send_at_command("AT+CIPSTATUS", response, sizeof(response), 1000, "STATE");

    // Логируем ответ для диагностики
    ESP_LOGI(TAG, "SIM800L response: %s", response);

    if (strstr(response, "STATE: CONNECT OK")) {
        ESP_LOGI(TAG, "MQTT connection is active.");
        return true;
    } else {
        ESP_LOGW(TAG, "MQTT is not connected. Current state: %s", response);
        return false;
    }
}

void send_encashments_message_once() {
	if (!encashment_sent) {
			send_encashment_message();
	        encashment_sent = true;
	    }
}

void send_encashment_message() {
    
    int needed_topic_size = snprintf(NULL, 0, "%s", MQTT_ENCASHMENT_TOPIC) + 1;
    char *topic_buffer = (char *)malloc(needed_topic_size);
    if (!topic_buffer) {
        ESP_LOGE(TAG, "Failed to allocate memory for encashment topic buffer!");
        return;
    }
    snprintf(topic_buffer, needed_topic_size, "%s", MQTT_ENCASHMENT_TOPIC);
    int needed_size_json = snprintf(NULL, 0,
        "{\"imei\":\"%s\", \"amount\":\"%d\"}",
        imei, sum_totalcash
    ) + 1;
    char *json_data = (char *)malloc(needed_size_json);
    if (!json_data) {
        ESP_LOGE(TAG, "Failed to allocate memory for encashment JSON data!");
        free(topic_buffer);
        return;
    }
    snprintf(json_data, needed_size_json,
        "{\"imei\":\"%s\", \"amount\":\"%d\"}",
        imei, sum_totalcash
    );
    ESP_LOGI(TAG, "Sending encashment message to topic: %s", topic_buffer);


    add_transaction_to_queue(json_data);

    /*if (mqtt_publish(topic_buffer, json_data)) {
        ESP_LOGI(TAG, "Encashment message sent successfully.");
    } else {
        ESP_LOGE(TAG, "Failed to send encashment message.");
    }*/

    free(json_data);
    free(topic_buffer);
    
}


void send_heartbeat_message() {
    extern char last_4_digits[]; 
    int needed_topic_size = snprintf(NULL, 0, "%s%s", MQTT_ONLINE_TOPIC, last_4_digits) + 1;
    char *topic_buffer = (char *)malloc(needed_topic_size);
    if (!topic_buffer) {
        ESP_LOGE(TAG, "Failed to allocate memory for heartbeat topic buffer!");
        return;
    }
    snprintf(topic_buffer, needed_topic_size, "%s%s", MQTT_ONLINE_TOPIC, last_4_digits);

    int needed_size_json = snprintf(NULL, 0,
        "{\"imei\":\"%s\", \"status\":\"online\"}", imei
    ) + 1;
    char *json_data = (char *)malloc(needed_size_json);
    if (!json_data) {
        ESP_LOGE(TAG, "Failed to allocate memory for heartbeat JSON data!");
        free(topic_buffer);
        return;
    }
    snprintf(json_data, needed_size_json,
        "{\"imei\":\"%s\", \"status\":\"online\"}", imei
    );

    ESP_LOGI(TAG, "Sending heartbeat message to topic: %s", topic_buffer);
    if (mqtt_publish(topic_buffer, json_data)) {
        ESP_LOGI(TAG, "Heartbeat message sent successfully.");
    } else {
        ESP_LOGE(TAG, "Failed to send heartbeat message.");
    }

    free(json_data);
    free(topic_buffer);
}


void send_registration_message() {
    int needed_topic_size = snprintf(NULL, 0, "%s", MQTT_TOPIC) + 1;
    char *topic_buffer = (char *)malloc(needed_topic_size);
    if (!topic_buffer) {
        ESP_LOGE(TAG, "Failed to allocate memory for registration topic buffer!");
        return;
    }
    snprintf(topic_buffer, needed_topic_size, "%s", MQTT_TOPIC);

    int needed_size_json = snprintf(NULL, 0,
        "{\"imei\":\"%s\", \"status\":\"registered\"}", imei
    ) + 1;
    char *json_data = (char *)malloc(needed_size_json);
    if (!json_data) {
        ESP_LOGE(TAG, "Failed to allocate memory for registration JSON data!");
        free(topic_buffer);
        return;
    }
    snprintf(json_data, needed_size_json,
        "{\"imei\":\"%s\", \"status\":\"registered\"}", imei
    );

    ESP_LOGI(TAG, "Sending registration message to topic: %s", topic_buffer);
    if (mqtt_publish(topic_buffer, json_data)) {
        ESP_LOGI(TAG, "Registration message sent successfully.");
    } else {
        ESP_LOGE(TAG, "Failed to send registration message.");
    }

    free(json_data);
    free(topic_buffer);
}


void sim800l_uart_init(void) {
    uart_config_t uart_config = {
        .baud_rate = 9600,
        .data_bits = UART_DATA_8_BITS,
        .parity    = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE
    };

    uart_param_config(UART_PORT, &uart_config);
    uart_set_pin(UART_PORT, UART_TX_PIN, UART_RX_PIN, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    uart_driver_install(UART_PORT, UART_DRIVER_RX_SIZE, UART_DRIVER_TX_SIZE, 0, NULL, 0);
    
     if (sim800_mutex == NULL)
        sim800_mutex = xSemaphoreCreateRecursiveMutex();
    assert(sim800_mutex);      
}

bool send_at_command_true(const char *cmd,
                     char       *response,
                     int         resp_sz,
                     int         tout_ms,
                     const char *expect)
{
    /* — очистить TX/RX — */
    uart_flush(UART_PORT);
    uart_write_bytes(UART_PORT, cmd, strlen(cmd));
    uart_write_bytes(UART_PORT, "\r\n", 2);

    /* динамический буфер для собирания кусков */
    size_t cap = 600, len = 0;
    char  *buf = malloc(cap);
    if (!buf) { ESP_LOGE(TAG,"malloc failed"); return false; }
    buf[0] = '\0';

    const int  chunk_sz = 400;
    char       chunk[chunk_sz];

    int time_left = tout_ms;
    bool done = false, ok = false;

    while (time_left > 0 && !done)
    {
        /* читаем максимум 100 мс */
        int r = uart_read_bytes(UART_PORT, (uint8_t*)chunk,
                                chunk_sz-1, pdMS_TO_TICKS(100));
        if (r > 0)
        {
            chunk[r] = '\0';

            /* — если это URC, просто игнорируем — */
            if (strstr(chunk,"RING")      || strstr(chunk,"+CLIP:") ||
                strstr(chunk,"+CMTI:")    || strstr(chunk,"NO CARRIER"))
            {
                ESP_LOGD(TAG,"URC: %s", chunk);
                time_left -= 100;
                continue;
            }

            /* дописываем к собранному буферу */
            size_t need = len + r + 1;
            if (need > cap) {                    /* realloc, если мало */
                while (cap < need) cap <<= 1;
                char *p = realloc(buf, cap);
                if (!p){ free(buf); return false; }
                buf = p;
            }
            memcpy(buf+len, chunk, r+1);
            len += r;

            /* условия останова */
            if ((expect && strstr(buf, expect)) || strstr(buf,"ERROR"))
            {
                done = true;
                ok   = expect ? (strstr(buf, expect)!=NULL &&
                                 !strstr(buf,"ERROR"))
                               : !strstr(buf,"ERROR");
            }
        }
        time_left -= 100;
    }

    /* итоговый ответ → response (с обрезкой по размеру) */
    if (response && resp_sz) {
        if (len >= (size_t)resp_sz) {
            memcpy(response, buf, resp_sz-1);
            response[resp_sz-1] = '\0';
        } else {
            memcpy(response, buf, len+1);
        }
    }

    ESP_LOGI(TAG,"AT<%s>\n%s", cmd, buf);
    free(buf);
    return ok;                    /* ← главный результат */
}

void send_at_command(const char *command, char *response, int response_size, int timeout_ms, const char *expected_response)
{
    uart_flush(UART_PORT);
    uart_write_bytes(UART_PORT, command, strlen(command));
    uart_write_bytes(UART_PORT, "\r\n", 2);

    size_t dyn_capacity = 600;
    size_t dyn_len      = 0;
    char  *dyn_buf      = (char *)malloc(dyn_capacity);
    if (!dyn_buf) {
        ESP_LOGE(TAG, "Failed to allocate dynamic buffer");
        return;
    }
    dyn_buf[0] = '\0'; 
    const int  chunk_size = 400;
    char       chunk[chunk_size];
    memset(response, 0, response_size);

    int time_left = timeout_ms;
    bool stop_reading = false;

    while (time_left > 0 && !stop_reading)
    {
        int read_len = uart_read_bytes(UART_PORT,
                                       (uint8_t *)chunk,
                                       chunk_size - 1,
                                       pdMS_TO_TICKS(100));
        if (read_len > 0) {
            chunk[read_len] = '\0';
            
            parse_urc(chunk);

            ESP_LOGI(TAG, "Received chunk: %s", chunk);
            if (strstr(chunk, "RING")      ||
                strstr(chunk, "+CLIP:")    ||
                strstr(chunk, "+CMTI:")    ||
                strstr(chunk, "NO CARRIER"))
            {
                ESP_LOGW(TAG, "Ignored URC: %s", chunk);
            }
            else {
                size_t needed = dyn_len + read_len + 1; 
                if (needed > dyn_capacity) {
                    while (dyn_capacity < needed) {
                        dyn_capacity *= 2;
                    }
                    char *new_ptr = (char *)realloc(dyn_buf, dyn_capacity);
                    if (!new_ptr) {
                        ESP_LOGE(TAG, "Failed to realloc dynamic buffer");
                        free(dyn_buf);
                        return;
                    }
                    dyn_buf = new_ptr;
                }

                strcat(dyn_buf, chunk);
                dyn_len += read_len;

                if ((expected_response && strstr(dyn_buf, expected_response)) ||
                     strstr(dyn_buf, "ERROR"))
                {
                    stop_reading = true;  
                }
            }
        }
        time_left -= 100;
    }

    // Если так и не прочитали ничего
    if (dyn_len == 0) {
        ESP_LOGW(TAG, "No response for \"%s\"", command);
        free(dyn_buf);
        return;
    }

    // Если данных больше, чем влезает в response_size - 1, обрезаем
    if (dyn_len >= (size_t)response_size) {
        ESP_LOGW(TAG, "Response buffer overflow (needed %zu, have %d). Truncating.",
                 dyn_len + 1, response_size);
        // Копируем только доступное место
        memcpy(response, dyn_buf, response_size - 1);
        response[response_size - 1] = '\0';
    } else {
        // Всё влезает: копируем целиком
        strcpy(response, dyn_buf);
    }

    ESP_LOGI(TAG, "Response for \"%s\":\n%s", command, response);
    free(dyn_buf);
}



/*static void send_at_command(const char *command, char *response, int response_size, int timeout_ms, const char *expected_response) {
    uart_flush(UART_PORT);

    uart_write_bytes(UART_PORT, command, strlen(command));
    uart_write_bytes(UART_PORT, "\r\n", 2);

    // Чтение ответа
    int len = 0;
    int total_len = 0;
    int timeout = timeout_ms;
    uint8_t temp_buf[UART_BUFFER_SIZE];
    memset(response, 0, response_size);

    while (timeout > 0) {
        len = uart_read_bytes(UART_PORT, temp_buf, sizeof(temp_buf) - 1, pdMS_TO_TICKS(100));
        if (len > 0) {
            temp_buf[len] = '\0';
            ESP_LOGI(TAG, "Received: %s", temp_buf);
            if (strstr((char *)temp_buf, "RING") || strstr((char *)temp_buf, "+CLIP:") ||
                strstr((char *)temp_buf, "+CMTI:") || strstr((char *)temp_buf, "NO CARRIER")) {
                ESP_LOGW(TAG, "Ignored URC: %s", temp_buf);
            } else {
                if (total_len + len < response_size) {
                    strcat(response, (char *)temp_buf);
                    total_len += len;
                } else {
                    ESP_LOGW(TAG, "Response buffer overflow");
                    break;
                }
                if (strstr(response, expected_response) || strstr(response, "ERROR")) {
                    break;
                }
            }
        }
        timeout -= 100;
    }

    if (total_len == 0) {
        ESP_LOGW(TAG, "No response for \"%s\"", command);
    } else {
        ESP_LOGI(TAG, "Response for \"%s\":\n%s", command, response);
    }
}*/

bool sim800l_init(void)
{
    const int response_size = 1024;
    char *response = (char *)malloc(response_size);
    if (!response) {
        ESP_LOGE(TAG, "Failed to allocate memory for sim800l_init response buffer.");
        return false;
    }

    int retry_count = 0;

    ESP_LOGI(TAG, "Initializing SIM800L...");
    send_at_command("AT+CIPSHUT", response, response_size, 5000, "SHUT OK");
    if (!strstr(response, "SHUT OK")) {
        ESP_LOGW(TAG, "Failed to reset IP stack with AT+CIPSHUT. Proceeding anyway.");
    }

    vTaskDelay(pdMS_TO_TICKS(2000));

    // Проверка отклика от SIM800L
    send_at_command("AT", response, response_size, 1000, "OK");
    if (!strstr(response, "OK")) {
        ESP_LOGE(TAG, "No response from SIM800L.");
        free(response);
        return false;
    }

    // Отключение эха
    send_at_command("ATE0", response, response_size, 1000, "OK");

    sim800l_get_imei_to_variable();
    vTaskDelay(pdMS_TO_TICKS(2000));

    // Проверка SIM карты
    send_at_command("AT+CPIN?", response, response_size, 1000, "+CPIN: READY");
    if (!strstr(response, "+CPIN: READY")) {
        ESP_LOGE(TAG, "SIM card not ready or requires a PIN.");
        free(response);
        return false;
    }

    // Ожидание регистрации в сети
    while (retry_count < 15) {
        send_at_command("AT+CREG?", response, response_size, 1000, "+CREG:");
        if (strstr(response, "+CREG: 0,1") || strstr(response, "+CREG: 0,5")) {
            ESP_LOGI(TAG, "Network registered successfully.");
            break;
        }
        ESP_LOGW(TAG, "Not registered yet. Retrying...");
        vTaskDelay(pdMS_TO_TICKS(2000));
        retry_count++;
    }

    if (retry_count >= 15) {
        ESP_LOGE(TAG, "Failed to register to network.");
        free(response);
        restart_sim800l();
        return false;
    }

    // Подключение к GPRS
    send_at_command("AT+CGATT=1", response, response_size, 5000, "OK");
    if (!strstr(response, "OK")) {
        ESP_LOGE(TAG, "Failed to attach to GPRS.");
        free(response);
        return false;
    }

    // Установка APN
    snprintf(response, response_size, "AT+CGDCONT=1,\"IP\",\"%s\"", apn);
    send_at_command(response, response, response_size, 1000, "OK");
    if (!strstr(response, "OK")) {
        ESP_LOGE(TAG, "Failed to set APN using AT+CGDCONT.");
        free(response);
        return false;
    }

    // Установка логина и пароля для APN
    snprintf(response, response_size, "AT+CSTT=\"%s\",\"%s\",\"%s\"", apn, apn_user, apn_pass);
    send_at_command(response, response, response_size, 2000, "OK");
    if (!strstr(response, "OK")) {
        ESP_LOGE(TAG, "Failed to set APN with AT+CSTT.");
        free(response);
        return false;
    }

    // Подключение GPRS
    send_at_command("AT+CIICR", response, response_size, 10000, "OK");
    if (!strstr(response, "OK")) {
        ESP_LOGE(TAG, "Failed to bring up wireless connection with AT+CIICR.");
        free(response);
        return false;
    }

    vTaskDelay(pdMS_TO_TICKS(2000)); // Пауза после установки связи

    // Получение IP адреса
    send_at_command("AT+CIFSR", response, response_size, 5000, "");
    if (strstr(response, ".") || strstr(response, ":")) {
        ESP_LOGI(TAG, "Obtained IP address: %s", response);
    } else {
        ESP_LOGE(TAG, "Failed to get IP address.");
        free(response);
        return false;
    }

    ESP_LOGI(TAG, "SIM800L initialized successfully.");

    free(response);
    return true;
}



char imei[16]; 
char last_4_digits[5];

bool sim800l_get_imei_to_variable(void) {
    char response[UART_BUFFER_SIZE];
    memset(response, 0, sizeof(response));

    send_at_command("AT+GSN", response, sizeof(response), 1000, "OK");

    if (strlen(response) > 0) {
        char *imei_start = response;
        while (*imei_start && (*imei_start < '0' || *imei_start > '9')) {
            imei_start++; 
        }

        if (imei_start) {
            strncpy(imei, imei_start, sizeof(imei) - 1); 
            imei[sizeof(imei) - 1] = '\0'; 

            size_t imei_length = strlen(imei);
            while (imei_length > 0 && (imei[imei_length - 1] == '\n' || imei[imei_length - 1] == '\r' || imei[imei_length - 1] == ' ')) {
                imei[imei_length - 1] = '\0'; 
                imei_length--;
            }

            if (imei_length >= 4) {
                strncpy(last_4_digits, imei + imei_length - 4, 4); 
                last_4_digits[4] = '\0'; 
            } else {
                strncpy(last_4_digits, imei, imei_length); 
                last_4_digits[imei_length] = '\0';
            }

            ESP_LOGI(TAG, "IMEI: %s", imei);
            ESP_LOGI(TAG, "Last 4 digits: %s", last_4_digits);
            return true;
        } else {
            ESP_LOGE(TAG, "Failed to parse IMEI.");
        }
    } else {
        ESP_LOGE(TAG, "No response for AT+GSN.");
    }

    return false;
}


static const char *level_str(int dbm)
{
    if (dbm >= -70)  return "Excellent";
    if (dbm >= -85)  return "Good";
    if (dbm >= -95)  return "Fair";
    if (dbm >= -105) return "Poor";
    return "Very poor";
}

bool sim800_quality_of_signal(void)
{
    char response[UART_BUFFER_SIZE] = {0};

    send_at_command("AT+CSQ", response, sizeof(response), 1000, "+CSQ:");

    int rssi = 0, ber = 0;
    if (sscanf(response, "%*[^:]: %d,%d", &rssi, &ber) != 2) {
        ESP_LOGE(TAG, "sim800_quality_of_signal: can't parse: %s", response);
        g_sim800_signal_dbm = -120;       
        return false;
    }

    if (rssi == 99) {                      
        g_sim800_signal_dbm = -120;
        ESP_LOGW(TAG, "Signal: not detectable (RSSI=99)");
        return true;
    }

    int dbm = -113 + 2 * rssi;
    g_sim800_signal_dbm = dbm;            

    ESP_LOGI(TAG, "Signal: %d dBm (%s, BER=%d)",
             dbm, level_str(dbm), ber);
    return true;
}

bool mqtt_connect(void)
{
    int response_size = 1024; // Можно увеличить при необходимости
    char *response = (char *)malloc(response_size);
    if (!response) {
        ESP_LOGE(TAG, "Failed to allocate memory for MQTT connect response.");
        return false;
    }
    memset(response, 0, response_size);

    size_t packet_capacity = 1460;
    uint8_t *mqtt_connect_packet = (uint8_t *)malloc(packet_capacity);
    if (!mqtt_connect_packet) {
        ESP_LOGE(TAG, "Failed to allocate memory for MQTT connect packet.");
        free(response);
        return false;
    }
    memset(mqtt_connect_packet, 0, packet_capacity);

    int offset = 0;

    ESP_LOGI(TAG, "Establishing TCP connection to MQTT broker...");

    send_at_command("AT+CIPCLOSE", response, response_size, 5000, "CLOSE OK");
    vTaskDelay(pdMS_TO_TICKS(2000));

    snprintf(response, response_size, "AT+CIPSTART=\"TCP\",\"%s\",%d", BROKER_ADDRESS, BROKER_PORT);
    send_at_command(response, response, response_size, 20000, "CONNECT OK");
    if (!strstr(response, "CONNECT OK")) {
        ESP_LOGE(TAG, "Failed to establish TCP connection.");
        free(response);
        free(mqtt_connect_packet);
        return false;
    }

    vTaskDelay(pdMS_TO_TICKS(2000)); 

    ESP_LOGI(TAG, "Sending MQTT CONNECT packet...");

    // Создание MQTT CONNECT пакета
    int client_id_len  = strlen(imei);
    int username_len   = strlen(MQTT_USERNAME);
    int password_len   = strlen(MQTT_PASSWORD);

    // Фиксированный заголовок
    mqtt_connect_packet[offset++] = 0x10; // CONNECT packet (0001 0000)

    // Подсчёт оставшейся длины
    int remaining_length = 2 + 4 + 1 + 1 + 2 + 2
                         + client_id_len
                         + 2 + username_len
                         + 2 + password_len;

    // Кодирование оставшейся длины (Remaining Length)
    {
        int temp = remaining_length;
        do {
            uint8_t encoded_byte = temp % 128;
            temp /= 128;
            if (temp > 0) {
                encoded_byte |= 0x80;
            }
            mqtt_connect_packet[offset++] = encoded_byte;
        } while (temp > 0);
    }

    // Заголовок: Protocol Name ("MQTT")
    mqtt_connect_packet[offset++] = 0x00; // Protocol Name Length MSB
    mqtt_connect_packet[offset++] = 0x04; // Protocol Name Length LSB
    memcpy(&mqtt_connect_packet[offset], "MQTT", 4);
    offset += 4;

    mqtt_connect_packet[offset++] = 0x04; // Protocol Level
    mqtt_connect_packet[offset++] = 0xC2; // Connect Flags (username + password)
    mqtt_connect_packet[offset++] = 0x00; // Keep Alive MSB
    mqtt_connect_packet[offset++] = 0x3C; // Keep Alive LSB (60 секунд)

    // Client ID
    mqtt_connect_packet[offset++] = (client_id_len >> 8) & 0xFF;
    mqtt_connect_packet[offset++] =  client_id_len       & 0xFF;
    memcpy(&mqtt_connect_packet[offset], imei, client_id_len);
    offset += client_id_len;

    // Username
    mqtt_connect_packet[offset++] = (username_len >> 8) & 0xFF;
    mqtt_connect_packet[offset++] =  username_len       & 0xFF;
    memcpy(&mqtt_connect_packet[offset], MQTT_USERNAME, username_len);
    offset += username_len;

    // Password
    mqtt_connect_packet[offset++] = (password_len >> 8) & 0xFF;
    mqtt_connect_packet[offset++] =  password_len       & 0xFF;
    memcpy(&mqtt_connect_packet[offset], MQTT_PASSWORD, password_len);
    offset += password_len;
    
    
    /////Новая фигня 
    uart_flush(UART_PORT);
	vTaskDelay(pdMS_TO_TICKS(2000));


    // Отправка команды CIPSEND
    snprintf(response, response_size, "AT+CIPSEND=%d", offset);
    send_at_command(response, response, response_size, 10000, ">");
    if (!strstr(response, ">")) {
        ESP_LOGE(TAG, "Failed to initiate data send.");
        free(response);
        uart_flush(UART_PORT);
        free(mqtt_connect_packet);
        return false;
    }

    // Отправка MQTT CONNECT пакета
    uart_write_bytes(UART_PORT, (const char *)mqtt_connect_packet, offset);

    // Ожидание ответа (единственный вызов uart_read_bytes; если нужно — можно переписать более гибко)
    int len = uart_read_bytes(UART_PORT, (uint8_t *)response, response_size - 1, pdMS_TO_TICKS(10000));
    if (len > 0) {
        response[len] = '\0';
        ESP_LOGI(TAG, "Received data after SEND:\n%s", response);
        if (strstr(response, "SEND OK")) {
            ESP_LOGI(TAG, "MQTT CONNECT packet sent successfully.");
            free(response);
            free(mqtt_connect_packet);
            return true;
        }
        else if(strstr(response, "SEND FAIL")){
			ESP_LOGE(TAG, "Failed to send MQTT CONNECT packet with SEND FAIL.");
            free(response);
            uart_flush(UART_PORT);
            free(mqtt_connect_packet);
            return false;
		}
		else if(strstr(response, "ERROR")){
			ESP_LOGE(TAG, "Failed to send MQTT CONNECT packet with +CME ERROR.");
            free(response);
            uart_flush(UART_PORT);
            free(mqtt_connect_packet);
            return false;
		}
        else {
            ESP_LOGE(TAG, "Failed to send MQTT CONNECT packet with unknown error.");
            free(response);
            uart_flush(UART_PORT);
            free(mqtt_connect_packet);
            return false;
        }
    } else {
        ESP_LOGE(TAG, "No response after sending MQTT CONNECT packet len < 0.");
        free(response);
        free(mqtt_connect_packet);
        return false;
    }
}

void mqtt_poll_and_dispatch(void)
{
    uart_flush(UART_PORT);

    size_t capacity = 512;
    size_t len = 0;
    uint8_t *dyn_buf = (uint8_t *)malloc(capacity);
    if (!dyn_buf) {
        ESP_LOGE(TAG, "Fail allocate memory for dyn_buf");
        return;
    }

    int total_timeout_ms = 10000;

    while (total_timeout_ms > 0) {
        uint8_t temp[256];
        int r = uart_read_bytes(UART_PORT, temp, sizeof(temp), pdMS_TO_TICKS(200));
        if (r > 0) {
            if (len + r > capacity) {
                while (len + r > capacity) {
                    capacity *= 2;
                }
                uint8_t *new_ptr = (uint8_t *)realloc(dyn_buf, capacity);
                if (!new_ptr) {
                    ESP_LOGE(TAG, "realloc dyn_buf");
                    free(dyn_buf);
                    return;
                }
                dyn_buf = new_ptr;
            }
            memcpy(dyn_buf + len, temp, r);
            len += r;
        } else {
            total_timeout_ms -= 200;
        }
    }

    if (len == 0) {
        free(dyn_buf);
        return;
    }

    int pos = 0;
    while (pos < (int)len) {
        if (pos + 2 > (int)len) break;

        uint8_t packet_type_n_flags = dyn_buf[pos++];
        uint8_t packet_type = packet_type_n_flags & 0xF0;
        uint8_t qos = (packet_type_n_flags & 0x06) >> 1;

        int remaining_length = 0;
        int multiplier = 1;
        while (true) {
            if (pos >= (int)len) break;
            uint8_t encoded = dyn_buf[pos++];
            remaining_length += (encoded & 0x7F) * multiplier;
            if ((encoded & 0x80) == 0) break;
            multiplier *= 128;
            if (multiplier > 2097152) break;
        }

        if (pos + remaining_length > (int)len) {
            pos += (len - pos);
            break;
        }

        if (packet_type != 0x30) {
            pos += remaining_length;
            continue;
        }

        int parse_pos = pos;
        int left_in_packet = remaining_length;

        if (left_in_packet < 2) {
            pos += remaining_length;
            continue;
        }

        int topic_length = (dyn_buf[parse_pos] << 8) | dyn_buf[parse_pos + 1];
        parse_pos += 2;
        left_in_packet -= 2;

        if (topic_length > left_in_packet || parse_pos + topic_length > (int)len) {
            pos += remaining_length;
            continue;
        }

        char *topic_buf = (char *)malloc(topic_length + 1);
        if (!topic_buf) {
            pos += remaining_length;
            continue;
        }

        memcpy(topic_buf, &dyn_buf[parse_pos], topic_length);
        topic_buf[topic_length] = '\0';
        parse_pos += topic_length;
        left_in_packet -= topic_length;

        uint16_t packet_id = 0;
        if (qos == 1) {
            if (left_in_packet < 2) {
                free(topic_buf);
                pos += remaining_length;
                continue;
            }
            packet_id = (dyn_buf[parse_pos] << 8) | dyn_buf[parse_pos + 1];
            parse_pos += 2;
            left_in_packet -= 2;
        }

        int payload_len = left_in_packet;
        if (parse_pos + payload_len > (int)len || payload_len >= MQTT_MESSAGE_SIZE) {
            free(topic_buf);
            pos += remaining_length;
            continue;
        }

        char payload[MQTT_MESSAGE_SIZE];
        memcpy(payload, &dyn_buf[parse_pos], payload_len);
        payload[payload_len] = '\0';

        ESP_LOGI(TAG, "MQTT: topic='%s', payload='%s'", topic_buf, payload);
        
		if (strncmp(topic_buf, "command/", 8) == 0 && mqttQueueDevice) {
		    xQueueSend(mqttQueueDevice, payload, 0);
		} else if (strncmp(topic_buf, "payment/", 8) == 0 && mqttQueuePayment) {
		    xQueueSend(mqttQueuePayment, payload, 0);
		    if (qos == 1 && packet_id != 0){
		    	send_puback(packet_id);
		    }
		}
		else {
		    ESP_LOGW(TAG, "Received message on topic: %s", topic_buf);
		}

        free(topic_buf);
        pos += remaining_length;
    }

    free(dyn_buf);
}



bool mqtt_read_message(const char *expected_topic, char *payload_out, int payload_out_size)
{
    uart_flush(UART_PORT);
    size_t capacity = 512;   
    size_t len      = 0;     
    uint8_t *dyn_buf = (uint8_t *)malloc(capacity);
    if (!dyn_buf) {
        ESP_LOGE(TAG, "Failed to allocate memory for mqtt_read_message dyn_buf.");
        return false;
    }
    int total_timeout_ms = 10000;
    while (total_timeout_ms > 0) {
        uint8_t temp[256];
        int r = uart_read_bytes(UART_PORT, temp, sizeof(temp), pdMS_TO_TICKS(200));
        if (r > 0) {
            if (len + r > capacity) {
                while (len + r > capacity) {
                    capacity *= 2;
                }
                uint8_t *new_ptr = (uint8_t *)realloc(dyn_buf, capacity);
                if (!new_ptr) {
                    ESP_LOGE(TAG, "Failed to realloc mqtt_read_message dyn_buf.");
                    free(dyn_buf);
                    return false;
                }
                dyn_buf = new_ptr;
            }
            memcpy(dyn_buf + len, temp, r);
            len += r;
        } else {
            total_timeout_ms -= 200;
        }
        if (total_timeout_ms <= 0) {
            break;
        }
    }

    if (len == 0) {
        ESP_LOGW(TAG, "Нет новых MQTT сообщений (dyn_buf=0).");
        free(dyn_buf);
        return false;
    }
    {
        size_t dbg_len = (len < 512) ? len : 512; 
        uint8_t saved_byte = dyn_buf[dbg_len];
        dyn_buf[dbg_len] = '\0';
        ESP_LOGI(TAG, "Получено из UART (raw, макс 512 байт):\n%s", (char *)dyn_buf);
        dyn_buf[dbg_len] = saved_byte;
    }

    int pos = 0;
    while (pos < (int)len) {
        if (pos + 2 > (int)len) {
            ESP_LOGW(TAG, "Осталось %d байт, недостаточно даже на packet_type + RL.", (int)(len - pos));
            break;
        }

        uint8_t packet_type_n_flags = dyn_buf[pos++];
        uint8_t packet_type         = packet_type_n_flags & 0xF0; // верхние 4 бита
        uint8_t qos                 = (packet_type_n_flags & 0x06) >> 1;

        // Декодируем Remaining Length
        int remaining_length = 0;
        int multiplier = 1;
        while (true) {
            if (pos >= (int)len) {
                ESP_LOGW(TAG, "Remaining Length обрывается (pos=%d, len=%d).", pos, (int)len);
                break;
            }
            uint8_t encoded = dyn_buf[pos++];
            remaining_length += (encoded & 0x7F) * multiplier;
            if ((encoded & 0x80) == 0) {
                // конец
                break;
            }
            multiplier *= 128;
            if (multiplier > 2097152) {
                ESP_LOGW(TAG, "Remaining Length слишком велик > 2097152.");
                break;
            }
        }

        // Если пакет заявляет remaining_length, но данных меньше
        if (pos + remaining_length > (int)len) {
            ESP_LOGW(TAG, "Пакет (тип=0x%02X) говорит remaining_length=%d, но осталось %d байт. Пропускаем.",
                     packet_type, remaining_length, (int)(len - pos));
            pos += (len - pos); // сдвинемся в конец
            break;
        }

        ESP_LOGI(TAG, "MQTT-пакет: type=0x%02X, QoS=%d, remaining_length=%d", packet_type, qos, remaining_length);

        // Если это не PUBLISH (0x30), пропустим пакет
        if (packet_type != 0x30) {
            ESP_LOGW(TAG, "Это не PUBLISH (type=0x%02X). Пропускаем %d байт.", packet_type, remaining_length);
            pos += remaining_length;
            continue;
        }

        // Разбираем PUBLISH
        int parse_pos      = pos;
        int left_in_packet = remaining_length;

        // Считываем 2 байта длины топика
        if (left_in_packet < 2) {
            ESP_LOGW(TAG, "remaining_length=%d < 2, не хватает на topic_len.", left_in_packet);
            pos += remaining_length;
            continue;
        }
        int topic_length = (dyn_buf[parse_pos] << 8) | dyn_buf[parse_pos + 1];
        parse_pos     += 2;
        left_in_packet -= 2;

        if (topic_length > left_in_packet) {
            ESP_LOGW(TAG, "topic_length=%d, а осталось %d байт. Пропускаем.", topic_length, left_in_packet);
            pos += remaining_length;
            continue;
        }

        if (parse_pos + topic_length > (int)len) {
            ESP_LOGW(TAG, "Топик выходит за границы dyn_buf: parse_pos=%d, topic_len=%d, len=%d.",
                     parse_pos, topic_length, (int)len);
            pos += remaining_length;
            continue;
        }

        // Копируем топик
        char *topic_buf = (char *)malloc(topic_length + 1);
        if (!topic_buf) {
            ESP_LOGE(TAG, "Не удалось выделить память под topic_buf.");
            pos += remaining_length;
            continue;
        }
        memcpy(topic_buf, &dyn_buf[parse_pos], topic_length);
        topic_buf[topic_length] = '\0';
        parse_pos     += topic_length;
        left_in_packet -= topic_length;

        ESP_LOGI(TAG, "PUBLISH: topic='%s', QoS=%d, left_in_packet=%d", topic_buf, qos, left_in_packet);

        // Если QoS=1, пропускаем 2 байта Packet Identifier
        if (qos == 1) {
            if (left_in_packet < 2) {
                ESP_LOGW(TAG, "QoS=1, но осталось %d байт на PacketIdentifier?", left_in_packet);
                free(topic_buf);
                pos += remaining_length;
                continue;
            }
            parse_pos     += 2;
            left_in_packet -= 2;
        }

        int payload_len = left_in_packet;
        if (parse_pos + payload_len > (int)len) {
            ESP_LOGW(TAG, "Payload выходит за dyn_buf: parse_pos=%d, payload_len=%d, len=%d",
                     parse_pos, payload_len, (int)len);
            free(topic_buf);
            pos += remaining_length;
            continue;
        }

        // Сверяем топик
        bool match = (strcmp(topic_buf, expected_topic) == 0);
        free(topic_buf);

        if (!match) {
            ESP_LOGW(TAG, "Топик не совпадает с '%s'. Пропускаем payload.", expected_topic);
            pos += remaining_length;
            continue;
        }

        // Копируем payload
        if (payload_len >= payload_out_size) {
            ESP_LOGW(TAG, "payload_len=%d больше, чем наш буфер=%d. Пропускаем.", payload_len, payload_out_size);
            pos += remaining_length;
            continue;
        }
        memcpy(payload_out, &dyn_buf[parse_pos], payload_len);
        payload_out[payload_len] = '\0';

        ESP_LOGI(TAG, "✅ Наш TOPIC, payload: %s", payload_out);

        // Сдвигаем pos на конец пакета
        parse_pos += payload_len;
        pos       += remaining_length;

        // Нашли нужный пакет — освобождаем динамику и выходим
        free(dyn_buf);
        return true;
    }

    // Ни один пакет PUBLISH не подошёл
    ESP_LOGI(TAG, "Пакетов PUBLISH на тему '%s' не найдено в этом буфере.", expected_topic);
    free(dyn_buf);
    return false;
}



bool mqtt_subscribe(const char *topic) {
    size_t neededSize = 512;
    char *response = (char *)malloc(neededSize);
    if (!response) {
        ESP_LOGE(TAG, "Failed to allocate memory for mqtt_subscribe response.");
        return false;
    }
    memset(response, 0, neededSize);
    
    uint8_t mqtt_subscribe_packet[256];
    int offset = 0;

    int topic_len = strlen(topic);
    
    // Фиксированный заголовок (SUBSCRIBE, QoS=1)
    mqtt_subscribe_packet[offset++] = 0x82; // 0b10000010 (SUBSCRIBE, QoS=1)
    
    // Вычисление оставшейся длины
    int remaining_length = 2 + 2 + topic_len + 1;  // 2 байта ID + 2 байта длины топика + сам топик + 1 байт QoS
    int temp_remaining_length = remaining_length;
    do {
        uint8_t encoded_byte = temp_remaining_length % 128;
        temp_remaining_length /= 128;
        if (temp_remaining_length > 0) {
            encoded_byte |= 0x80;
        }
        mqtt_subscribe_packet[offset++] = encoded_byte;
    } while (temp_remaining_length > 0);

    // Packet Identifier (2 байта, любое значение)
    mqtt_subscribe_packet[offset++] = 0x00;
    mqtt_subscribe_packet[offset++] = 0x01;

    // Длина топика
    mqtt_subscribe_packet[offset++] = (topic_len >> 8) & 0xFF;
    mqtt_subscribe_packet[offset++] = topic_len & 0xFF;

    // Сам топик
    memcpy(&mqtt_subscribe_packet[offset], topic, topic_len);
    offset += topic_len;

    // QoS = 1
    mqtt_subscribe_packet[offset++] = 0x01;
    
    uart_flush(UART_PORT);
	vTaskDelay(pdMS_TO_TICKS(100));

    // Отправляем команду AT+CIPSEND
    snprintf(response, neededSize, "AT+CIPSEND=%d", offset);
    send_at_command(response, response, neededSize, 5000, ">");

    if (!strstr(response, ">")) {
        ESP_LOGE(TAG, "Failed to initiate data send.");
        free(response);
        return false;
    }

    // Отправляем пакет
    uart_write_bytes(UART_PORT, (const char *)mqtt_subscribe_packet, offset);
    // Освобождаем память перед возвратом
    free(response);
    return true;
}



static uint16_t mqtt_packet_id = 1;

bool mqtt_publish_qos1(const char *topic, const char *payload) {
    size_t neededSize = 512;
    // Используем uint8_t для буфера ответа, чтобы избежать проблем с типами при поиске бинарных данных
    uint8_t *response = (uint8_t *)malloc(neededSize);
    if (!response) {
        ESP_LOGE(TAG, "Failed to allocate memory for mqtt_publish response.");
        return false;
    }

    uart_flush(UART_PORT);
    vTaskDelay(pdMS_TO_TICKS(300));

    int offset = 0;
    ESP_LOGI(TAG, "Publishing message with QoS 1 to topic \"%s\"", topic);

    int topic_len = strlen(topic);
    int payload_len = strlen(payload);

    // [Fixed Header] + [Remaining Length] + [Topic Length] + [Topic] + [Packet ID] + [Payload]
    int remaining_length = 2 + topic_len + 2 + payload_len;

    // Выделяем память под пакет
    uint8_t *mqtt_publish_packet = (uint8_t *)malloc(remaining_length + 10); // +10 байт для заголовка и запаса
    if (!mqtt_publish_packet) {
        ESP_LOGE(TAG, "Failed to allocate memory for MQTT publish packet.");
        free(response);
        return false;
    }

    // Fixed Header: PUBLISH, DUP=0, QoS=1, RETAIN=0
    mqtt_publish_packet[offset++] = 0x32;

    // Remaining Length (кодирование)
    int temp_remaining_length = remaining_length;
    do {
        uint8_t encoded_byte = temp_remaining_length % 128;
        temp_remaining_length /= 128;
        if (temp_remaining_length > 0) encoded_byte |= 0x80;
        mqtt_publish_packet[offset++] = encoded_byte;
    } while (temp_remaining_length > 0);

    // Topic Name
    mqtt_publish_packet[offset++] = (topic_len >> 8) & 0xFF;
    mqtt_publish_packet[offset++] = topic_len & 0xFF;
    memcpy(&mqtt_publish_packet[offset], topic, topic_len);
    offset += topic_len;

    // Packet Identifier (обязательно для QoS > 0)
    uint16_t packet_id = mqtt_packet_id++;
    if (mqtt_packet_id == 0) mqtt_packet_id = 1; // ID 0 зарезервирован
    mqtt_publish_packet[offset++] = (packet_id >> 8) & 0xFF;
    mqtt_publish_packet[offset++] = packet_id & 0xFF;

    // Payload
    memcpy(&mqtt_publish_packet[offset], payload, payload_len);
    offset += payload_len;

    // --- Отправка данных через SIM800L ---

    // Используем временный буфер для AT-команд
    char at_cmd[32];
    snprintf(at_cmd, sizeof(at_cmd), "AT+CIPSEND=%d", offset);

    // Используем response буфер для ответа на AT-команду
    send_at_command(at_cmd, (char*)response, neededSize, 5000, ">");

    if (!strstr((char*)response, ">")) {
        count_fail_publish++;
        ESP_LOGE(TAG, "Failed to initiate data send. Modem did not respond with '>'.");
        uart_flush(UART_PORT);
        free(mqtt_publish_packet);
        free(response);
        if (count_fail_publish >= 3) {
            restart_sim800l();
            count_fail_publish = 0;
        }
        return false;
    }

    // Отправляем сам MQTT пакет
    uart_write_bytes(UART_PORT, (const char *)mqtt_publish_packet, offset);
    free(mqtt_publish_packet); // Память больше не нужна

    // --- УЛУЧШЕННАЯ ЛОГИКА ОЖИДАНИЯ ОТВЕТА ---

    bool send_ok_received = false;
    bool puback_received = false;
    bool error_occurred = false;

    TickType_t start_time = xTaskGetTickCount();
    const TickType_t timeout = pdMS_TO_TICKS(15000); // Общий таймаут 15 секунд

    ESP_LOGI(TAG, "Packet sent, waiting for SEND OK and PUBACK for PID %d...", packet_id);

    while (xTaskGetTickCount() - start_time < timeout) {
        // Читаем доступные данные из UART
        int len = uart_read_bytes(UART_PORT, response, neededSize - 1, pdMS_TO_TICKS(500));

        if (len > 0) {
            response[len] = '\0'; // Завершаем строку для strstr

            // 1. Проверяем на текстовые ответы
            if (strstr((char*)response, "SEND OK")) {
                ESP_LOGI(TAG, "SEND OK received.");
                send_ok_received = true;
            }
            if (strstr((char*)response, "SEND FAIL") || strstr((char*)response, "ERROR")) {
                ESP_LOGE(TAG, "Received SEND FAIL or ERROR from modem.");
                error_occurred = true;
                break; // Выходим из цикла при ошибке
            }

            // 2. Ищем PUBACK пакет в полученных данных
            for (int i = 0; i <= len - 4; ++i) {
                // Ищем заголовок PUBACK (0x40), длину (0x02) и сверяем Packet ID
                if (response[i] == 0x40 && response[i+1] == 0x02) {
                    uint16_t received_packet_id = (response[i+2] << 8) | response[i+3];
                    if (received_packet_id == packet_id) {
                        ESP_LOGI(TAG, "Received valid PUBACK for PID %d", packet_id);
                        puback_received = true;
                        break; // Выходим из внутреннего цикла for
                    }
                }
            }
        }

        // Если получены оба подтверждения, завершаем успешно
        if (send_ok_received && puback_received) {
            break;
        }
    }

    free(response);

    // Финальная проверка
    if (send_ok_received && puback_received) {
        ESP_LOGI(TAG, "QoS 1 publish successful for PID %d.", packet_id);
        count_fail_publish = 0;
        if (mqtt_watchdog_timer) xTimerReset(mqtt_watchdog_timer, 0);
        return true;
    } else {
        // Логируем, чего именно не хватило для успеха
        if (error_occurred) {
            ESP_LOGE(TAG, "QoS 1 publish failed due to modem error.");
        } else if (!send_ok_received) {
            ESP_LOGE(TAG, "QoS 1 publish failed: did not receive SEND OK.");
        } else if (!puback_received) {
            ESP_LOGE(TAG, "QoS 1 publish failed: received SEND OK, but no PUBACK for PID %d.", packet_id);
        } else {
            ESP_LOGE(TAG, "QoS 1 publish failed due to timeout.");
        }
        return false;
    }
}

/*
bool mqtt_publish_qos1(const char *topic, const char *payload) {
    size_t neededSize = 512;
    char *response = (char *)malloc(neededSize);
    if (!response) {
        ESP_LOGE(TAG, "Failed to allocate memory for mqtt_publish response.");
        return false;
    }
    memset(response, 0, neededSize);
    
    uart_flush(UART_PORT);
    vTaskDelay(pdMS_TO_TICKS(300));
    
    int offset = 0;
    ESP_LOGI(TAG, "Publishing message to topic \"%s\"", topic);

    int topic_len = strlen(topic);
    int payload_len = strlen(payload);

    int remaining_length = 2 + topic_len + 2 + payload_len;

    uint8_t *mqtt_publish_packet = (uint8_t *)malloc(remaining_length + 10); // запас
    if (!mqtt_publish_packet) {
        ESP_LOGE(TAG, "Failed to allocate memory for MQTT publish.");
        free(response);
        return false;
    }

    
    mqtt_publish_packet[offset++] = 0x32;

    int temp_remaining_length = remaining_length;
    do {
        uint8_t encoded_byte = temp_remaining_length % 128;
        temp_remaining_length /= 128;
        if (temp_remaining_length > 0) encoded_byte |= 0x80;
        mqtt_publish_packet[offset++] = encoded_byte;
    } while (temp_remaining_length > 0);

    // Тема
    mqtt_publish_packet[offset++] = (topic_len >> 8) & 0xFF;
    mqtt_publish_packet[offset++] = topic_len & 0xFF;
    memcpy(&mqtt_publish_packet[offset], topic, topic_len);
    offset += topic_len;

    // ✅ Packet ID (обязательно при QoS 1)
    uint16_t packet_id = mqtt_packet_id++;
    if (mqtt_packet_id == 0) mqtt_packet_id = 1; // MQTT запрещает ID 0
    mqtt_publish_packet[offset++] = (packet_id >> 8) & 0xFF;
    mqtt_publish_packet[offset++] = packet_id & 0xFF;

    // Payload
    memcpy(&mqtt_publish_packet[offset], payload, payload_len);
    offset += payload_len;

    vTaskDelay(100);

    snprintf(response, neededSize, "AT+CIPSEND=%d", offset);
    send_at_command(response, response, neededSize, 5000, ">");

    if (!strstr(response, ">")) {
        count_fail_publish++;
        ESP_LOGE(TAG, "Failed to initiate data send.");
        uart_flush(UART_PORT);
        free(mqtt_publish_packet);
        free(response);
        if(count_fail_publish >= 3){
            restart_sim800l();
            count_fail_publish = 0;
        }
        return false;
    }

    uart_write_bytes(UART_PORT, (const char *)mqtt_publish_packet, offset);
    free(mqtt_publish_packet);

    int len = uart_read_bytes(UART_PORT, (uint8_t *)response, neededSize - 1, pdMS_TO_TICKS(10000));

    if (len > 0) {
        response[len] = '\0';
        ESP_LOGI(TAG, "Received after SEND:\n%s", response);

        if (strstr(response, "SEND OK")) {
            ESP_LOGI(TAG, "Message sent, waiting for PUBACK...");

            // Чтение PUBACK
            int puback_len = uart_read_bytes(UART_PORT, (uint8_t *)response, neededSize - 1, pdMS_TO_TICKS(5000));
            if (puback_len >= 4) {
                uint8_t type = response[0];
                uint8_t rl = response[1];
                uint16_t received_packet_id = (response[2] << 8) | response[3];

                if (type == 0x40 && rl == 0x02 && received_packet_id == packet_id) {
                    ESP_LOGI(TAG, "Received valid PUBACK for packet_id 0x%04X", packet_id);
                    free(response);
                    count_fail_publish = 0;
                    if (mqtt_watchdog_timer) xTimerReset(mqtt_watchdog_timer, 0);
                    return true;
                } else {
                    ESP_LOGE(TAG, "Invalid PUBACK: Type=0x%02X, RL=%d, PID=0x%04X (expected 0x%04X)", type, rl, received_packet_id, packet_id);
                }
            } else {
                ESP_LOGE(TAG, "No valid PUBACK received after SEND OK");
            }
        } else if (strstr(response, "SEND FAIL")) {
            ESP_LOGE(TAG, "Failed to send MQTT PUBLISH packet.");
        } else if (strstr(response, "ERROR")) {
            ESP_LOGE(TAG, "Failed to send MQTT PUBLISH packet with ERROR");
        } else {
            ESP_LOGE(TAG, "Unknown Error.");
        }
    } else {
        ESP_LOGE(TAG, "No response after sending MQTT PUBLISH packet.");
    }

    free(response);
    return false;
}
*/

/*// Функция публикации сообщения MQTT
bool mqtt_publish_qos1(const char *topic, const char *payload) {
    size_t neededSize = 512;
    char *response = (char *)malloc(neededSize);
    if (!response) {
        ESP_LOGE(TAG, "Failed to allocate memory for mqtt_publish response.");
        return false;
    }
    memset(response, 0, neededSize);
    
	uart_flush(UART_PORT);
    vTaskDelay(pdMS_TO_TICKS(300));
    
    //uint8_t mqtt_publish_packet[1460];
    int offset = 0;

    ESP_LOGI(TAG, "Publishing message to topic \"%s\"", topic);

    // Построение MQTT PUBLISH пакета
    int topic_len = strlen(topic);
    int payload_len = strlen(payload);
    int remaining_length = 2 + topic_len + payload_len;
    
    
    // Выделяем динамическую память
    uint8_t *mqtt_publish_packet = (uint8_t *)malloc(remaining_length + 10); // +10 байт для заголовков
    if (!mqtt_publish_packet) {
        ESP_LOGE(TAG, "Failed to allocate memory for MQTT publish.");
        free(response);
        return false;
    }
    
    mqtt_publish_packet[offset++] = 0x32; // Тип пакета: PUBLISH, DUP=0, QoS=0, RETAIN=0
    // Кодирование оставшейся длины
    int temp_remaining_length = remaining_length;
    do {
        uint8_t encoded_byte = temp_remaining_length % 128;
        temp_remaining_length /= 128;
        if (temp_remaining_length > 0) {
            encoded_byte |= 0x80;
        }
        mqtt_publish_packet[offset++] = encoded_byte;
    } while (temp_remaining_length > 0);

    // Добавление темы
    mqtt_publish_packet[offset++] = (topic_len >> 8) & 0xFF; // Длина темы MSB
    mqtt_publish_packet[offset++] = topic_len & 0xFF;        // Длина темы LSB
    memcpy(&mqtt_publish_packet[offset], topic, topic_len);
    offset += topic_len;

    // Добавление полезной нагрузки
    memcpy(&mqtt_publish_packet[offset], payload, payload_len);
    offset += payload_len;
    
    vTaskDelay(100);

    // Отправка команды CIPSEND с длиной данных
    snprintf(response, neededSize, "AT+CIPSEND=%d", offset);
    send_at_command(response, response, neededSize, 5000, ">");

    if (!strstr(response, ">")) {
		count_fail_publish++;
        ESP_LOGE(TAG, "Failed to initiate data send.");
        uart_flush(UART_PORT);
        free(mqtt_publish_packet); // Освобождаем память перед выходом
        free(response);
        if(count_fail_publish >= 3){
			restart_sim800l();
			count_fail_publish = 0;
		}
        return false;
    }

    // Отправка MQTT PUBLISH пакета
    uart_write_bytes(UART_PORT, (const char *)mqtt_publish_packet, offset);

    // Ожидание ответа
    int len = uart_read_bytes(UART_PORT, (uint8_t *)response, sizeof(response) - 1, pdMS_TO_TICKS(10000));
    free(mqtt_publish_packet); // Освобождаем память после отправки
    
    if (len > 0) {
        response[len] = '\0';
        ESP_LOGI(TAG, "Received data after SEND:\n%s", response);
        if (strstr(response, "SEND OK")) {
		    ESP_LOGI(TAG, "Message sent, waiting for PUBACK...");
		
		    // Ожидаем PUBACK
		    int puback_len = uart_read_bytes(UART_PORT, (uint8_t *)response, neededSize - 1, pdMS_TO_TICKS(3000));
		    if (puback_len > 0) {
		        response[puback_len] = '\0';
		
		        if ((uint8_t)response[0] == 0x40 && (uint8_t)response[1] == 0x02) {
		            uint16_t received_packet_id = (response[2] << 8) | response[3];
		            if (received_packet_id == packet_id) {
		                ESP_LOGI(TAG, "Received valid PUBACK for packet_id 0x%04X", packet_id);
		                free(response);
		                return true;
		            } else 
		                ESP_LOGE(TAG, "PUBACK packet_id mismatch: expected 0x%04X, got 0x%04X", packet_id, received_packet_id);
		            }
		        } else {
		            ESP_LOGE(TAG, "Invalid PUBACK packet");
		        }
		    } else {
		        ESP_LOGE(TAG, "No PUBACK received after SEND OK");
		    }
		}

        if (strstr(response, "SEND OK")) {
            ESP_LOGI(TAG, "Message published successfully.");
            count_fail_publish = 0;
            if (mqtt_watchdog_timer) xTimerReset(mqtt_watchdog_timer, 0);
            free(response);
            return true;
        }
         else if(strstr(response, "SEND FAIL")) {
            ESP_LOGE(TAG, "Failed to send MQTT PUBLISH packet.");
            free(response);
            uart_flush(UART_PORT);
            return false;
        }
        else if(strstr(response, "ERROR")){
			ESP_LOGE(TAG, "Failed to send MQTT PUBLISH packet with ERROR");
			free(response);
			uart_flush(UART_PORT);
			return false;
		}
		else{
			ESP_LOGE(TAG, "Unknown Error.");
            free(response);
            uart_flush(UART_PORT);
            return false;
		}
    } else {
        ESP_LOGE(TAG, "No response after sending MQTT PUBLISH packet.");
        free(response);
        return false;
    }
}*/

bool mqtt_publish(const char *topic, const char *payload) {
    size_t neededSize = 512;
    char *response = (char *)malloc(neededSize);
    if (!response) {
        ESP_LOGE(TAG, "Failed to allocate memory for mqtt_publish response.");
        return false;
    }

    uart_flush(UART_PORT);
    vTaskDelay(pdMS_TO_TICKS(300));

    int offset = 0;
    ESP_LOGI(TAG, "Publishing message with QoS 0 to topic \"%s\"", topic);

    // --- Построение MQTT PUBLISH пакета ---
    int topic_len = strlen(topic);
    int payload_len = strlen(payload);
    int remaining_length = 2 + topic_len + payload_len;

    uint8_t *mqtt_publish_packet = (uint8_t *)malloc(remaining_length + 10); // +10 байт для заголовков
    if (!mqtt_publish_packet) {
        ESP_LOGE(TAG, "Failed to allocate memory for MQTT publish packet.");
        free(response);
        return false;
    }

    // Fixed Header: PUBLISH, DUP=0, QoS=0, RETAIN=0
    mqtt_publish_packet[offset++] = 0x30;

    // Remaining Length
    int temp_remaining_length = remaining_length;
    do {
        uint8_t encoded_byte = temp_remaining_length % 128;
        temp_remaining_length /= 128;
        if (temp_remaining_length > 0) {
            encoded_byte |= 0x80;
        }
        mqtt_publish_packet[offset++] = encoded_byte;
    } while (temp_remaining_length > 0);

    // Topic Name
    mqtt_publish_packet[offset++] = (topic_len >> 8) & 0xFF;
    mqtt_publish_packet[offset++] = topic_len & 0xFF;
    memcpy(&mqtt_publish_packet[offset], topic, topic_len);
    offset += topic_len;

    // Payload
    memcpy(&mqtt_publish_packet[offset], payload, payload_len);
    offset += payload_len;

    // --- Отправка данных через SIM800L ---
    snprintf(response, neededSize, "AT+CIPSEND=%d", offset);
    send_at_command(response, response, neededSize, 5000, ">");

    if (!strstr(response, ">")) {
        count_fail_publish++;
        ESP_LOGE(TAG, "Failed to initiate data send. Modem did not respond with '>'.");
        uart_flush(UART_PORT);
        free(mqtt_publish_packet);
        free(response);
        if (count_fail_publish >= 3) {
            restart_sim800l();
            count_fail_publish = 0;
        }
        return false;
    }

    // Отправляем MQTT пакет
    uart_write_bytes(UART_PORT, (const char *)mqtt_publish_packet, offset);
    free(mqtt_publish_packet); // Память больше не нужна

    // --- УЛУЧШЕННАЯ ЛОГИКА ОЖИДАНИЯ ОТВЕТА ---

    bool send_ok_received = false;
    bool error_occurred = false;

    TickType_t start_time = xTaskGetTickCount();
    const TickType_t timeout = pdMS_TO_TICKS(10000); // Общий таймаут 10 секунд

    ESP_LOGI(TAG, "Packet sent, waiting for SEND OK...");

    while (xTaskGetTickCount() - start_time < timeout) {
        // Читаем данные из UART с небольшим таймаутом
        // ИСПРАВЛЕНА КРИТИЧЕСКАЯ ОШИБКА: sizeof(response) заменен на neededSize
        int len = uart_read_bytes(UART_PORT, (uint8_t *)response, neededSize - 1, pdMS_TO_TICKS(500));

        if (len > 0) {
            response[len] = '\0';
            ESP_LOGD(TAG, "Received chunk from modem: %s", response);

            if (strstr(response, "SEND OK")) {
                ESP_LOGI(TAG, "SEND OK received.");
                send_ok_received = true;
                break; // Успех, выходим из цикла
            }
            if (strstr(response, "SEND FAIL") || strstr(response, "ERROR")) {
                ESP_LOGE(TAG, "Received SEND FAIL or ERROR from modem.");
                error_occurred = true;
                break; // Ошибка, выходим из цикла
            }
        }
    }

    // Финальная проверка и освобождение ресурсов
    if (send_ok_received) {
        ESP_LOGI(TAG, "QoS 0 message published successfully.");
        count_fail_publish = 0;
        if (mqtt_watchdog_timer) xTimerReset(mqtt_watchdog_timer, 0);
        free(response);
        return true;
    } else {
        if (error_occurred) {
            ESP_LOGE(TAG, "Failed to send MQTT packet: modem reported an error.");
        } else {
            ESP_LOGE(TAG, "Failed to send MQTT packet: no 'SEND OK' response within timeout.");
        }
        uart_flush(UART_PORT);
        free(response);
        return false;
    }
}
/*bool mqtt_publish(const char *topic, const char *payload) {
    size_t neededSize = 512;
    char *response = (char *)malloc(neededSize);
    if (!response) {
        ESP_LOGE(TAG, "Failed to allocate memory for mqtt_publish response.");
        return false;
    }
    memset(response, 0, neededSize);
    
	uart_flush(UART_PORT);
    vTaskDelay(pdMS_TO_TICKS(300));
    
    //uint8_t mqtt_publish_packet[1460];
    int offset = 0;

    ESP_LOGI(TAG, "Publishing message to topic \"%s\"", topic);

    // Построение MQTT PUBLISH пакета
    int topic_len = strlen(topic);
    int payload_len = strlen(payload);
    int remaining_length = 2 + topic_len + payload_len;
    
    
    // Выделяем динамическую память
    uint8_t *mqtt_publish_packet = (uint8_t *)malloc(remaining_length + 10); // +10 байт для заголовков
    if (!mqtt_publish_packet) {
        ESP_LOGE(TAG, "Failed to allocate memory for MQTT publish.");
        free(response);
        return false;
    }
    
    mqtt_publish_packet[offset++] = 0x30; // Тип пакета: PUBLISH, DUP=0, QoS=0, RETAIN=0
    // Кодирование оставшейся длины
    int temp_remaining_length = remaining_length;
    do {
        uint8_t encoded_byte = temp_remaining_length % 128;
        temp_remaining_length /= 128;
        if (temp_remaining_length > 0) {
            encoded_byte |= 0x80;
        }
        mqtt_publish_packet[offset++] = encoded_byte;
    } while (temp_remaining_length > 0);

    // Добавление темы
    mqtt_publish_packet[offset++] = (topic_len >> 8) & 0xFF; // Длина темы MSB
    mqtt_publish_packet[offset++] = topic_len & 0xFF;        // Длина темы LSB
    memcpy(&mqtt_publish_packet[offset], topic, topic_len);
    offset += topic_len;

    // Добавление полезной нагрузки
    memcpy(&mqtt_publish_packet[offset], payload, payload_len);
    offset += payload_len;
    
    vTaskDelay(100);

    // Отправка команды CIPSEND с длиной данных
    snprintf(response, neededSize, "AT+CIPSEND=%d", offset);
    send_at_command(response, response, neededSize, 5000, ">");

    if (!strstr(response, ">")) {
		count_fail_publish++;
        ESP_LOGE(TAG, "Failed to initiate data send.");
        uart_flush(UART_PORT);
        free(mqtt_publish_packet); // Освобождаем память перед выходом
        free(response);
        if(count_fail_publish >= 3){
			restart_sim800l();
			count_fail_publish = 0;
		}
        return false;
    }

    // Отправка MQTT PUBLISH пакета
    uart_write_bytes(UART_PORT, (const char *)mqtt_publish_packet, offset);

    // Ожидание ответа
    int len = uart_read_bytes(UART_PORT, (uint8_t *)response, sizeof(response) - 1, pdMS_TO_TICKS(10000));
    free(mqtt_publish_packet); // Освобождаем память после отправки
    
    if (len > 0) {
        response[len] = '\0';
        ESP_LOGI(TAG, "Received data after SEND:\n%s", response);
        if (strstr(response, "SEND OK")) {
            ESP_LOGI(TAG, "Message published successfully.");
            count_fail_publish = 0;
            if (mqtt_watchdog_timer) xTimerReset(mqtt_watchdog_timer, 0);
            free(response);
            return true;
        } else if(strstr(response, "SEND FAIL")) {
            ESP_LOGE(TAG, "Failed to send MQTT PUBLISH packet.");
            free(response);
            uart_flush(UART_PORT);
            return false;
        }
        else if(strstr(response, "ERROR")){
			ESP_LOGE(TAG, "Failed to send MQTT PUBLISH packet with ERROR");
			free(response);
			uart_flush(UART_PORT);
			return false;
		}
		else{
			ESP_LOGE(TAG, "Unknown Error.");
            free(response);
            uart_flush(UART_PORT);
            return false;
		}
    } else {
        ESP_LOGE(TAG, "No response after sending MQTT PUBLISH packet.");
        free(response);
        return false;
    }
}*/

void load_price_from_nvs() {
    nvs_handle_t my_handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE1, NVS_READONLY, &my_handle);
    if (err == ESP_OK) {
        int32_t stored_price = 0;
        err = nvs_get_i32(my_handle, NVS_KEY, &stored_price);
        if (err == ESP_OK) {
            litres_price = stored_price;
            ESP_LOGI(TAG, "Загружено значение из NVS: %d TL/L", litres_price);
        } else {
            ESP_LOGW(TAG, "Цена в NVS отсутствует, используется значение по умолчанию (%d TL/L)", litres_price);
        }
        nvs_close(my_handle);
    } else {
        ESP_LOGE(TAG, "Ошибка открытия NVS (%s)", esp_err_to_name(err));
    }
}


void save_price_to_nvs(int new_price) {
    nvs_handle_t my_handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE1, NVS_READWRITE, &my_handle);
    if (err == ESP_OK) {
        err = nvs_set_i32(my_handle, NVS_KEY, new_price);
        if (err == ESP_OK) {
            nvs_commit(my_handle);
            litres_price = new_price;
            ESP_LOGI(TAG, "Цена сохранена в NVS: %d TL/L", litres_price);
        } else {
            ESP_LOGE(TAG, "Ошибка сохранения цены в NVS (%s)", esp_err_to_name(err));
        }
        nvs_close(my_handle);
    } else {
        ESP_LOGE(TAG, "Ошибка открытия NVS для записи (%s)", esp_err_to_name(err));
    }
}

void parse_incoming_payment(const char *payload) {
    cJSON *root_payment = cJSON_Parse(payload);
    if (!root_payment) {
        ESP_LOGE(TAG, "Ошибка в парсинге JSON");
        return;
    }

    if(inactivity_timer){
       xTimerReset(inactivity_timer, 0);
    }

    cJSON *system    = cJSON_GetObjectItemCaseSensitive(root_payment, "system");
    cJSON *amount    = cJSON_GetObjectItemCaseSensitive(root_payment, "amount");
    cJSON *timestamp = cJSON_GetObjectItemCaseSensitive(root_payment, "timestamp");
    cJSON *trans_id =  cJSON_GetObjectItemCaseSensitive(root_payment, "trans_id");


    if (cJSON_IsString(system) && system->valuestring != NULL) {
        bool valid_system = false;

        //send_transaction_puback();

        if (strcmp(system->valuestring, "uzumbank") == 0) {
            valid_system = true;
            lcd_set_menu_state(MENU_PAYMENT_UZUM);
            vTaskDelay(pdMS_TO_TICKS(5000)); 
            
        } else if (strcmp(system->valuestring, "payme") == 0) {
            valid_system = true;
            lcd_set_menu_state(MENU_PAYMENT_PAYME);
            vTaskDelay(pdMS_TO_TICKS(5000)); 
        } else if (strcmp(system->valuestring, "click") == 0) {
            valid_system = true;
            lcd_set_menu_state(MENU_PAYMENT_CLICK);
            vTaskDelay(pdMS_TO_TICKS(5000)); 
        }

        if (!valid_system) {
            ESP_LOGW(TAG, "Неподдерживаемая платёжная система: %s", system->valuestring);
            cJSON_Delete(root_payment);
            return;
        }

        if(cJSON_IsString(trans_id) && (trans_id -> valuestring!= NULL)){
        	snprintf(transaction_id, sizeof(transaction_id), "%s", trans_id->valuestring);
        	ESP_LOGI(TAG, "Получен ID транзакия %s", transaction_id);
        	//send_transaction_puback();
        }
        else{
        	ESP_LOGI(TAG, "неверного типа trans_id");
        }

        ESP_LOGI(TAG, "Платёж от системы: %s", system->valuestring);
        if (cJSON_IsNumber(amount)) {
            added_cash = amount->valueint;

            if (added_cash > 0) {
                ESP_LOGI(TAG, "Пополнение счёта на %d", added_cash);
                
                current_payment_source = PAYMENT_SOURCE_EWALLET;
                session_ewallet_amount += added_cash; 
                ESP_LOGI(TAG, "Источник платежа для сессии установлен: БЕЗНАЛ. Сумма безнала: %d", session_ewallet_amount);

                deposit_cash += added_cash;
                total_cash = deposit_cash - spent_cash;
                if (total_cash < 0) total_cash = 0;

                if (litres_price > 0.0f) {
                    float new_sold_litres = (float)total_cash / litres_price;
                    if (new_sold_litres > sold_litres) {
                        float diff = new_sold_litres - sold_litres;
                        remaining_liters += diff;
                        sold_litres = new_sold_litres;
                    }
                    ESP_LOGI(TAG, "Обновлено remaining_liters: %.2f L (sold_litres=%.2f)", remaining_liters, sold_litres);
                }

                //send_transaction_message_epay(added_cash, transaction_id);

                lcd_set_menu_state(MENU_PAYMENT);
                ESP_LOGI(TAG, "Переключение на MENU_PAYMENT (deposit_cash=%d, total_cash=%d)", deposit_cash, total_cash);

                if (payment_refresh_timer) {
                    xTimerReset(payment_refresh_timer, 0);
                }

            } else {
                ESP_LOGI(TAG, "Пополнение 0 — игнорируем");
            }
        } else {
            ESP_LOGW(TAG, "Поле 'amount' отсутствует или неверного типа");
        }
    }

    cJSON_Delete(root_payment);
}

void save_inhibit_flag(bool enabled) {
    nvs_handle_t handle;
    if (nvs_open("storage", NVS_READWRITE, &handle) == ESP_OK) {
        nvs_set_u8(handle, "inhibit_flag", enabled ? 1 : 0);
        nvs_commit(handle);
        nvs_close(handle);
        ESP_LOGI("NVS", "Saved inhibit_flag = %d", enabled);
    } else {
        ESP_LOGE("NVS", "Failed to open NVS for inhibit_flag");
    }
}
static void kill_task(TaskHandle_t *handle)
{
    if (*handle == NULL) return;                   // уже удалена / не создана
    if (*handle == xTaskGetCurrentTaskHandle()) {  // мы внутри самой задачи
        *handle = NULL;                            // обнуляем, а затем…
        vTaskDelete(NULL);                         // …самоудаление
    } else {
        vTaskDelete(*handle);                      // удаляем со стороны
        *handle = NULL;
    }
}

static bool sim800l_gprs_connect(void)
{
    char r[128];
    send_at_command("AT+CGATT=1", r, sizeof(r),  5000, "OK");

    //APN
    snprintf(r, sizeof(r), "AT+CGDCONT=1,\"IP\",\"%s\"", apn);
    send_at_command(r, r, sizeof(r), 2000, "OK");

    snprintf(r, sizeof(r), "AT+CSTT=\"%s\",\"%s\",\"%s\"", apn, apn_user, apn_pass);
    send_at_command(r, r, sizeof(r), 5000, "OK");
    send_at_command("AT+CIICR", r, sizeof(r), 12000, "OK");

    //Get IP (успех видим по точке или двоеточию в выходе)
    send_at_command("AT+CIFSR", r, sizeof(r), 5000, ".");
    ESP_LOGI(TAG, "GPRS IP: %s", r);

    return true;    
}


bool open_bearer(char *resp, size_t sz)
{
    char cmd[64];

    /* 0.  Закрываем «висячий» HTTP и bearer, если они остались после крэша */
    send_at_command("AT+HTTPTERM", resp, sz, 3000, "OK");   /* игнорируем ответ */
    send_at_command("AT+SAPBR=0,1", resp, sz, 5000, "OK");  /* гарантированно DEACT */

    /* 1.  Конфигурируем профиль 1 */
    if (!send_at_command_true("AT+SAPBR=3,1,\"CONTYPE\",\"GPRS\"",
                              resp, sz, 3000, "OK"))
        return false;

    snprintf(cmd, sizeof(cmd), "AT+SAPBR=3,1,\"APN\",\"%s\"", apn);
    if (!send_at_command_true(cmd, resp, sz, 3000, "OK"))
        return false;

    if (apn_user[0]) {
        snprintf(cmd, sizeof(cmd), "AT+SAPBR=3,1,\"USER\",\"%s\"", apn_user);
        if (!send_at_command_true(cmd, resp, sz, 3000, "OK"))
            return false;
    }
    if (apn_pass[0]) {
        snprintf(cmd, sizeof(cmd), "AT+SAPBR=3,1,\"PWD\",\"%s\"", apn_pass);
        if (!send_at_command_true(cmd, resp, sz, 3000, "OK"))
            return false;
    }

    /* 2.  Открываем контекст */
    if (!send_at_command_true("AT+SAPBR=1,1", resp, sz, 15000, "OK"))
        return false;

    /* 3.  Проверяем, реально ли поднялся IP */
    if (!send_at_command_true("AT+SAPBR=2,1", resp, sz, 3000, "+SAPBR:"))
        return false;

    /* Ищем строку вида  +SAPBR: 1,1,"10.x.x.x" */
    bool up = strstr(resp, ",1") && !strstr(resp, "0.0.0.0");
    ESP_LOGI(TAG, "SAPBR=2,1 → %s", resp);
    if (!up) {
        /* Если IP не выдан — сразу закрываем, чтобы в модеме
           не остался «полуоткрытый» bearer, и сообщаем об ошибке.          */
        send_at_command("AT+SAPBR=0,1", resp, sz, 5000, "OK");
    }
    return up;
}


void escape_data_mode(void)
{
    uart_write_bytes(UART_PORT, "\x1A", 1);          // Ctrl-Z
    vTaskDelay(pdMS_TO_TICKS(500));                  // дать модему отчитаться
    uart_flush(UART_PORT);                           // зачистить мусор
}

void check_inhibit_on_boot()
{
    bool inhibit_on = load_inhibit_flag();
    if (inhibit_on) {
        ESP_LOGW(TAG, "Inhibit mode ON -> Machine locked");

        gpio_set_level(ENABLE_PIN, 1);
        send_command(0x02);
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


void parse_transaction_error(const char *payload){

	cJSON *root = cJSON_Parse(payload);

	if(!root){
		ESP_LOGE(TAG, "ошибка в парсинге JSON пакета при ошибки в транзакции");
		return;
	}

	cJSON *error = cJSON_GetObjectItemCaseSensitive(root, "error");

	if(cJSON_IsString(error) && (error ->valuestring != NULL)){
		if(strcmp(error->valuestring, "true") == 0){
			added_cash = 0;
		}
	}
}

void parse_incoming_json(const char *payload)
{
    cJSON *root = cJSON_Parse(payload);
    if (!root) {
        ESP_LOGE(TAG, "Ошибка разбора JSON: %s", cJSON_GetErrorPtr());
        return;
    }

    cJSON *price_item = cJSON_GetObjectItemCaseSensitive(root, "new_price_liter_cash"); 
    cJSON *update_firmware = cJSON_GetObjectItemCaseSensitive(root, "update_firmware");
    cJSON *sale_summ = cJSON_GetObjectItemCaseSensitive(root, "sale_summ");
    cJSON *filter = cJSON_GetObjectItemCaseSensitive(root, "filter");
    cJSON *inhibit = cJSON_GetObjectItemCaseSensitive(root, "inhibit");
    cJSON *encashment = cJSON_GetObjectItemCaseSensitive(root, "encashment");
    cJSON *language = cJSON_GetObjectItemCaseSensitive(root, "language");
    cJSON *aquabox_restart = cJSON_GetObjectItemCaseSensitive(root, "aquabox_restart");
    cJSON *pulse_to_litr_item = cJSON_GetObjectItemCaseSensitive(root, "pulse_to_litr");
    cJSON *timeout = cJSON_GetObjectItemCaseSensitive(root, "time_out");
    cJSON *operator = cJSON_GetObjectItemCaseSensitive(root, "operator");
    cJSON *start_button = cJSON_GetObjectItemCaseSensitive(root, "start_button");
    cJSON *stop_button = cJSON_GetObjectItemCaseSensitive(root, "stop_button");
    cJSON *ozon_button = cJSON_GetObjectItemCaseSensitive(root, "ozon_button");
    cJSON *encashment_confirmed = cJSON_GetObjectItemCaseSensitive(root, "encashment_confirmed");
    cJSON *version = cJSON_GetObjectItemCaseSensitive(root, "version");
    cJSON *bill_restart = cJSON_GetObjectItemCaseSensitive(root, "bill_restart");
    int pulse_to_litr = CALIBRATION_FACTOR;
    


    //////////////
    if (cJSON_IsNumber(pulse_to_litr_item)) {
            new_calib_factor = pulse_to_litr_item->valueint;
            update_calibration_factor(new_calib_factor);
    }
    ////////////////////////
    if(cJSON_IsString(update_firmware) && (update_firmware ->valuestring != NULL)){
		if (strcmp(update_firmware->valuestring, "true") == 0) {
		    ESP_LOGI(TAG, "OTA command received, stopping worker tasks…");
			ota_requested = true;
			
			
		    terminate_read_task          = true;
		    terminate_read_task_payment  = true;
		    terminate_publish_task       = true;
		    terminate_sim800l_task       = true;
		    terminate_lcd_task           = true;
		    terminate_dht_task           = true;
		    terminate_tds_task           = true;
		    terminate_water_system_task  = true;
		    
		
		    const TickType_t step = pdMS_TO_TICKS(50);
		    const TickType_t max  = pdMS_TO_TICKS(3000);
		    TickType_t waited = 0;
		    while (waited < max) {
		        if (!publish_task_handle)
		        {
		            ESP_LOGI(TAG, "All worker tasks stopped");
		            break;
		        }
		        vTaskDelay(step);
		        waited += step;
		    }
		    
		    /*if (read_task_handle || publish_task_handle || sim800l_task_handle || lcd_task_handle) {
             ESP_LOGW(TAG, "Some tasks did not stop. Forcing deletion...");
             if (read_task_handle) { vTaskDelete(read_task_handle); }
             if (read_task_payment_handle) { vTaskDelete(read_task_payment_handle); }
             if (publish_task_handle) { vTaskDelete(publish_task_handle); }
             if (sim800l_task_handle) { vTaskDelete(sim800l_task_handle); }
             if (lcd_task_handle) { vTaskDelete(lcd_task_handle); }
             if (dht_task_handle) { vTaskDelete(dht_task_handle); }
             if (tds_task_handle) { vTaskDelete(tds_task_handle); }
             if (water_system_task_handle) { vTaskDelete(water_system_task_handle); }
        }*/
		    /*char resp[256];
	        escape_data_mode();
	        vTaskDelay(pdMS_TO_TICKS(1200)); 

	        ESP_LOGI(TAG, "Closing TCP socket used by MQTT...");
	        send_at_command("AT+CIPCLOSE", resp, sizeof(resp), 5000, "CLOSE OK"); // Закрываем TCP-соединение
	
	        vTaskDelay(pdMS_TO_TICKS(500));
	
	        vTaskDelay(pdMS_TO_TICKS(1000));
	

	        ESP_LOGI(TAG, "Flushing UART buffer...");
	
	    
		   
		    uart_flush(UART_PORT);*/
		
		    ESP_LOGI(TAG, ">>> Launching OTA task …");
		    lcd_set_menu_state(MENU_OTA_UPDATE);
		    vTaskDelay(pdMS_TO_TICKS(1000));
		    start_ota_update();

			 
		}

			else{
				return;
			}    
		}

    //////////////////
        if (cJSON_IsString(encashment_confirmed) && encashment_confirmed->valuestring != NULL) {
            if (strcmp(encashment_confirmed->valuestring, "true") == 0) {
            	if (reset_sum_totalcash() == ESP_OK) {
            		ESP_LOGI(TAG, "sum_totalcash successfully reset.");
            	} else {
            		ESP_LOGE(TAG, "Failed to reset sum_totalcash!");
            	}
            }
        }
		
	/////////////
    if(cJSON_IsString(start_button) && (start_button->valuestring != NULL)){
		if(strcmp(start_button->valuestring, "true") == 0){
			water_event_t event = EVENT_START_PUMP;
    		xQueueSend(event_queue, &event, 0);
    	}
		else{
			return;
		}
	}
	
	////////////////
	
	if(cJSON_IsString(stop_button) && (stop_button->valuestring != NULL)){
		if(strcmp(stop_button->valuestring, "true") == 0){
			water_event_t event = EVENT_STOP_PUMP;
    		xQueueSendFromISR(event_queue, &event, 0);
    	}
		else{
			return;
		}
	}
	
	if(cJSON_IsString(bill_restart) && bill_restart->valuestring != NULL){
		if(strcmp(bill_restart->valuestring, "true") == 0){
			current_state = STATE_RESET;
		}
		else{
			return;
		}
		
	}
	
	
	/////////////
    
    if(cJSON_IsString(ozon_button) && (ozon_button->valuestring != NULL)){
		if(strcmp(ozon_button->valuestring, "true") == 0){
			water_event_t event = EVENT_OZON_START;
			xQueueSend(event_queue, &event, 0);
		}
		else{
			return;
		}    
    }
    
    /////////////////////
    if (cJSON_IsString(price_item) && (price_item->valuestring != NULL)) {
        int new_price = atoi(price_item->valuestring);
        if (litres_price != new_price) {
            save_price_to_nvs(new_price);
            litres_price = new_price;
            ESP_LOGI(TAG, "Цена обновлена: %d TL/L", litres_price);
            update_price(); 
        } else {
            ESP_LOGI(TAG, "Цена не изменилась: %d TL/L", litres_price);
        }
    } else {
        ESP_LOGW(TAG, "Поле 'new_price_liter_cash' отсутствует или неверного типа");
    }
    //////////////////////////////////////////////////////////
    if (cJSON_IsString(operator) && operator->valuestring != NULL) {
    if (strcmp(operator->valuestring, "beeline") == 0) {
        strcpy(apn, "internet.beeline.uz");
        strcpy(apn_user, "beeline");
        strcpy(apn_pass, "beeline");
    } else if (strcmp(operator->valuestring, "uzmobile") == 0) {
        strcpy(apn, "internet.uzmobile.uz");
        strcpy(apn_user, "");
        strcpy(apn_pass, "");
    } else if (strcmp(operator->valuestring, "ucell") == 0) {
        strcpy(apn, "internet");
        strcpy(apn_user, "");
        strcpy(apn_pass, "");
    } else if (strcmp(operator->valuestring, "mobiuz") == 0) {
        strcpy(apn, "internet");
        strcpy(apn_user, "");
        strcpy(apn_pass, "");
    } else if (strcmp(operator->valuestring, "humans") == 0) {
        strcpy(apn, "internet.humans.uz");
        strcpy(apn_user, "");
        strcpy(apn_pass, "");
    } else {
        return;
    }

    save_apn_to_nvs(apn, apn_user, apn_pass);
}
	
	
	////////////////
    if (cJSON_IsNumber(sale_summ)) {
        int added_cash = sale_summ->valueint;

        if(inactivity_timer){
           xTimerReset(inactivity_timer, 0);
        }
        if (added_cash > 0) {
			current_payment_source = PAYMENT_SOURCE_DISTANT;
            session_ewallet_amount += added_cash;
            ESP_LOGI(TAG, "Источник платежа для сессии установлен: БЕЗНАЛ (Ozon). Сумма безнала: %d", session_ewallet_amount);
			ozon_allowed = true;
            ESP_LOGI(TAG, "Пополнение счёта на %d", added_cash);

            int temp_total = deposit_cash + added_cash;

            deposit_cash = temp_total;
            total_cash = deposit_cash - spent_cash;
            if (total_cash < 0) total_cash = 0;
            
            new_total = deposit_cash;

            if (litres_price > 0.0f) {
                float new_sold_litres = (float)total_cash / litres_price;
                if (new_sold_litres > sold_litres) {
                    float diff = new_sold_litres - sold_litres;
                    remaining_liters += diff;
                    sold_litres = new_sold_litres;
                }
                ESP_LOGI(TAG, "Обновлено remaining_liters: %.2f L (sold_litres=%.2f)", remaining_liters, sold_litres);
            }

            lcd_set_menu_state(MENU_PAYMENT);
            ESP_LOGI(TAG, "Переключение на MENU_PAYMENT (deposit_cash=%d, total_cash=%d)", deposit_cash, total_cash);

            if (payment_refresh_timer) {
                xTimerReset(payment_refresh_timer, 0);
            }
            BaseType_t xHigherPriorityTaskWoken = pdFALSE;
		    BaseType_t xHigherPriorityTaskWoken2 = pdFALSE;
		    if (inactivity_timer != NULL) {
		        xTimerResetFromISR(inactivity_timer, &xHigherPriorityTaskWoken2);
		    }
		   if (xHigherPriorityTaskWoken || xHigherPriorityTaskWoken2) {
		       portYIELD_FROM_ISR();
		   }

        } else {
            ESP_LOGI(TAG, "Нет пополнения денег (или 0)");
        }
    } else {
        ESP_LOGW(TAG, "Поле 'sale_summ' отсутствует или неверного типа");
    }


    
    /////////////////////////////
    
    if (cJSON_IsString(inhibit) && inhibit->valuestring != NULL) {
    if (strcmp(inhibit->valuestring, "on") == 0) {
        gpio_set_level(ENABLE_PIN, 1);
        send_command(0x02);
        lcd_set_menu_state(MENU_INHIBIT);
        save_inhibit_flag(true);  
        vTaskDelay(pdMS_TO_TICKS(3000));
        lcd_set_menu_state(MENU_IDLE);
    }
    else if (strcmp(inhibit->valuestring, "off") == 0) {
        gpio_set_level(ENABLE_PIN, 0);
        water_event_t event = EVENT_RESET_ATM;
        xQueueSend(event_queue, &event, 0);
        lcd_set_menu_state(MENU_IDLE);
        save_inhibit_flag(false);  
    }
}

	///////////////////////////////
	if(cJSON_IsString(encashment) && encashment->valuestring != NULL){
		if(strcmp(encashment->valuestring, "on") == 0){
			reset_sum_totalcash();
			lcd_set_menu_state(MENU_INCASHMENT);
			vTaskDelay(pdMS_TO_TICKS(2000));
			lcd_set_menu_state(MENU_IDLE);
		}
		else{
			return;
		}
	}

	
	//////////////////////////////
	if(cJSON_IsString(language) && language->valuestring != NULL){
		if(strcmp(language->valuestring, "en") == 0){
			strcpy(current_language, "en");
		}
		else if(strcmp(language->valuestring, "ru") == 0){
			strcpy(current_language, "ru");
		}
		else if(strcmp(language->valuestring, "uz") == 0){
			strcpy(current_language, "uz");
		}
		else if(strcmp(language->valuestring, "tr") == 0){
            strcpy(current_language, "tr");
		}
		else{
			return;
		}
		
        if (save_interface_language(current_language) != ESP_OK) {
            ESP_LOGE(TAG, "Failed to save interface language to NVS");
        } else {
            ESP_LOGI(TAG, "Interface language saved to NVS: %s", current_language);
        }
	}
	
	/////////////
	
	if(cJSON_IsString(aquabox_restart) && aquabox_restart->valuestring != NULL){
		if(strcmp(aquabox_restart->valuestring, "restart") == 0){
			perform_soft_reset();
			esp_restart();
		}
		else{
			return;
		}
	}
	////////////////////////
	if(cJSON_IsNumber(pulse_to_litr_item) ){
		pulse_to_litr = pulse_to_litr_item->valueint;
	}
	
	
	//////////////////////////////
    extern char date[DATE_BUFFER_SIZE];
    if (cJSON_IsString(filter) && filter->valuestring != NULL) {
    	strncpy(date, filter->valuestring, DATE_BUFFER_SIZE - 1);
    	date[DATE_BUFFER_SIZE - 1] = '\0'; 
    	ESP_LOGI(TAG, "Дата замены фильтра обновлена: %s", date);
    	delete_filter_from_nvs();
    	save_filter_to_nvs(date);
	} else {
    	ESP_LOGW(TAG, "Поле 'filter' отсутствует или неверного типа");
	}
    cJSON_Delete(root);
    uart_flush(UART_PORT);
}


void load_saved_language() {
    char stored_lang[3] = {0};
    if (load_interface_language(stored_lang, sizeof(stored_lang)) == ESP_OK) {
        strcpy(current_language, stored_lang);
        ESP_LOGI(TAG, "Loaded saved language: %s", current_language);
    } else {
        ESP_LOGW(TAG, "No saved language found, defaulting to English");
        strcpy(current_language, "tr");
    }
    }

esp_err_t delete_transaction_from_nvs() {
    nvs_handle_t nvs_handle;
    esp_err_t err;

    // Открываем пространство имен
    err = nvs_open(NVS_NAMESPACE1, NVS_READWRITE, &nvs_handle);
    if (err != ESP_OK) {
        ESP_LOGE("NVS", "Failed to open NVS for deletion (%s)", esp_err_to_name(err));
        return err;
    }

    // Удаляем ключ
    err = nvs_erase_key(nvs_handle, NVS_TRANSACTION);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGW("NVS", "No pending transaction to delete.");
    } else if (err != ESP_OK) {
        ESP_LOGE("NVS", "Failed to erase key (%s)", esp_err_to_name(err));
        nvs_close(nvs_handle);
        return err;
    }

    // Подтверждаем изменения
    err = nvs_commit(nvs_handle);
    if (err != ESP_OK) {
        ESP_LOGE("NVS", "Failed to commit NVS erase (%s)", esp_err_to_name(err));
    }

    nvs_close(nvs_handle);
    return err;
}

char *load_transaction_from_nvs() {
    nvs_handle_t nvs_handle;
    esp_err_t err;
    size_t required_size = 0;

    err = nvs_open(NVS_NAMESPACE1, NVS_READONLY, &nvs_handle);
    if (err != ESP_OK) {
        ESP_LOGE("NVS", "Failed to open NVS (%s)", esp_err_to_name(err));
        return NULL;
    }

    err = nvs_get_str(nvs_handle, NVS_TRANSACTION, NULL, &required_size);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        nvs_close(nvs_handle);
        return NULL;
    }

    if (err != ESP_OK || required_size == 0) {
        ESP_LOGE("NVS", "Failed to get size of stored transaction (%s)", esp_err_to_name(err));
        nvs_close(nvs_handle);
        return NULL;
    }

    char *data = malloc(required_size);
    if (!data) {
        ESP_LOGE("NVS", "Failed to allocate memory for transaction");
        nvs_close(nvs_handle);
        return NULL;
    }

    err = nvs_get_str(nvs_handle, NVS_TRANSACTION, data, &required_size);
    if (err != ESP_OK) {
        ESP_LOGE("NVS", "Failed to read transaction from NVS (%s)", esp_err_to_name(err));
        free(data);
        nvs_close(nvs_handle);
        return NULL;
    }

    nvs_close(nvs_handle);
    return data;
}



esp_err_t add_transaction_to_queue(const char *json_data) {
    nvs_handle_t nvs_handle;
    esp_err_t err;

    err = nvs_open(NVS_NAMESPACE1, NVS_READWRITE, &nvs_handle);
    if (err != ESP_OK) {
        ESP_LOGE("NVS_QUEUE", "Error opening NVS handle (%s)", esp_err_to_name(err));
        return err;
    }

    // 1. Пытаемся прочитать существующую очередь
    size_t queue_size = 0;
    char *queue_data = NULL;
    err = nvs_get_str(nvs_handle, NVS_QUEUE_KEY, NULL, &queue_size);

    if (err == ESP_OK && queue_size > 1) { // queue_size > 1, т.к. минимум 1 символ + нуль-терминатор
        queue_data = malloc(queue_size);
        nvs_get_str(nvs_handle, NVS_QUEUE_KEY, queue_data, &queue_size);
    } else {
        // Очереди нет или она пуста
        queue_size = 0;
    }

    // 2. Формируем новую строку очереди
    size_t new_json_len = strlen(json_data);
    // Новый размер = (старая очередь) + (\n) + (новая транзакция) + (\0)
    size_t new_queue_size = (queue_size > 0 ? queue_size - 1 : 0) + (queue_size > 0 ? 1 : 0) + new_json_len + 1;
    char *new_queue_data = malloc(new_queue_size);

    if (queue_data) {
        // Если очередь уже была, копируем ее, добавляем разделитель и новую транзакцию
        snprintf(new_queue_data, new_queue_size, "%s\n%s", queue_data, json_data);
        free(queue_data);
    } else {
        // Если очередь была пуста, просто копируем новую транзакцию
        strcpy(new_queue_data, json_data);
    }

    // 3. Сохраняем новую, объединенную очередь
    err = nvs_set_str(nvs_handle, NVS_QUEUE_KEY, new_queue_data);
    if (err == ESP_OK) {
        err = nvs_commit(nvs_handle);
        ESP_LOGI("NVS_QUEUE", "Transaction added to queue.");
    } else {
        ESP_LOGE("NVS_QUEUE", "Failed to set new queue string!");
    }

    free(new_queue_data);
    nvs_close(nvs_handle);
    return err;
}


/**
 * @brief Загружает ПЕРВУЮ транзакцию из очереди.
 * @return Указатель на строку с транзакцией (нужно освободить) или NULL.
 */
char *load_first_transaction_from_queue() {
    nvs_handle_t nvs_handle;
    esp_err_t err;
    size_t queue_size = 0;

    err = nvs_open(NVS_NAMESPACE1, NVS_READONLY, &nvs_handle);
    if (err != ESP_OK) return NULL;

    // Получаем размер всей очереди
    err = nvs_get_str(nvs_handle, NVS_QUEUE_KEY, NULL, &queue_size);
    if (err != ESP_OK || queue_size == 0) {
        nvs_close(nvs_handle);
        return NULL;
    }

    char *queue_data = malloc(queue_size);
    nvs_get_str(nvs_handle, NVS_QUEUE_KEY, queue_data, &queue_size);
    nvs_close(nvs_handle);

    // Ищем первый разделитель '\n'
    char *newline_pos = strchr(queue_data, '\n');
    char *transaction = NULL;

    if (newline_pos != NULL) {
        // Нашли разделитель, значит в очереди несколько транзакций
        size_t tx_len = newline_pos - queue_data;
        transaction = malloc(tx_len + 1);
        strncpy(transaction, queue_data, tx_len);
        transaction[tx_len] = '\0';
    } else {
        // Разделителя нет, значит в очереди только одна транзакция
        transaction = malloc(queue_size);
        strcpy(transaction, queue_data);
    }

    free(queue_data);
    return transaction;
}


/**
 * @brief Удаляет ПЕРВУЮ транзакцию из очереди в NVS.
 */
esp_err_t delete_first_transaction_from_queue() {
    nvs_handle_t nvs_handle;
    esp_err_t err;
    size_t queue_size = 0;

    err = nvs_open(NVS_NAMESPACE1, NVS_READWRITE, &nvs_handle);
    if (err != ESP_OK) return err;

    // Читаем всю очередь
    err = nvs_get_str(nvs_handle, NVS_QUEUE_KEY, NULL, &queue_size);
    if (err != ESP_OK) {
        nvs_close(nvs_handle);
        return err; // Очереди нет, нечего удалять
    }

    char *queue_data = malloc(queue_size);
    nvs_get_str(nvs_handle, NVS_QUEUE_KEY, queue_data, &queue_size);

    char *newline_pos = strchr(queue_data, '\n');

    if (newline_pos != NULL) {
        // Если есть еще транзакции, сохраняем "хвост" очереди
        char *remaining_queue = newline_pos + 1;
        err = nvs_set_str(nvs_handle, NVS_QUEUE_KEY, remaining_queue);
    } else {
        // Если это была последняя транзакция, просто удаляем ключ
        err = nvs_erase_key(nvs_handle, NVS_QUEUE_KEY);
    }

    if (err == ESP_OK) {
        err = nvs_commit(nvs_handle);
        ESP_LOGI("NVS_QUEUE", "First transaction removed from queue.");
    }

    free(queue_data);
    nvs_close(nvs_handle);
    return err;
}

esp_err_t save_transaction_to_nvs(const char *json_data) {
    nvs_handle_t nvs_handle;
    esp_err_t err;

    // Открываем пространство имен
    err = nvs_open(NVS_NAMESPACE1, NVS_READWRITE, &nvs_handle);
    if (err != ESP_OK) {
        ESP_LOGE("NVS", "Error opening NVS handle (%s)", esp_err_to_name(err));
        return err;
    }

    // Сохраняем строку
    err = nvs_set_str(nvs_handle, NVS_TRANSACTION, json_data);
    if (err != ESP_OK) {
        ESP_LOGE("NVS", "Error writing JSON to NVS (%s)", esp_err_to_name(err));
        nvs_close(nvs_handle);
        return err;
    }

    // Подтверждаем запись
    err = nvs_commit(nvs_handle);
    if (err != ESP_OK) {
        ESP_LOGE("NVS", "Error committing changes to NVS (%s)", esp_err_to_name(err));
    }

    nvs_close(nvs_handle);
    return err;
}

esp_err_t store_sum_totalcash(int32_t value) {
    nvs_handle_t handle;
    esp_err_t err = nvs_open("aquabox", NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Error (%s) opening NVS handle!", esp_err_to_name(err));
        return err;
    }

    err = nvs_set_i32(handle, "sum_totalcash", value);
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    return err;
}

int32_t load_sum_totalcash(void) {
    nvs_handle_t handle;
    esp_err_t err = nvs_open("aquabox", NVS_READONLY, &handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Error (%s) opening NVS handle!", esp_err_to_name(err));
        return 0;
    }

    int32_t value = 0;
    err = nvs_get_i32(handle, "sum_totalcash", &value);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGW(TAG, "sum_totalcash not found, defaulting to 0");
        value = 0;
    } else if (err != ESP_OK) {
        ESP_LOGE(TAG, "Error (%s) reading sum_totalcash!", esp_err_to_name(err));
    }
    nvs_close(handle);

    return value;
}
esp_err_t reset_sum_totalcash(void) {
    nvs_handle_t handle;
    esp_err_t err;

    ESP_LOGI(TAG, "Resetting sum_totalcash...");

    // Открываем NVS
    err = nvs_open("aquabox", NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Error (%s) opening NVS handle!", esp_err_to_name(err));
        return err;
    }

    err = nvs_erase_key(handle, "sum_totalcash");
    if (err == ESP_ERR_NVS_NOT_FOUND) {
    } else if (err != ESP_OK) {
        nvs_close(handle);
        return err;
    } else {
        ESP_LOGI(TAG, "sum_totalcash deleted successfully.");
    }

    int32_t default_value = 0;
    err = nvs_set_i32(handle, "sum_totalcash", default_value);
    if (err != ESP_OK) {
        nvs_close(handle);
        return err;
    }

    err = nvs_commit(handle);
    if (err != ESP_OK) {
        nvs_close(handle);
        return err;
    }

    nvs_close(handle);
    vTaskDelay(pdMS_TO_TICKS(50));
    sum_totalcash = 0;
    int32_t new_value = load_sum_totalcash();

    return ESP_OK;
}


void nvs_init(){
	esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

}

// Функция для сохранения значения filter в NVS
esp_err_t save_filter_to_nvs(const char *filter_date) {
    nvs_handle_t nvs_handle;
    esp_err_t err;

    // Открываем NVS хранилище
    err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Ошибка открытия NVS (%s)", esp_err_to_name(err));
        return err;
    }

    // Записываем строку в NVS
    err = nvs_set_str(nvs_handle, NVS_KEY_FILTER, filter_date);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Ошибка записи в NVS (%s)", esp_err_to_name(err));
    } else {
        ESP_LOGI(TAG, "✅ Дата замены фильтра сохранена: %s", filter_date);
    }

    // Сохраняем изменения
    nvs_commit(nvs_handle);
    nvs_close(nvs_handle);

    return err;
}

esp_err_t delete_filter_from_nvs() {
    nvs_handle_t nvs_handle;
    esp_err_t err;

    // Открываем NVS хранилище
    err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Ошибка открытия NVS (%s)", esp_err_to_name(err));
        return err;
    }

    // Удаляем ключ из NVS
    err = nvs_erase_key(nvs_handle, NVS_KEY_FILTER);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Ошибка удаления ключа из NVS (%s)", esp_err_to_name(err));
    } else {
        ESP_LOGI(TAG, "Дата замены фильтра удалена");
    }

    // Сохраняем изменения
    nvs_commit(nvs_handle);
    nvs_close(nvs_handle);

    return err;
}

esp_err_t load_filter_from_nvs(char *filter_date, size_t max_size) {
    nvs_handle_t nvs_handle;
    esp_err_t err;
    size_t required_size = max_size;

    // Открываем NVS
    err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs_handle);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "NVS не содержит данные о дате фильтра (%s)", esp_err_to_name(err));
        return err;
    }

    // Читаем строку из NVS
    err = nvs_get_str(nvs_handle, NVS_KEY_FILTER, filter_date, &required_size);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "📅 Загружена дата замены фильтра: %s", filter_date);
    } else {
        ESP_LOGW(TAG, "Не удалось загрузить filter из NVS (%s)", esp_err_to_name(err));
    }

    nvs_close(nvs_handle);
    return err;
}


/////////////////////

esp_err_t save_interface_language(const char *lang) {
    nvs_handle handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Error opening NVS handle!");
        return err;
    }
    err = nvs_set_str(handle, NVS_KEY_LANGUAGE, lang);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Error setting language in NVS!");
        nvs_close(handle);
        return err;
    }
    err = nvs_commit(handle);
    nvs_close(handle);
    return err;
}

esp_err_t load_interface_language(char *lang, size_t max_len) {
    nvs_handle handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Error opening NVS handle for reading!");
        return err;
    }
    size_t required_size = max_len;
    err = nvs_get_str(handle, NVS_KEY_LANGUAGE, lang, &required_size);
    nvs_close(handle);
    return err;
}

void save_apn_to_nvs(const char* a, const char* u, const char* p) {
    nvs_handle_t handle;
    if (nvs_open("apn_store", NVS_READWRITE, &handle) == ESP_OK) {
        nvs_set_str(handle, "apn", a);
        nvs_set_str(handle, "user", u);
        nvs_set_str(handle, "pass", p);
        nvs_commit(handle);
        nvs_close(handle);
    }
}


bool load_inhibit_flag() {
    nvs_handle_t handle;
    uint8_t flag = 0;
    if (nvs_open("storage", NVS_READONLY, &handle) == ESP_OK) {
        nvs_get_u8(handle, "inhibit_flag", &flag);
        nvs_close(handle);
    }
    ESP_LOGI("NVS", "Loaded inhibit_flag = %d", flag);
    return flag == 1;
}

void load_apn_from_nvs() {
    nvs_handle_t handle;
    esp_err_t err;
    size_t len;

    // Значения по умолчанию — UCELL
    const char* default_apn  = "internet";
    const char* default_user = "";
    const char* default_pass = "";
    
    /*const char* default_apn  = "internet.beeline.uz";
    const char* default_user = "beeline";
    const char* default_pass = "beeline";*/

    // Буферы
    strcpy(apn, default_apn);
    strcpy(apn_user, default_user);
    strcpy(apn_pass, default_pass);

    bool needs_init = false;

    err = nvs_open("apn_store", NVS_READWRITE, &handle);
    if (err != ESP_OK) return;

    // Чтение APN
    len = sizeof(apn);
    if (nvs_get_str(handle, "apn", apn, &len) != ESP_OK) {
        needs_init = true;
    }

    // Чтение USER
    len = sizeof(apn_user);
    if (nvs_get_str(handle, "user", apn_user, &len) != ESP_OK) {
        needs_init = true;
    }

    // Чтение PASS
    len = sizeof(apn_pass);
    if (nvs_get_str(handle, "pass", apn_pass, &len) != ESP_OK) {
        needs_init = true;
    }

    // Если хотя бы одного ключа нет — записываем дефолты UCELL
    if (needs_init) {
        nvs_set_str(handle, "apn", default_apn);
        nvs_set_str(handle, "user", default_user);
        nvs_set_str(handle, "pass", default_pass);
        nvs_commit(handle);
    }

    nvs_close(handle);
}
// Функция для сохранения CALIBRATION_FACTOR в NVS
void save_calibration_factor(int factor) {
    nvs_handle_t my_handle;
    esp_err_t err = nvs_open("storage", NVS_READWRITE, &my_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Ошибка открытия NVS для сохранения калибровки: %s", esp_err_to_name(err));
        return;
    }

    err = nvs_set_i32(my_handle, "calib_factor", factor);
    if (err == ESP_OK) {
        err = nvs_commit(my_handle);
        if (err == ESP_OK) {
            ESP_LOGI(TAG, "Новый CALIBRATION_FACTOR (%d) успешно сохранен в NVS.", factor);
        } else {
            ESP_LOGE(TAG, "Ошибка подтверждения записи CALIBRATION_FACTOR в NVS: %s", esp_err_to_name(err));
        }
    } else {
        ESP_LOGE(TAG, "Ошибка записи CALIBRATION_FACTOR в NVS: %s", esp_err_to_name(err));
    }
    nvs_close(my_handle);
}

// Функция для загрузки CALIBRATION_FACTOR из NVS при старте
void load_calibration_factor(void) {
    nvs_handle_t my_handle;
    esp_err_t err = nvs_open("storage", NVS_READONLY, &my_handle);
    if (err == ESP_OK) {
        int32_t saved_factor = 0;
        err = nvs_get_i32(my_handle, "calib_factor", &saved_factor);
        if (err == ESP_OK) {
            CALIBRATION_FACTOR = saved_factor;
            ESP_LOGI(TAG, "Загружен CALIBRATION_FACTOR из NVS: %d", CALIBRATION_FACTOR);
        } else if (err == ESP_ERR_NVS_NOT_FOUND) {
            ESP_LOGI(TAG, "CALIBRATION_FACTOR не найден в NVS. Используется значение по умолчанию: %d", CALIBRATION_FACTOR);
        } else {
            ESP_LOGE(TAG, "Ошибка чтения CALIBRATION_FACTOR из NVS: %s", esp_err_to_name(err));
        }
        nvs_close(my_handle);
    }
}



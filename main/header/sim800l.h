#ifndef HEADER_SIM800L_H_
#define HEADER_SIM800L_H_
#include <stdbool.h>
#include "esp_err.h"




#ifdef __cplusplus
extern "C" {
#endif

#define UART_PORT UART_NUM_2
#define UART_TX_PIN 17
#define UART_RX_PIN 16
#define UART_BUFFER_SIZE 5000

#define UART_DRIVER_RX_SIZE 512 
#define UART_DRIVER_TX_SIZE 256


extern char apn[32];
extern char apn_user[32];
extern char apn_pass[32];


#define BROKER_ADDRESS "aquabox-client.uz"
#define BROKER_PORT 1883
//#define CLIENT_ID "ESP32_SIM800L"
#define MQTT_USERNAME "aqua_box"
#define MQTT_PASSWORD "1e[WKX30B[bK"


typedef enum {
    PAYMENT_SOURCE_UNDEFINED, 
    PAYMENT_SOURCE_CASH, 
    PAYMENT_SOURCE_DISTANT,     
    PAYMENT_SOURCE_EWALLET    
} payment_source_t;

/*volatile payment_source_t current_payment_source = PAYMENT_SOURCE_UNDEFINED;
volatile int session_ewallet_amount = 0;*/

void sim800l_uart_init(void);
void check_inhibit_on_boot();
bool send_at_command_true(const char *cmd, char *response, int resp_sz, int tout_ms, const char *expect);
void escape_data_mode(void);
bool mqtt_publish_qos1(const char *topic, const char *payload);
bool mqtt_read_message(const char *topic, char *payload, int payload_size);
esp_err_t save_transaction_to_nvs(const char *json_data);
esp_err_t delete_transaction_from_nvs();
bool mqtt_subscribe(const char *topic);
bool sim800l_init(void);
void reset_transaction_sent_flag(void);
bool mqtt_connect(void);
bool mqtt_publish(const char *topic, const char *payload);
void mqtt_read_and_log_status(void);
bool sim800l_get_imei_to_variable(void);
void parse_incoming_json(const char *json_data);
void send_registration_message();
void read_mqtt_messages();
void send_heartbeat_message();
void send_transaction_message();
void handle_payment_complete();
void send_transaction_message_once();
void parse_json(const char *json_string);
bool load_inhibit_flag() ;
esp_err_t store_sum_totalcash(int32_t value) ;
void nvs_init();
bool sim800_quality_of_signal(void);
void load_price_from_nvs();
esp_err_t save_filter_to_nvs(const char *filter_date);
esp_err_t delete_filter_from_nvs();
esp_err_t load_filter_from_nvs(char *filter_date, size_t max_size);
void send_encashments_message_once();
void send_encashment_message();
int32_t load_sum_totalcash(void);
esp_err_t reset_sum_totalcash(void);
esp_err_t store_pending_encashment(int sum_totalcash);
esp_err_t store_pending_encashment(int sum_totalcash);
bool read_pending_encashment(int *out_enc_sum);
int encode_remaining_length(uint8_t *buf, int length);
bool mqtt_publish_qos1(const char *topic, const char *payload);
bool wait_for_puback(uint16_t packet_id, int timeout_ms);
void clear_pending_transaction();
void clear_pending_encashment();
void check_and_send_pending_data();
bool read_pending_transaction(int *out_cash, float *out_litres, int *out_sum);
esp_err_t store_pending_transaction(int total_cash, float sold_litres, int sum_totalcash);
void send_at_command(const char *command, char *response, int response_size, int timeout_ms, const char *expected_response);
void load_saved_language();
esp_err_t save_interface_language(const char *lang);
esp_err_t load_interface_language(char *lang, size_t max_len);
void restart_sim800l();
bool mqtt_is_connected();
void configure_reset_pin(void);
void load_apn_from_nvs();
void save_apn_to_nvs(const char* a, const char* u, const char* p);
void parse_incoming_payment(const char *payload) ;
char *load_transaction_from_nvs();
esp_err_t add_transaction_to_queue(const char *json_data);
char *load_first_transaction_from_queue();
esp_err_t delete_first_transaction_from_queue();
void parse_transaction_error(const char *payload);
bool sim800l_get_imei_and_shutdown(char* imei_buffer, size_t buffer_size);
void save_calibration_factor(int factor);
void load_calibration_factor(void);

extern char imei[16];
extern char last_4_digits[5];



#ifdef __cplusplus
}
#endif

#endif 

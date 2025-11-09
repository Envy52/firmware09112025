#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_err.h"
#include "control_unit.h"
#include "driver/uart.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "bill_acceptor_ict104u.h"
#include <string.h>
#include "freertos/timers.h"
#include "esp_timer.h"

#define billacceptor_timer_period 3600000 // 1 час
volatile bool g_reset_bill_acceptor = false;

TimerHandle_t bill_acceptor_timer = NULL;

#define UART_PORT_NUM      UART_NUM_1
#define UART_TX_PIN        13
#define UART_RX_PIN        14
#define BUF_SIZE           (1024)
int delta_pulse_count;

#define MAX_RESET_ATTEMPTS 3

static struct BanknoteCounts s_banknote_counts = {0};
typedef enum {
	BILL_1000_UZS = 1000,
	BILL_2000_UZS = 2000,
	BILL_5000_UZS = 5000,
	BILL_10000_UZS = 10000,
	BILL_20000_UZS = 20000,
	BILL_50000_UZS = 50000,
	BILL_100000_UZS = 100000,
	BILL_200000_UZS = 200000
} uzs_nominal_t;

typedef enum {
	BILL_5_TRY = 5,
	BILL_10_TRY = 10,
	BILL_20_TRY = 20,
	BILL_50_TRY = 50,
	BILL_100_TRY = 100,
	BILL_200_TRY = 200
} try_nominal_t;



/*typedef enum {
	STATE_INIT = 0,
	STATE_WAIT_ENABLE_CONFIRMATION,
	STATE_POWER_ON,
	STATE_INSERT,
	STATE_ESCROW_VALIDATED,
	STATE_STACKING,
	STATE_REJECTING,
	STATE_ERROR,
	STATE_ENABLE_INSERT,
	STATE_DISABLE_INSERT,
	STATE_RESET
} bill_acceptor_state_t;

*/

#define TAG "ICT104U"

volatile bool motor_failure = false;
volatile bool bill_jam = false;
volatile bool bill_acceptor_inhibit_status = false;
volatile bool bill_sensor_problem = false;
volatile bool bill_stacker_open_problem = false;

volatile unsigned int total_bills;
bill_acceptor_state_t current_state = STATE_INIT;

void send_command(uint8_t cmd) {
    uart_write_bytes(UART_PORT_NUM, (const char *)&cmd, 1);
    uart_wait_tx_done(UART_PORT_NUM, pdMS_TO_TICKS(100));
}

void bill_acceptor_timer_callback(TimerHandle_t xTimer) {
    if (get_ict104u_total_bills() == 0) {
        ESP_LOGW(TAG, "Timer triggered: No money detected. Sending RESET...");
        trigger_bill_acceptor_reset();
        //send_command(0x30); // RESET
    } else {
        ESP_LOGI(TAG, "Timer triggered, but money is present. Skipping RESET.");
    }
}


void init_uart_ict_protocol(void)
{
    const uart_config_t uart_config = {
    		.baud_rate = 9600,
			.data_bits = UART_DATA_8_BITS,
			.parity = UART_PARITY_EVEN,
			.stop_bits = UART_STOP_BITS_1,
			.flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
			.source_clk = UART_SCLK_APB,
    };
    uart_param_config(UART_PORT_NUM, &uart_config);
    uart_driver_install(UART_PORT_NUM, BUF_SIZE * 2, BUF_SIZE * 2, 0, NULL, 0);
    uart_set_pin(UART_PORT_NUM, UART_TX_PIN, UART_RX_PIN, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    uart_flush(UART_PORT_NUM);


    bill_acceptor_timer = xTimerCreate("Timer Stacker", pdMS_TO_TICKS(billacceptor_timer_period), pdTRUE, NULL, bill_acceptor_timer_callback);

    if(!bill_acceptor_timer){
    	ESP_LOGE(TAG, "Ошибка при создании таймер купюроприемника");
    }
    else{
    	xTimerStart(bill_acceptor_timer, 0);
    }
}

int get_ict104u_total_bills(void)
{
    return total_bills;
}

void reset_ict104u_banknote_counts(void) {
    memset(&s_banknote_counts, 0, sizeof(struct BanknoteCounts));
    total_bills = 0;
    ESP_LOGI(TAG, "Banknote counters have been reset.");
}

void get_ict104u_banknote_details(struct BanknoteCounts *details) {
    if (details) {
        memcpy(details, &s_banknote_counts, sizeof(struct BanknoteCounts));
    }
}

void trigger_bill_acceptor_reset(void) {
    g_reset_bill_acceptor = true;
}

void state_billacceptor(void) {
	uint32_t uzs_bill_value = 0;
	//bill_acceptor_state_t current_state = STATE_INIT;
	int power_on_attempts = 0;

	int inhibit_retry_count = 0;
    int motor_fail_retry_count = 0;
	int jam_retry_count = 0;
	int sensor_retry_count = 0;

	int idle_cycles_for_status_check = 0;

	// (200мс чтение + 100мс задержка) * 100 циклов = 30 секунд.
    const int STATUS_CHECK_INTERVAL_CYCLES = 100;

    TickType_t last_status_check_time = 0;
    const TickType_t status_response_timeout = pdMS_TO_TICKS(10000);

	while (1) {
		if (g_reset_bill_acceptor) {
		    ESP_LOGW(TAG, "External reset triggered! Moving to STATE_RESET.");
		    current_state = STATE_ENABLE_INSERT;
		    //current_state = STATE_RESET;
		    g_reset_bill_acceptor = false;
		}

        // Watchdog купюрника
        if (last_status_check_time > 0 && (xTaskGetTickCount() - last_status_check_time) > status_response_timeout) {
            ESP_LOGE(TAG, "WATCHDOG: Bill acceptor did not respond to status check for 10 seconds. Forcing RESET.");
            current_state = STATE_RESET;
            last_status_check_time = 0;
        }


		switch (current_state) {

			case STATE_INIT:
				ESP_LOGI(TAG, "[STATE_INIT] Initializing...");
				init_uart_ict_protocol();
				motor_failure = false;
				bill_jam = false;
				bill_sensor_problem = false;
				bill_stacker_open_problem = false;
				bill_acceptor_inhibit_status = false;
				vTaskDelay(pdMS_TO_TICKS(500));
				current_state = STATE_POWER_ON;
				break;

			case STATE_POWER_ON: {
				ESP_LOGI(TAG, "[STATE_POWER_ON] Waiting for Power On signal (attempt %d/5)...", power_on_attempts + 1);
				uint8_t power_buf[16];
				int len = uart_read_bytes(UART_PORT_NUM, power_buf, sizeof(power_buf), pdMS_TO_TICKS(2000));

				bool signal_received = false;
				if (len > 0) {
					for (int i = 0; i < len; i++) {
						if (power_buf[i] == 0x80 || power_buf[i] == 0x8F) {
							ESP_LOGI(TAG, "Power On signal received. Sending ACK (0x02).");
							send_command(0x02);
							vTaskDelay(pdMS_TO_TICKS(100));
							power_on_attempts = 0;
							current_state = STATE_ENABLE_INSERT;
							signal_received = true;
							break;
						}
					}
				}

				if (!signal_received) {
					power_on_attempts++;
					if (power_on_attempts >= 3) {
						ESP_LOGE(TAG, "Failed to get Power On signal after 5 attempts. Triggering a full reset.");
						current_state = STATE_RESET;
					}
				}
				break;
			}

			case STATE_ENABLE_INSERT:
				ESP_LOGI(TAG, "[STATE_ENABLE_INSERT] Sending Enable command (0x3E)...");
				send_command(0x3E);
				current_state = STATE_INSERT;
				break;

			case STATE_INSERT: {
				uint8_t read_buf[32];
				int read_len = uart_read_bytes(UART_PORT_NUM, read_buf, sizeof(read_buf), pdMS_TO_TICKS(200));

				if (read_len > 0) {
                    idle_cycles_for_status_check = 0;
                    last_status_check_time = 0;
					for (int i = 0; i < read_len; i++) {
						switch(read_buf[i]) {
							case 0x81:
								bill_acceptor_inhibit_status = false;
								ESP_LOGI(TAG, "Escrow signal (0x81) detected.");
								if ((i + 1) < read_len) {
									uint8_t nominal_code = read_buf[++i];
									bool valid_bill = false;
									uzs_bill_value = 0;

									switch (nominal_code) {
										case 0x40: uzs_bill_value = BILL_10000_UZS;  valid_bill = true; s_banknote_counts.count_10000++; break;
										case 0x41: uzs_bill_value = BILL_1000_UZS;   valid_bill = true; s_banknote_counts.count_1000++; break;
										case 0x42: uzs_bill_value = BILL_5000_UZS;   valid_bill = true; s_banknote_counts.count_5000++; break;
										case 0x43: uzs_bill_value = BILL_10000_UZS;  valid_bill = true; s_banknote_counts.count_10000++; break;
										case 0x44: uzs_bill_value = BILL_50000_UZS;  valid_bill = true; s_banknote_counts.count_50000++; break;
										case 0x45: uzs_bill_value = BILL_100000_UZS; valid_bill = true; s_banknote_counts.count_100000++; break;
										case 0x46: uzs_bill_value = BILL_2000_UZS;   valid_bill = true; s_banknote_counts.count_2000++; break;
										case 0x47: uzs_bill_value = BILL_20000_UZS;  valid_bill = true; s_banknote_counts.count_20000++; break;
										case 0x48: uzs_bill_value = BILL_200000_UZS; valid_bill = true; s_banknote_counts.count_200000++; break;
									}

									if (valid_bill) {
										ESP_LOGI(TAG, "Bill value: %" PRIu32 " UZS. Sending Accept command (0x02)...", uzs_bill_value);
										send_command(0x02);
									} else {
										ESP_LOGW(TAG, "Unknown nominal code: 0x%02X. Sending Reject command (0x0F)...", nominal_code);
										send_command(0x0F);
									}
								} else {
									ESP_LOGE(TAG, "Error: Got 0x81 but no nominal byte followed!");
								}
								break;

							case 0x10:
								ESP_LOGI(TAG, "Confirmation: Bill Stacked (0x10). Adding %" PRIu32 " to total.", uzs_bill_value);
								if (uzs_bill_value > 0) {
									total_bills += uzs_bill_value;
									update_total_cash();
									uzs_bill_value = 0;
								}
								break;

							case 0x11:
								ESP_LOGW(TAG, "Confirmation: Bill Rejected and returned (0x11).");
								break;

							case 0x3E:
								ESP_LOGI(TAG, "Status OK: Bill Acceptor is Enabled (0x3E).");
								if (bill_acceptor_inhibit_status || motor_failure || bill_jam || bill_sensor_problem) {
									ESP_LOGI(TAG, "System recovered. Resetting all retry counters.");
									inhibit_retry_count = 0;
									motor_fail_retry_count = 0;
									jam_retry_count = 0;
									sensor_retry_count = 0;
								}
									bill_acceptor_inhibit_status = false;
									motor_failure = false;
									bill_jam = false;
									bill_sensor_problem = false;
								break;

							case 0x5E: // Inhibit
								inhibit_retry_count++;
								ESP_LOGW(TAG, "Status: Inhibit (0x5E). Attempt %d/%d.", inhibit_retry_count, MAX_RESET_ATTEMPTS);
								if (inhibit_retry_count >= MAX_RESET_ATTEMPTS) {
									ESP_LOGE(TAG, "Inhibit state is persistent. Flagging permanent error.");
									bill_acceptor_inhibit_status = true;
								}
								current_state = STATE_RESET;
							break;
							/*case 0x3E:
								ESP_LOGI(TAG, "Status OK: Bill Acceptor is Enabled (0x3E).");
								bill_acceptor_inhibit_status = false;
								break;*/

							case 0x20: // Motor Failure
								motor_fail_retry_count++;
								ESP_LOGW(TAG, "Status: Motor Failure (0x20). Attempt %d/%d.", motor_fail_retry_count, MAX_RESET_ATTEMPTS);
								if (motor_fail_retry_count >= MAX_RESET_ATTEMPTS) {
									ESP_LOGE(TAG, "Motor failure is persistent. Flagging permanent error.");
									motor_failure = true;
								}
									current_state = STATE_RESET;
									break;
							case 0x22: // Bill Jam
								jam_retry_count++;
								ESP_LOGW(TAG, "Status: Bill Jam (0x22). Attempt %d/%d.", jam_retry_count, MAX_RESET_ATTEMPTS);
								if (jam_retry_count >= MAX_RESET_ATTEMPTS) {
									ESP_LOGE(TAG, "Bill jam is persistent. Flagging permanent error.");
									bill_jam = true;
								}
									current_state = STATE_RESET;
									break;

							case 0x25: // Sensor Problem
								sensor_retry_count++;
								ESP_LOGW(TAG, "Status: Sensor Problem (0x25). Attempt %d/%d.", sensor_retry_count, MAX_RESET_ATTEMPTS);
								if (sensor_retry_count >= MAX_RESET_ATTEMPTS) {
									ESP_LOGE(TAG, "Sensor problem is persistent. Flagging permanent error.");
									bill_sensor_problem = true;
								}
									current_state = STATE_RESET;
									break;

							case 0x24:
								bill_stacker_open_problem = true;
								ESP_LOGE(TAG, "Status: Stacker Open (0x24).");
								break;
							case 0x29:
								ESP_LOGE(TAG, "Status: Bill Reject event (0x29).");
								break;
						}
						if (current_state != STATE_INSERT) break;
					}
				}
                else {
                    idle_cycles_for_status_check++;
                    if (idle_cycles_for_status_check >= STATUS_CHECK_INTERVAL_CYCLES) {
                        ESP_LOGI(TAG, "Periodic check (5 min idle): Sending Request Status (0x0C)");
                        send_command(0x0C);
                        idle_cycles_for_status_check = 0;
                        last_status_check_time = xTaskGetTickCount();
                    }
                }
				break;
			}

			case STATE_RESET:
				ESP_LOGW(TAG, "[STATE_RESET] Resetting all error flags and sending Reset command (0x30)...");
                /*motor_failure = false;
                bill_jam = false;
                bill_sensor_problem = false;
                bill_stacker_open_problem = false;
                */
                //bill_acceptor_inhibit_status = false;

				send_command(0x30);
				vTaskDelay(pdMS_TO_TICKS(2000));
				current_state = STATE_POWER_ON;
				break;

			default:
				ESP_LOGE(TAG, "Entered unknown state! Resetting...");
				current_state = STATE_RESET;
				break;
		}

		vTaskDelay(pdMS_TO_TICKS(100));
	}
}

void bill_acceptor_task(void *pvParameters) {
	ESP_LOGI(TAG, "Starting bill acceptor FSM task");
	state_billacceptor();
	vTaskDelete(NULL);
}



//void state_billacceptor(void){
//	uzs_nominal_t uz_bills;
//	bool activate_ok = false;
//	int retry = 0;
//
//	while(retry <= 3){
//		send_command(1);
//		vTaskDelay(pdMS_TO_TICKS(100));
//		send_command(2);
//
//		uint8_t buf[100];
//		int len = uart_read_bytes(UART_PORT_NUM, buf, sizeof(buf),pdMS_TO_TICKS(1000));
//
//		if(len > 0){
//			printf("received bytes %d", len);
//			for(int i = 0; i < len; i++){
//				if(buf[i] == 0x02){
//					ESP_LOGI(TAG, "Activate ICT from inhibit mode with 0x80");
//					activate_ok = true;
//					break;
//				}
//			  }
//			  if (activate_ok) {
//				    break;
//				}
//			}
//			vTaskDelay(pdMS_TO_TICKS(2000));
//			retry++;
//		}
//		uint8_t buf_validate[20];
//		int len_val = uart_read_bytes(UART_PORT_NUM, buf_validate, sizeof(buf_validate), pdMS_TO_TICKS(100));
//
//		bool validated_bill = false;
//
//		for (int i = 0; i < len_val; i++) {
//			if(buf_validate[i] == 0x81) {
//				ESP_LOGI(TAG, "Bill validated");
//				ESP_LOGW(TAG, "Bills Inserting");
//				validated_bill = true;
//				vTaskDelay(pdMS_TO_TICKS(1000));
//				uint8_t nominal_bill[100];
//				int len_bill = uart_read_bytes(UART_PORT_NUM, nominal_bill, sizeof(nominal_bill), pdMS_TO_TICKS(100));
//				if (nominal_bill[i] == 0x40 && validated_bill){
//					uz_bills = BILL_1000_UZS;
//				}
//				}
//			else {
//				ESP_LOGI(TAG, "Bill not validated");
//				return;
//			}
//		}
//
//
//}


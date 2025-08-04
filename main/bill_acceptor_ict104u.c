#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_err.h"
#include "control_unit.h"
#include "driver/uart.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "bill_acceptor_ict104u.h"
#include <string.h>

#define UART_PORT_NUM      UART_NUM_1
#define UART_TX_PIN        27
#define UART_RX_PIN        14
#define BUF_SIZE           (1024)
int delta_pulse_count;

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


typedef enum {
	STATE_INIT = 0,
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


#define TAG "ICT104U"

volatile bool motor_failure = false;
volatile bool checksum_error = false;
volatile bool bill_jam = false;
volatile bool bill_acceptor_enabled = false;
volatile bool bill_acceptor_inhibit_status = false;

volatile unsigned int total_bills;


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
}
void send_command(uint8_t cmd) {
    uart_write_bytes(UART_PORT_NUM, (const char *)&cmd, 1);
    uart_wait_tx_done(UART_PORT_NUM, pdMS_TO_TICKS(100));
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

void state_billacceptor(void) {
	uint32_t uzs_bill_value = 0;
	bill_acceptor_state_t current_state = STATE_INIT;

	while (1) {
		switch (current_state) {

			case STATE_INIT:
				ESP_LOGI(TAG, "[STATE_INIT] Initializing...");
				init_uart_ict_protocol();
				vTaskDelay(pdMS_TO_TICKS(500));
				current_state = STATE_POWER_ON;
				break;

			case STATE_POWER_ON: {
			    ESP_LOGI(TAG, "[STATE_POWER_ON] Waiting for Power On signal (0x80/0x8F)...");
			    uint8_t power_buf[16];
			    int len = uart_read_bytes(UART_PORT_NUM, power_buf, sizeof(power_buf), pdMS_TO_TICKS(2000));

			    if (len > 0) {
			        for (int i = 0; i < len; i++) {
			            if (power_buf[i] == 0x80 || power_buf[i] == 0x8F) {
			                ESP_LOGI(TAG, "Power On signal received. Sending ACK (0x02).");
			                send_command(0x02);
							vTaskDelay(pdMS_TO_TICKS(100));
			                current_state = STATE_ENABLE_INSERT;
			                break;
			            }
			        }
			    }
			    break;
			}

			case STATE_ENABLE_INSERT:
				ESP_LOGI(TAG, "[STATE_ENABLE_INSERT] Sending Enable command (0x3E)...");
				send_command(0x3E);
				ESP_LOGI(TAG, "Entering main operating loop...");
				current_state = STATE_INSERT;
				break;

			case STATE_INSERT: {
				uint8_t read_buf[32];
				int read_len = uart_read_bytes(UART_PORT_NUM, read_buf, sizeof(read_buf), pdMS_TO_TICKS(200));

				if (read_len > 0) {
					for (int i = 0; i < read_len; i++) {
						if (read_buf[i] == 0x81) {
							ESP_LOGI(TAG, "Escrow signal (0x81) detected.");

							if ((i + 1) < read_len) {
								uint8_t nominal_code = read_buf[i + 1];
								bool valid_bill = false;
								uzs_bill_value = 0;

								switch (nominal_code) {
									case 0x40: uzs_bill_value = BILL_10000_UZS;  valid_bill = true;  s_banknote_counts.count_10000++; break;
									case 0x41: uzs_bill_value = BILL_1000_UZS;   valid_bill = true;  s_banknote_counts.count_1000++; break;
									case 0x42: uzs_bill_value = BILL_5000_UZS;   valid_bill = true;  s_banknote_counts.count_5000++; break;
									case 0x43: uzs_bill_value = BILL_10000_UZS;  valid_bill = true;  s_banknote_counts.count_10000++; break;
									case 0x44: uzs_bill_value = BILL_50000_UZS;  valid_bill = true;  s_banknote_counts.count_50000++; break;
									case 0x45: uzs_bill_value = BILL_100000_UZS; valid_bill = true;  s_banknote_counts.count_100000++; break;
									case 0x46: uzs_bill_value = BILL_2000_UZS;   valid_bill = true;  s_banknote_counts.count_2000++; break;
									case 0x47: uzs_bill_value = BILL_20000_UZS;  valid_bill = true;  s_banknote_counts.count_20000++; break;
									case 0x48: uzs_bill_value = BILL_200000_UZS; valid_bill = true;  s_banknote_counts.count_200000++; break;
								}

								if (valid_bill) {
									ESP_LOGI(TAG, "Bill value: %" PRIu32 " UZS. Sending Accept command (0x02)...", uzs_bill_value);
									send_command(0x02);
								} else {
									ESP_LOGW(TAG, "Unknown nominal code: 0x%02X. Sending Reject command (0x0F)...", nominal_code);
									send_command(0x0F);
								}
								i++;
							} else {
								ESP_LOGE(TAG, "Error: Got 0x81 but no nominal byte followed!");
							}
						}
						else if (read_buf[i] == 0x10) {
							ESP_LOGI(TAG, "Confirmation: Bill Stacked (0x10). Adding %" PRIu32 " to total.", uzs_bill_value);
							if (uzs_bill_value > 0) {
								total_bills += uzs_bill_value;
								update_total_cash();
								uzs_bill_value = 0;
							}
						}
						else if (read_buf[i] == 0x11) {
							ESP_LOGW(TAG, "Confirmation: Bill Rejected and returned (0x11).");
						}
						else if (read_buf[i] == 0x29) {
							ESP_LOGE(TAG, "Status: Bill Reject (0x29)");
						}
					}
				}
				break;
			}

			case STATE_RESET:
				ESP_LOGW(TAG, "[STATE_RESET] Sending Reset command (0x30)...");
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
/*void state_billacceptor(void) {
	uzs_nominal_t uz_bills;
	bool activate_ok = false;
	bill_acceptor_state_t current_state = STATE_INIT;

	while (1) {
		switch (current_state) {
			case STATE_INIT:
				ESP_LOGI(TAG, "Initializing billacceptor");
				init_uart_ict_protocol();
				vTaskDelay(pdMS_TO_TICKS(500));
				current_state = STATE_POWER_ON;
				break;
			case STATE_POWER_ON:
			    ESP_LOGI(TAG, "Waiting for 0x80 or 0x8F from bill acceptor...");
			    uint8_t power_buf[50];
			    int len = uart_read_bytes(UART_PORT_NUM, power_buf, sizeof(power_buf), pdMS_TO_TICKS(2000));

			    if (len > 0) {
			        ESP_LOGI(TAG, "Received %d bytes:", len);
			        for (int i = 0; i < len; i++) {
			            printf("0x%02X ", power_buf[i]);
			            if (power_buf[i] == 0x80 || power_buf[i] == 0x8F) {
			                ESP_LOGI(TAG, "Got Power On command (0x80/0x8F), sending 0x02...");
			                send_command(0x02);
			                vTaskDelay(pdMS_TO_TICKS(1000));
			                uart_flush(UART_PORT_NUM);
			                current_state = STATE_INSERT;
			                break;
			            }
			        }
			        printf("\n");
			    } else {
			        ESP_LOGW(TAG, "No Power ON signal received");
			    }
			    break;
			case STATE_INSERT:
				uint8_t buf_validate[20];
				int len_val = uart_read_bytes(UART_PORT_NUM, buf_validate, sizeof(buf_validate), pdMS_TO_TICKS(100));
				for (int i = 0; i < len_val; i++) {
					if (buf_validate[i] == 0x81) {
						ESP_LOGI(TAG, "Bill validated");
						send_command(0x02);
						vTaskDelay(pdMS_TO_TICKS(100));
						current_state = STATE_ESCROW_VALIDATED;
						break;
					} else {
						send_command(0x0F);
						ESP_LOGI(TAG, "Bill not validated");
						current_state = STATE_POWER_ON;
					}
				}
				break;
			case STATE_ESCROW_VALIDATED:
				uint8_t nominal_bill[100];
				bool valid_bill = false;
				int len_bill = uart_read_bytes(UART_PORT_NUM, nominal_bill, sizeof(nominal_bill), pdMS_TO_TICKS(100));
					for (int i = 0; i < len_bill; i++) {
						switch (nominal_bill[i]){
							case 0x40:
								uz_bills = BILL_10000_UZS;
								valid_bill = true;
								break;
							case 0x41:
								uz_bills = BILL_1000_UZS;
								valid_bill = true;
								break;
							case 0x42:
								uz_bills = BILL_5000_UZS;
								valid_bill = true;
								break;
							case 0x43:
								uz_bills = BILL_10000_UZS;
								valid_bill = true;
								break;
							case 0x44:
								uz_bills = BILL_50000_UZS;
								valid_bill = true;
								break;
							case 0x45:
								uz_bills = BILL_100000_UZS;
								valid_bill = true;
								break;
							case 0x46:
								uz_bills = BILL_2000_UZS;
								valid_bill = true;
								break;
							case 0x47:
								uz_bills = BILL_20000_UZS;
								valid_bill = true;
								break;
							case 0x48:
								uz_bills = BILL_200000_UZS;
								valid_bill = true;
								break;
							default:
								ESP_LOGW(TAG, "Unknown nominal!");
								valid_bill = false;
								break;
						}
						if (valid_bill)
							break;
					}
					ESP_LOGI(TAG, "Accepted bill: %d UZS", uz_bills);
					if (uz_bills > 0 && valid_bill) {
							uint8_t request_accept = 0x02;
							uart_write_bytes(UART_PORT_NUM, (const char *)&request_accept, 1);
							current_state = STATE_STACKING;
					} else {
						ESP_LOGW(TAG, "No valid nominal, rejecting.");
						current_state = STATE_REJECTING;
					}
					break;

			case STATE_STACKING:
				uint8_t stack_confirm[10];
				int len_confirm = uart_read_bytes(UART_PORT_NUM, stack_confirm, sizeof(stack_confirm), pdMS_TO_TICKS(500));

				for (int i = 0; i < len_confirm; i++) {
					if (stack_confirm[i] == 0x10) {
						ESP_LOGI(TAG, "Bill Stacked");
						ESP_LOGI(TAG, "Bill Stacked: +%d", uz_bills);
						total_bills += uz_bills; // обновляем
						update_total_cash(); // пересчёт денег и литров
						current_state = STATE_INSERT;
						break;
					} else if (stack_confirm[i] == 0x11) {
						ESP_LOGI(TAG, "Bill rejected and returned!");
						current_state = STATE_REJECTING;
						break;
					}

				}

				break;

			case STATE_REJECTING:
				uint8_t request_reject = 0x0f;
				uart_write_bytes(UART_PORT_NUM, (const char *)&request_reject,1);

				uint8_t reject_confirm[10];
				int len_reject =
					uart_read_bytes(UART_PORT_NUM, reject_confirm,
									sizeof(reject_confirm), pdMS_TO_TICKS(500));
				for (int i = 0; i < len_reject; i++) {
					if (reject_confirm[i] == 0x11) {
						ESP_LOGI(TAG, "Reject confirmed");
						break;
					}
				}

				current_state = STATE_INSERT;

				break;

				case STATE_ERROR:
					uint8_t request_status = 0x0C;
					uart_write_bytes(UART_PORT_NUM, (const char *)&request_status,
									 1);

					uint8_t status_response[10];
					int len_error = uart_read_bytes(UART_PORT_NUM, status_response,
											  sizeof(status_response),
											  pdMS_TO_TICKS(500));

					if (len_error > 0) {
						for (int i = 0; i < len_error; i++) {
							ESP_LOGI(TAG, "Bill Acceptor Status: 0x%02X",
									 status_response[i]);

							switch (status_response[i]) {
							case 0x20:
								ESP_LOGW(TAG, "Motor Failure");
								motor_failure = true;
								break;
							case 0x21:
								ESP_LOGW(TAG, "Checksum Error");
								checksum_error = true;
								break;
							case 0x22:
								ESP_LOGW(TAG, "Bill Jam");
								bill_jam = true;
								break;
							case 0x3E:
								ESP_LOGI(TAG, "Bill Acceptor Enabled");
								bill_acceptor_enabled = true;
								break;
							case 0x5E:
								ESP_LOGI(TAG, "Bill Acceptor Inhibit Status");
								bill_acceptor_inhibit_status = true;
								break;
							default:
								ESP_LOGI(TAG, "Unknown status");
								break;
							}
						}
						if (bill_jam) {
							current_state = STATE_RESET;
						} else {
							current_state = STATE_INSERT;
						}
					}
					break;
				case STATE_RESET:
					uint8_t reset = 0x30;
					uart_write_bytes(UART_PORT_NUM, (const char*)&reset, 1);

					current_state = STATE_POWER_ON;

					break;

				case STATE_ENABLE_INSERT:
					uint8_t enable = 0x3e;
					ESP_LOGI(TAG, "Enabled bill insert");
					uart_write_bytes(UART_PORT_NUM, (const char *)&enable, 1);
					current_state = STATE_INSERT;

					break;
				case STATE_DISABLE_INSERT:
					uint8_t disable = 0x5e;
					ESP_LOGI(TAG, "Disabled bill insert");
					uart_write_bytes(UART_PORT_NUM, (const char *)&disable, 1);
					current_state = STATE_INSERT;

					break;
		}
		vTaskDelay(pdMS_TO_TICKS(100));

	}


}*/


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


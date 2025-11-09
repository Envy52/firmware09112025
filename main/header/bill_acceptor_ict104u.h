/*
 * bill_acceptor_ict104u.h
 *
 *  Created on: 23 июн. 2025 г.
 *      Author: hp
 */

#ifndef MAIN_HEADER_BILL_ACCEPTOR_ICT104U_H_
#define MAIN_HEADER_BILL_ACCEPTOR_ICT104U_H_


#ifdef __cplusplus
extern "C" {
#endif

struct BanknoteCounts {
    int count_1000;
    int count_2000;
    int count_5000;
    int count_10000;
    int count_20000;
    int count_50000;
    int count_100000;
    int count_200000;
};
typedef enum {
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




void bill_acceptor_task(void *pvParameters);
void init_uart_ict_protocol(void);
int get_ict104u_total_bills(void);
void get_ict104u_banknote_details(struct BanknoteCounts *details);
void reset_ict104u_banknote_counts(void);
void trigger_bill_acceptor_reset(void);
void send_command(uint8_t cmd);

#ifdef __cplusplus
}
#endif

#endif 


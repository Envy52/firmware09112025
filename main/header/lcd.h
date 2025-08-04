
 
#ifndef HEADER_MAIN_LCD_H_
#define HEADER_MAIN_LCD_H_

typedef enum {
    MENU_IDLE,      
    MENU_PAYMENT,   
    MENU_RUNNING,  
    MENU_OZON,
    MENU_REGISTER,
    MENU_INIT,
    MENU_THANK,
    MENU_INCASHMENT,
    MENU_UPDATE_PRICE,
    MENU_INSERT_BALANCE,
    MENU_INHIBIT,
    MENU_WARNING,
    MENU_PAYMENT_UZUM,
    MENU_PAYMENT_PAYME,
    MENU_PAYMENT_CLICK,
    MENU_OTA_UPDATE,
    MENU_FILL
} menu_state_t;

extern menu_state_t current_menu_state;
extern char *imei_start;

#ifdef __cplusplus
extern "C" {
#endif

#define DATE_BUFFER_SIZE 20
#include "esp_err.h"
esp_err_t lcd_init(void);
void lcd_show_zero_cash(void);
esp_err_t lcd_send_byte(uint8_t data, uint8_t mode);
void lcd_set_cursor(uint8_t row, uint8_t col);
void lcd_display_string(const char *str);
void lcd_display_message(void);
void update_display();
void lcd_display_string_clean(uint8_t row, const char *str);
void lcd_display_dynamic_data(int sum_cash, float sold_litres);
void lcd_display_dynamic_data1(int sum_cash, float remaining_liters);
void lcd_display_dynamic_data2(int sum_cash, float pending_liters);
void lcd_clear(void);
void lcd_set_menu_state(menu_state_t state);
void menu_display(void);
void lcd_display_message_ozon(void);
void update_price();
void show_balance_screen();
void create_lira_symbol();
void lcd_create_custom_char(unsigned char location, unsigned char charmap[8]);
void lcd_display_custom_char(unsigned char location);
void lcd_registation_imei_device(void);
void lcd_display_string_utf8(const char *str);

#ifdef __cplusplus
}
#endif

#endif 

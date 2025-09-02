#include "lcd.h"
#include "driver/i2c.h"
#include "esp_log.h"
#include "sim800l.h"
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/timers.h"
#include "esp_timer.h"
#include "control_unit.h"
#include "freertos/semphr.h"
#include "header/mqtt_manager.h"
#define LCD_LINE_LENGTH 20
#define OZON_TIMER_DURATION 10
#define INACTIVITY_TIMEOUT_MS 180000


// --- Пользовательские символы для индикатора Wi-Fi ---

// Адреса в CGRAM (память символов)
#define WIFI_SYMBOL_LEVEL_1 0
#define WIFI_SYMBOL_LEVEL_2 1
#define WIFI_SYMBOL_LEVEL_3 2
#define WIFI_SYMBOL_NO_CONN 3

// Символ: Wi-Fi, слабый сигнал (1 палочка)
const uint8_t wifi_level_1[8] = {
    0b00000,
    0b00000,
    0b00000,
    0b00000,
    0b00000,
    0b00000,
    0b00100,
    0b00000
};

// Символ: Wi-Fi, средний сигнал (2 палочки)
const uint8_t wifi_level_2[8] = {
    0b00000,
    0b00000,
    0b00000,
    0b00000,
    0b01110,
    0b00100,
    0b00100,
    0b00000
};

// Символ: Wi-Fi, сильный сигнал (3 палочки)
const uint8_t wifi_level_3[8] = {
    0b11111,
    0b01110,
    0b01110,
    0b00100,
    0b01110,
    0b00100,
    0b00100,
    0b00000
};
// Символ: Нет Wi-Fi (перечеркнутый) - можно создать свой вариант
const uint8_t wifi_no_connection[8] = {
    0b10001,
    0b01010,
    0b00100,
    0b01010,
    0b10001,
    0b00000,
    0b00000,
    0b00000
};

static SemaphoreHandle_t lcd_mutex = NULL;
char current_language[3] = "en";
extern  int new_total;
extern TimerHandle_t ozon_timer;
static volatile int ozon_time_remaining = 0;
static menu_state_t previous_state = MENU_IDLE; 
extern volatile bool ozon_blocking; 

extern int added_cash;
extern volatile bool ota_requested;

static int64_t last_display_update_time = 0;
#define DISPLAY_REFRESH_INTERVAL_US (60 * 1000000)
TimerHandle_t idle_refresh_timer = NULL;
#define IDLE_REFRESH_INTERVAL_MS 30000


static char prev_line0[30] = "";
static char prev_line1[30] = "";
static char prev_line2[30] = "";
static char prev_line3[30] = "";

static char prev_lin0[30] = "";
static char prev_lin1[30] = "";
static char prev_lin2[30] = "";
static char prev_lin3[30] = "";

char lin0[21], lin1[21], lin2[21], lin3[21];

char line0[30], line1[30], line2[30], line3[30];
extern float dispensed_liters; 
static float lastRemainingLiters = -1.0f; 
static float lastDispensedLiters = -1.0f;
static int lastTotalCash = -1; 
extern void ozon_timer_callback(TimerHandle_t xTimer);

extern TimerHandle_t inactivity_display_timer;
extern int inactivity_seconds_remaining;  // 180 сек
#define LCD_ADDR 0x27  
#define LCD_CMD 0
#define LCD_CHR 1
#define LCD_BACKLIGHT 0x08
#define LCD_NOBACKLIGHT 0x00
#define EN 0b00000100
#define I2C_MASTER_NUM I2C_NUM_0
#define I2C_MASTER_SDA_IO 21
#define I2C_MASTER_SCL_IO 22
#define I2C_MASTER_FREQ_HZ 55000

extern char help_telephone[20];
char buffer_imei[20];
//char date[] = "29.01.2025";
char date[DATE_BUFFER_SIZE] = "";
char buffer_filter[20];

extern int litres_price;
extern float version;
char buffer_price[20];
char buffer_version[20];
char buffer_help[40];
extern char imei[16];
extern char last_4_digits[5];

extern volatile int total_cash;
extern float sold_litres;
extern float remaining_liters;


static const uint8_t utf_recode[64] = {
    0x70, 0x63, 0xBF, 0x79, 0xE4, 0x78, 0xE5, 0xC0,
    0xC1, 0xE6, 0xC2, 0xC3, 0xC4, 0xC5, 0xC6, 0xC7,
    
    0x41, 0xA0, 0x42, 0xA1, 0xE0, 0x45, 0xA3, 0xA4,
    0xA5, 0xA6, 0x4B, 0xA7, 0x4D, 0x48, 0x4F, 

    0xA8, 0x50, 0x43, 0x54, 0xA9, 0xAA, 0x58, 0xE1,
    0xAB, 0xAC, 0xE2, 0xAD, 0xAE, 0x62, 0xAF, 0xB0,
    0xB1,

    0x61, 0xB2, 0xB3, 0xB4, 0xE3, 0x65, 0xB6, 0xB7,
    0xB8, 0xB9, 0xBA, 0xBB, 0xBC, 0xBD, 0x6F, 0xBE
};
menu_state_t current_menu_state = MENU_IDLE;


static const char *TAG = "LCD2004";
static esp_err_t i2c_master_init(void) { //esp_err_t
    i2c_config_t conf = {
        .mode = I2C_MODE_MASTER,
        .sda_io_num = I2C_MASTER_SDA_IO,
        .scl_io_num = I2C_MASTER_SCL_IO,
        .sda_pullup_en = GPIO_PULLUP_ENABLE,
        .scl_pullup_en = GPIO_PULLUP_ENABLE,
        .master.clk_speed = I2C_MASTER_FREQ_HZ
    };

    ESP_ERROR_CHECK(i2c_param_config(I2C_MASTER_NUM, &conf));
    return i2c_driver_install(I2C_MASTER_NUM, conf.mode, 0, 0, 0);
}

/**
 * @brief Загружает пользовательский символ в CGRAM дисплея.
 *
 * @param location Адрес в CGRAM (от 0 до 7).
 * @param charmap Массив из 8 байт, определяющий символ.
 */
void lcd_load_custom_char(uint8_t location, const uint8_t *charmap) {
    if (location >= 8) return; // Можно загрузить только 8 символов
    lcd_send_byte(0x40 + (location * 8), LCD_CMD); // Устанавливаем адрес CGRAM
    for (int i = 0; i < 8; i++) {
        lcd_send_byte(charmap[i], LCD_CHR);
    }
}

/**
 * @brief Загружает все необходимые пользовательские символы при старте.
 */
void lcd_create_custom_chars(void) {
    lcd_load_custom_char(WIFI_SYMBOL_LEVEL_1, wifi_level_1);
    lcd_load_custom_char(WIFI_SYMBOL_LEVEL_2, wifi_level_2);
    lcd_load_custom_char(WIFI_SYMBOL_LEVEL_3, wifi_level_3);
    lcd_load_custom_char(WIFI_SYMBOL_NO_CONN, wifi_no_connection);
}


esp_err_t lcd_send_byte(uint8_t data, uint8_t mode) {
    esp_err_t err = ESP_FAIL;

    if (xSemaphoreTake(lcd_mutex, portMAX_DELAY) == pdTRUE) {

        uint8_t high_nibble = data & 0xF0;
        uint8_t low_nibble = (data << 4) & 0xF0;

        i2c_cmd_handle_t cmd = i2c_cmd_link_create();
        if (cmd == NULL) {
            ESP_LOGE(TAG, "Ошибка: не удалось выделить память для i2c команды");
            xSemaphoreGive(lcd_mutex);
            return ESP_ERR_NO_MEM;
        }

        i2c_master_start(cmd);
        i2c_master_write_byte(cmd, (LCD_ADDR << 1) | I2C_MASTER_WRITE, true);

        i2c_master_write_byte(cmd, high_nibble | mode | LCD_BACKLIGHT | EN, true);
        i2c_master_write_byte(cmd, high_nibble | mode | LCD_BACKLIGHT, true);

        i2c_master_write_byte(cmd, low_nibble | mode | LCD_BACKLIGHT | EN, true);
        i2c_master_write_byte(cmd, low_nibble | mode | LCD_BACKLIGHT, true);

        i2c_master_stop(cmd);

        err = i2c_master_cmd_begin(I2C_MASTER_NUM, cmd, 1000 / portTICK_PERIOD_MS);

        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Ошибка передачи I2C: %s", esp_err_to_name(err));
        }

        i2c_cmd_link_delete(cmd);
        xSemaphoreGive(lcd_mutex);
    }
    return err;
}

/*esp_err_t lcd_send_byte(uint8_t data, uint8_t mode) {
    uint8_t high_nibble = data & 0xF0;
    uint8_t low_nibble = (data << 4) & 0xF0;

    i2c_cmd_handle_t cmd = i2c_cmd_link_create();
    if (cmd == NULL) {
        ESP_LOGE(TAG, "Ошибка: не удалось выделить память для i2c команды");
        return ESP_ERR_NO_MEM;
    }

    i2c_master_start(cmd);
    i2c_master_write_byte(cmd, (LCD_ADDR << 1) | I2C_MASTER_WRITE, true);

    i2c_master_write_byte(cmd, high_nibble | mode | LCD_BACKLIGHT | EN, true);
    i2c_master_write_byte(cmd, high_nibble | mode | LCD_BACKLIGHT, true);

    i2c_master_write_byte(cmd, low_nibble | mode | LCD_BACKLIGHT | EN, true);
    i2c_master_write_byte(cmd, low_nibble | mode | LCD_BACKLIGHT, true);

    i2c_master_stop(cmd);
    esp_err_t err = i2c_master_cmd_begin(I2C_MASTER_NUM, cmd, 1000 / portTICK_PERIOD_MS);

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Ошибка передачи I2C: %s", esp_err_to_name(err));
    }

    i2c_cmd_link_delete(cmd);
    return err;
}*/

esp_err_t lcd_init(void) {
	if(lcd_mutex == NULL){
		lcd_mutex = xSemaphoreCreateMutex();
		if(lcd_mutex == NULL){
			ESP_LOGE(TAG, "Failed to create LCD mutex");
			return ESP_FAIL;
		}
	}
    ESP_ERROR_CHECK(i2c_master_init());

    vTaskDelay(pdMS_TO_TICKS(50));


    ESP_ERROR_CHECK(lcd_send_byte(0x33, LCD_CMD));
    vTaskDelay(pdMS_TO_TICKS(5));
    ESP_ERROR_CHECK(lcd_send_byte(0x32, LCD_CMD));
    vTaskDelay(pdMS_TO_TICKS(1));


    ESP_ERROR_CHECK(lcd_send_byte(0x28, LCD_CMD));
    vTaskDelay(pdMS_TO_TICKS(1));
    ESP_ERROR_CHECK(lcd_send_byte(0x0C, LCD_CMD));
    vTaskDelay(pdMS_TO_TICKS(1));
    ESP_ERROR_CHECK(lcd_send_byte(0x06, LCD_CMD));
    vTaskDelay(pdMS_TO_TICKS(1));
    ESP_ERROR_CHECK(lcd_send_byte(0x01, LCD_CMD));
    vTaskDelay(pdMS_TO_TICKS(5));

    lcd_create_custom_chars();

    return ESP_OK;
}



/*esp_err_t lcd_init(void) {
	if(lcd_mutex == NULL){
		lcd_mutex = xSemaphoreCreateMutex();
		if(lcd_mutex == NULL){
			ESP_LOGE(TAG, "Failed to create LCD mutex");
			return ESP_FAIL;
		}
	}
    ESP_ERROR_CHECK(i2c_master_init());
    ESP_ERROR_CHECK(lcd_send_byte(0x33, LCD_CMD));  
    ESP_ERROR_CHECK(lcd_send_byte(0x32, LCD_CMD));
    ESP_ERROR_CHECK(lcd_send_byte(0x28, LCD_CMD));  
    ESP_ERROR_CHECK(lcd_send_byte(0x0C, LCD_CMD));  
    ESP_ERROR_CHECK(lcd_send_byte(0x06, LCD_CMD));  

    lcd_create_custom_chars();

    return ESP_OK;
}*/

void lcd_display_network_status(void) {
    lcd_set_cursor(0, 19);

    if (wifi_mqtt_is_connected()) { // Используем нашу абстрактную функцию
        // Здесь можно добавить логику для отображения уровня сигнала Wi-Fi,
        // но для начала просто покажем иконку сильного сигнала.
        lcd_send_byte(WIFI_SYMBOL_LEVEL_3, LCD_CHR);
    } else {
        // Если MQTT не подключен, показываем иконку отсутствия связи
        lcd_send_byte(WIFI_SYMBOL_NO_CONN, LCD_CHR);
    }
}

void lcd_display_string_utf8(const char *str) {
    static int8_t utf_hi_char = -1;
    while (*str) {
        uint8_t c = (uint8_t)*str++;
        if (utf_hi_char >= 0) {
            if (c >= 0x80 && c < 0xC0) {
                uint8_t idx = (c & 0x3F);
                if (utf_hi_char == 0 && c == 0x81) {
                    lcd_send_byte(0xA2, LCD_CHR); 
                } else if (utf_hi_char == 1 && c == 0x91) {
                    lcd_send_byte(0xB5, LCD_CHR); 
                } else {
                    uint8_t sym = utf_recode[idx];
                    lcd_send_byte(sym, LCD_CHR);
                }
            } else {
                lcd_send_byte(0xD0 + utf_hi_char, LCD_CHR);
                lcd_send_byte(c, LCD_CHR);
            }
            utf_hi_char = -1;
        } else {
            if (c == 0xD0 || c == 0xD1) {
                utf_hi_char = c & 0x0F; 
            } else {
                lcd_send_byte(c, LCD_CHR);
            }
        }
    }
}


void lcd_initialization_menu(){
	lcd_clear();
	vTaskDelay(pdMS_TO_TICKS(20));
	lcd_set_cursor(1, 0);
	vTaskDelay(pdMS_TO_TICKS(10));
	
	if(strcmp(current_language, "uz") == 0){
		lcd_display_string_utf8("Initializatsiya...");
		lcd_set_cursor(3, 0);
		vTaskDelay(pdMS_TO_TICKS(10));
		sprintf(buffer_version, "Versiya: %.1f", version);
		vTaskDelay(pdMS_TO_TICKS(10));
    	lcd_display_string(buffer_version);
    	vTaskDelay(pdMS_TO_TICKS(10));
	}
	else if(strcmp(current_language, "en") == 0){
		lcd_display_string("Initialization...");
		lcd_set_cursor(3, 0);
		vTaskDelay(pdMS_TO_TICKS(10));
		sprintf(buffer_version, "Version: %.1f", version);
		vTaskDelay(pdMS_TO_TICKS(10));
    	lcd_display_string(buffer_version);
    	vTaskDelay(pdMS_TO_TICKS(10));
	}
	else if(strcmp(current_language, "tr") == 0){
		lcd_display_string("Baslatma...");
		lcd_set_cursor(3, 0);
		vTaskDelay(pdMS_TO_TICKS(10));
		sprintf(buffer_version, "Version: %.1f", version);
		vTaskDelay(pdMS_TO_TICKS(10));
    	lcd_display_string(buffer_version);
    	vTaskDelay(pdMS_TO_TICKS(10));
	}
	else{
		return;
	}
	vTaskDelay(pdMS_TO_TICKS(10));

	
}


/*void lcd_thank_menu() {
    lcd_clear();
    vTaskDelay(pdMS_TO_TICKS(10));
    lcd_set_cursor(0, 5);
    lcd_display_string("Aqua-Vita");

    vTaskDelay(pdMS_TO_TICKS(10));

    lcd_set_cursor(1, 4);
    lcd_display_string("Siparis icin");
    vTaskDelay(pdMS_TO_TICKS(10));
    lcd_set_cursor(2, 4);
    lcd_display_string("tesekkurler");

}*/
void lcd_thank_menu() {
    lcd_clear();
    vTaskDelay(pdMS_TO_TICKS(80));
    
    if(strcmp(current_language, "uz") == 0){
		lcd_set_cursor(0, 5);
    	lcd_display_string("AquaBox");

    	vTaskDelay(pdMS_TO_TICKS(10));
    	lcd_set_cursor(1, 2);
    	lcd_display_string("Xaridingiz uchun");
    	lcd_set_cursor(2, 5);
    	lcd_display_string("rahmat!");

    	vTaskDelay(pdMS_TO_TICKS(10));
	}
	else if(strcmp(current_language, "en") == 0){
		lcd_clear();
		vTaskDelay(pdMS_TO_TICKS(80));
		lcd_set_cursor(0, 5);
    	lcd_display_string("AquaBox");

    	vTaskDelay(pdMS_TO_TICKS(10));
    	lcd_set_cursor(1, 3);
    	lcd_display_string("Thanks for order!");

    	vTaskDelay(pdMS_TO_TICKS(10));
	}
	else if(strcmp(current_language, "tr") == 0){
		lcd_clear();
    vTaskDelay(pdMS_TO_TICKS(80));
		lcd_set_cursor(0, 5);
    	lcd_display_string("Aqua-Vita");

    	vTaskDelay(pdMS_TO_TICKS(10));
    	lcd_set_cursor(1, 4);
    	lcd_display_string("Siparis icin");

    	vTaskDelay(pdMS_TO_TICKS(10));
    	lcd_set_cursor(2, 4);
    	lcd_display_string("tesekkurler!");
	}
	else{
		return;
	}
    
   
}

void lcd_incashment_show() {
		lcd_clear();
	    vTaskDelay(pdMS_TO_TICKS(50));
	
	    lcd_set_cursor(1, 0);
	    lcd_display_string("Incashment...");
	    vTaskDelay(pdMS_TO_TICKS(2));
	
	    int incashment_show = load_sum_totalcash(); 
	
	    char buffer[16];  
	    snprintf(buffer, sizeof(buffer), "%d Sum", incashment_show); 
	
	    lcd_set_cursor(2, 4);
	    lcd_display_string(buffer);  
}

void lcd_registation_imei_device(void){
	if(strcmp(current_language, "uz") == 0){
		lcd_clear();
		lcd_set_cursor(0, 9);
		lcd_display_string("AquaBox");
		
		lcd_set_cursor(1, 0);
		sprintf(buffer_imei, "%s", imei);
		lcd_display_string(buffer_imei);

		lcd_set_cursor(2, 0);
		sprintf(buffer_version, "Versiya: %.1f", version);
    	lcd_display_string(buffer_version);
	}
	else if(strcmp(current_language, "en") == 0){
		lcd_clear();
		lcd_set_cursor(0, 9);
		lcd_display_string("AquaBox");
	
	
		lcd_set_cursor(1, 0);
		sprintf(buffer_imei, "%s", imei);
		lcd_display_string(buffer_imei);
	
	
		lcd_set_cursor(2, 0);
		sprintf(buffer_version, "Version: %.1f", version);
    	lcd_display_string(buffer_version);
	}
	else if(strcmp(current_language, "tr") == 0){
		lcd_clear();
		lcd_set_cursor(0, 9);
		lcd_display_string("Aqua-Vita");
	
		lcd_set_cursor(1, 0);
		sprintf(buffer_imei, "%s", imei);
		lcd_display_string(buffer_imei);
	
		lcd_set_cursor(2, 0);
		sprintf(buffer_version, "Version: %.1f", version);
    	lcd_display_string(buffer_version);
	}
	else{
		return;
	}
}

void update_price()
{
    char buffer_price[50];
    char buffer_price_text[50];
    
    if(strcmp(current_language, "tr") == 0){
		sprintf(buffer_price_text, "Fiyat Guncellemesi");
    	sprintf(buffer_price, "Fiyat: %d TL/L", litres_price);

    	lcd_clear();
    	lcd_set_cursor(1, 6);
    	lcd_display_string(buffer_price_text);
    	lcd_set_cursor(2, 3);
    	lcd_display_string(buffer_price);
	}
	else if(strcmp(current_language, "uz") == 0){
		sprintf(buffer_price_text, "Narx yangilangan");
    	sprintf(buffer_price, "Narx: %d Sum/L", litres_price);

    	lcd_clear();
    	lcd_set_cursor(1, 6);
    	lcd_display_string(buffer_price_text);
    	lcd_set_cursor(2, 3);
    	lcd_display_string(buffer_price);
	}
	else if(strcmp(current_language, "en") == 0){
		sprintf(buffer_price_text, "Price Update");
    	sprintf(buffer_price, "Price: %d $/L", litres_price);

    	lcd_clear();
    	lcd_set_cursor(1, 6);
    	lcd_display_string(buffer_price_text);
    	lcd_set_cursor(2, 3);
    	lcd_display_string(buffer_price);
	}
	else{
		return;
	}
    ESP_LOGI(TAG, "Дисплей обновлен: %s", buffer_price);
}
void show_balance_screen() {
    ESP_LOGI(TAG, "Отображение экрана пополнения на дисплее");
    lcd_clear();
    lcd_set_cursor(0, 0);
    lcd_display_string("Balance replenished:");
    lcd_set_cursor(1, 5);
    char buffer[20];
    snprintf(buffer, sizeof(buffer), "Sum: %d", total_cash);
    lcd_display_string(buffer);
}

void inhibit_menu(){
	lcd_clear();
	lcd_set_cursor(1, 5);
	while(1){
		lcd_display_string("Waiting.");
		vTaskDelay(0.2);
		lcd_display_string("Waiting..");
		vTaskDelay(0.2);
		lcd_display_string("Waiting...");
		vTaskDelay(0.2);
	}
}

void online_payment_click(){
	//lcd_clear();
	vTaskDelay(pdMS_TO_TICKS(1000)); 
	lcd_set_cursor(0, 0);
	lcd_display_string("Click orqali to'lov:");
	vTaskDelay(pdMS_TO_TICKS(500)); 
}

void online_payment_payme(){
	lcd_clear();
	lcd_set_cursor(0, 0);
	lcd_display_string("Payme orqali to'lov:");
}

void online_payment_uzum(){
	lcd_clear();
	lcd_set_cursor(0, 0);
	lcd_display_string("Uzum orqali to'lov:");
}


void lcd_set_cursor(uint8_t row, uint8_t col) {
    uint8_t address;
    switch (row) {
        case 0:
            address = 0x80 + col;
            break;
        case 1:
            address = 0xC0 + col;
            break;
        case 2:
            address = 0x94 + col;
            break;
        case 3:
            address = 0xD4 + col;
            break;
        default:
            return;
    }
    lcd_send_byte(address, LCD_CMD);
}

void lcd_display_string(const char *str) {
    while (*str) {
        lcd_send_byte(*str++, LCD_CHR);
    }
}
void lcd_display_string_decrimentation(const char *str, int second) {
    while (*str) {
        lcd_send_byte(*str++, LCD_CHR);
        second--;
        
    }
}
/*// Функция обратного вызова таймера (вызывается каждую секунду)
static void ozon_timer_callback(TimerHandle_t xTimer)
{
	if (current_menu_state != MENU_OZON) {
        xTimerStop(xTimer, 0);
        return;
    }
	//lcd_clear()
    if (ozon_time_remaining > 0)
    {
        lcd_set_cursor(3, 0);
        char buffer[20];
        snprintf(buffer, sizeof(buffer), "Ozon: %d sec", ozon_time_remaining);
        lcd_display_string(buffer);
        lcd_set_cursor(3, 11);
        lcd_display_string("         ");

        // Уменьшаем счётчик
        ozon_time_remaining--;
    }
    else
    {
        // Очистка строки перед выводом
        lcd_set_cursor(3, 0);
        lcd_display_string("                   ");  

        lcd_set_cursor(3, 0);
        //lcd_display_string("Ozonlash tugallandi");
        vTaskDelay(pdMS_TO_TICKS(500));
        lcd_display_string("                          ");

        // Остановить таймер
        xTimerStop(ozon_timer, 0);
    }
}*/

int get_digit_count(int num) {
    if (num == 0) return 1; 
    int count = 0;
    while (num != 0) {
        num /= 10;
        count++;
    }
    return count;
}

/*// Функция обратного вызова таймера (вызывается каждую секунду)
static void ozon_timer_callback(TimerHandle_t xTimer)
{
    if (ozon_time_remaining > 0)
    {
		//lcd_clear();
        // Очищаем строку и печатаем оставшееся время
        lcd_set_cursor(3, 0);
        char buffer[20];

        // %d достаточно, если значение укладывается в диапазон int.
        // Если OZON_TIMER_DURATION может быть очень большим, используйте %ld (long) или %u (unsigned).
   
        lcd_set_cursor(3, 0);
        lcd_display_string("                   ");
        vTaskDelay(pdMS_TO_TICKS(10)); 
        lcd_set_cursor(3, 0);
        snprintf(buffer, sizeof(buffer), "Ozon: %d sec", ozon_time_remaining);
        lcd_display_string(buffer);

        // Уменьшаем счётчик
        ozon_time_remaining--;
    }
    else
    {
		//lcd_clear();
        // Таймер завершился, показываем сообщение и отключаем таймер
        lcd_set_cursor(3, 0);
        lcd_display_string("Ozonlash tugallandi");
        vTaskDelay(pdMS_TO_TICKS(10)); 
        lcd_set_cursor(3, 0);
        lcd_display_string("                   ");

        xTimerStop(ozon_timer, 0);
    }
}*/

void lcd_display_string_clean(uint8_t row, const char *str) {
    char buffer[LCD_LINE_LENGTH + 1];
    size_t len = strlen(str);

    if (len >= LCD_LINE_LENGTH) {
        strncpy(buffer, str, LCD_LINE_LENGTH);
        buffer[LCD_LINE_LENGTH] = '\0';
    } else {
        strcpy(buffer, str);
        memset(buffer + len, ' ', LCD_LINE_LENGTH - len);
        buffer[LCD_LINE_LENGTH] = '\0';
    }

    lcd_set_cursor(row, 0);
    lcd_display_string(buffer);
}





void lcd_display_message_ozon(void)
{
    ozon_time_remaining = 10;

    if (ozon_timer == NULL) {
        ozon_timer = xTimerCreate(
            "OzonTimer",
            pdMS_TO_TICKS(1000), 
            pdTRUE,              
            NULL,
            ozon_timer_callback
        );
    } else {
        xTimerStop(ozon_timer, 0);
    }

    xTimerStart(ozon_timer, 0);
}


/*void lcd_display_message_ozon(void)
{
    lcd_clear();
    lcd_set_cursor(1, 4);
    lcd_display_string("OZON");

    ozon_time_remaining = 10; // 10 секунд

    if (ozon_timer == NULL)
    {
        ozon_timer = xTimerCreate(
            "OzonTimer",
            pdMS_TO_TICKS(1000),  // 1 секунда
            pdTRUE,               // Повторяющийся
            NULL,
            ozon_timer_callback
        );
    } else {
        xTimerStop(ozon_timer, 0); // Перезапуск
    }

    if (ozon_timer != NULL)
    {
        xTimerStart(ozon_timer, 0);
    }
}*/


/*// Функция запуска таймера
void lcd_display_message_ozon(void)
{
    // Очищаем дисплей и выводим начальное сообщение
    lcd_clear();
    lcd_set_cursor(1, 4);
    lcd_display_string("OZON");

    // Устанавливаем время, которое нужно отсчитать
    ozon_time_remaining = OZON_TIMER_DURATION;

    // Если таймер ещё не создан — создаём
    if (ozon_timer == NULL)
    {
        ozon_timer = xTimerCreate(
            "OzonTimer",               // Имя таймера
            pdMS_TO_TICKS(1000),       // Период в миллисекундах
            pdTRUE,                    // Автовозобновляемый таймер
            NULL,                      // Идентификатор (не используем)
            ozon_timer_callback        // Функция обратного вызова
        );
    }
    else
    {
        // Если таймер уже создан, убеждаемся, что он не запущен
        xTimerStop(ozon_timer, 0);
    }

    // Если таймер создан успешно, запускаем
    if (ozon_timer != NULL)
    {
        xTimerStart(ozon_timer, 0);
    }
    else
    {
        // На случай, если таймер не создался, можно вывести сообщение или обработать ошибку
        lcd_set_cursor(2, 0);
        lcd_display_string("ERROR: Timer not created");
    }
}*/

/*void idle_refresh_timer_callback(TimerHandle_t xTimer) {
    if (current_menu_state == MENU_IDLE) {
        current_menu_state = -1; // Сброс флага, чтобы обновление сработало
        lcd_set_menu_state(MENU_IDLE);
    }
}*/
static void payment_force_callback(TimerHandle_t xTimer)
{
    if (current_menu_state == MENU_PAYMENT) {
        current_menu_state = -1; // Сброс флага, чтобы обновление сработало
        lcd_set_menu_state(MENU_IDLE);
    }
}

/*void idle_refresh_timer_callback(TimerHandle_t xTimer) {
    if (current_menu_state == MENU_IDLE) {
        lcd_set_menu_state(MENU_IDLE); // Принудительно обновляем дисплей
    }
}*/
void lcd_set_menu_state(menu_state_t state) {
    if (state == MENU_IDLE) {
    if (idle_refresh_timer == NULL) {
        idle_refresh_timer = xTimerCreate("IdleRefresh", pdMS_TO_TICKS(IDLE_REFRESH_INTERVAL_MS), pdTRUE, NULL, idle_refresh_timer_callback);
    }
    if (xTimerIsTimerActive(idle_refresh_timer) == pdFALSE) {
        xTimerStart(idle_refresh_timer, 0);
    }
	} else {
	    if (idle_refresh_timer != NULL && xTimerIsTimerActive(idle_refresh_timer)) {
	        xTimerStop(idle_refresh_timer, 0);
	    }
	}
	

    memset(prev_line0, 0, sizeof(prev_line0));
    memset(prev_line1, 0, sizeof(prev_line1));
    memset(prev_line2, 0, sizeof(prev_line2));
    memset(prev_line3, 0, sizeof(prev_line3));
    
    memset(line0, 0, sizeof(line0));
    memset(line1, 0, sizeof(line1));
    memset(line2, 0, sizeof(line2));
    memset(line3, 0, sizeof(line3));
    
    memset(prev_lin0, 0, sizeof(prev_lin0));
    memset(prev_lin1, 0, sizeof(prev_lin1));
    memset(prev_lin2, 0, sizeof(prev_lin2));
    memset(prev_lin3, 0, sizeof(prev_lin3));
	
	memset(lin0, 0, sizeof(lin0));
	memset(lin1, 0, sizeof(lin1));
	memset(lin2, 0, sizeof(lin2));
	memset(lin3, 0, sizeof(lin3));
    
    /*if (state == MENU_PAYMENT) {
    inactivity_seconds_remaining = INACTIVITY_TIMEOUT_MS / 1000;

    if (inactivity_display_timer == NULL) {
        inactivity_display_timer = xTimerCreate("InactivityDisplay", pdMS_TO_TICKS(1000), pdTRUE, NULL, inactivity_display_callback);
    }

    xTimerStop(inactivity_display_timer, 0);  // Перезапуск, если уже был
    xTimerStart(inactivity_display_timer, 0);
	}
	
	if (current_menu_state == MENU_PAYMENT && state != MENU_PAYMENT) {
    if (inactivity_display_timer != NULL) {
        xTimerStop(inactivity_display_timer, 0);
    }*/



    /*// ⚠ Блокируем переходы во время OZON
    if (current_menu_state == MENU_OZON && state != MENU_OZON) {
        ESP_LOGW("LCD", "Refusing to switch from OZON to another menu");
        return;
    }*/
    // если озон-экран ещё в блокировке, не даём перейти в другие
    if (ozon_blocking && current_menu_state == MENU_OZON && state != MENU_OZON) {
        ESP_LOGW(TAG, "Refusing to switch from OZON to another menu (ozon_blocking==true)");
        return;
    }
    vTaskDelay(pdMS_TO_TICKS(50));
    if (current_menu_state != state) {
        current_menu_state = state;
        vTaskDelay(pdMS_TO_TICKS(200));
        //lcd_clear();
        menu_display(); // Перерисовываем меню
    }
}



/*void lcd_set_menu_state(menu_state_t newState) {
    // Избегаем лишних обновлений, если состояние не изменилось
    if (current_menu_state != newState) {
        current_menu_state = newState;
        // Сразу перерисовываем меню (один раз)
        // (Можно убрать этот вызов здесь, если вы хотите всё делать в LCD_Task,
        //  но обычно удобно перерисовать сразу.)
        menu_display();
    }
}*/

void lcd_show_zero_cash(void) {
    char buffer[21];
    if (strcmp(current_language, "tr") == 0) {
        snprintf(buffer, sizeof(buffer), "Toplam: 0 TL");
    } else if (strcmp(current_language, "uz") == 0) {
        snprintf(buffer, sizeof(buffer), "Jami: 0 Sum");
    } else {
        snprintf(buffer, sizeof(buffer), "Sum: 0 $");
    }
    lcd_display_string_clean(1, buffer);
    vTaskDelay(pdMS_TO_TICKS(150));
}



void menu_display(void) {

	lcd_display_network_status();
	if (current_menu_state == MENU_OZON) {
	    return;  
	}

    if (previous_state != current_menu_state) 
    {
        if (current_menu_state != MENU_IDLE && current_menu_state != MENU_PAYMENT) {
            for (int i = 0; i < 4; i++) {
                lcd_display_string_clean(i, "");  
                vTaskDelay(pdMS_TO_TICKS(300)); 
            }
        } else if(current_menu_state == MENU_PAYMENT){
            for (int i = 0; i < 4; i++) {
                lcd_display_string_clean(i, "                    ");
                vTaskDelay(pdMS_TO_TICKS(320));
            }
        }

        previous_state = current_menu_state;
    }
	
    switch (current_menu_state) {
		char buffer1[21];
		char buffer2[21];
		char buffer3[21];
		char buffer4[21];
		char buffer5[21];
        case MENU_IDLE:
			
			if (strcmp(current_language, "tr") == 0) {
			    snprintf(line0, sizeof(line0), "   Aqua-Vita %s        ", last_4_digits);
			    snprintf(line1, sizeof(line1), "   Fiyat: %d TL/L", litres_price);
			    snprintf(line2, sizeof(line2), "   Yeni filtre:");
			    snprintf(line3, sizeof(line3), "    %s", date);
			} else if (strcmp(current_language, "en") == 0) {
			    snprintf(line0, sizeof(line0), "   AquaBox %s        ", last_4_digits);
			    snprintf(line1, sizeof(line1), "   Price: %d $/L", litres_price);
			    snprintf(line2, sizeof(line2), "   New Filter:");
			    snprintf(line3, sizeof(line3), "    %s", date);
			} else if (strcmp(current_language, "uz") == 0) {
			    snprintf(line0, sizeof(line0), "   AquaBox %s        ", last_4_digits);
			    snprintf(line1, sizeof(line1), "   Narx: %d Sum/L", litres_price);
			    snprintf(line2, sizeof(line2), "   Yangi filtr:");
			    snprintf(line3, sizeof(line3), "    %s", date);
			}
			
			// Обновляем только если текст изменился
			if (strcmp(prev_line0, line0) != 0) {
			    lcd_display_string_clean(0, line0);
			    strcpy(prev_line0, line0);
			}
			if (strcmp(prev_line1, line1) != 0) {
			    lcd_display_string_clean(1, line1);
			    strcpy(prev_line1, line1);
			}
			if (strcmp(prev_line2, line2) != 0) {
			    lcd_display_string_clean(2, line2);
			    strcpy(prev_line2, line2);
			}
			if (strcmp(prev_line3, line3) != 0) {
			    lcd_display_string_clean(3, line3);
			    strcpy(prev_line3, line3);
			}

        	/*if(strcmp(current_language, "tr") == 0){
				lcd_clear();
	            vTaskDelay(pdMS_TO_TICKS(10));
	            lcd_set_cursor(0, 3);
	            vTaskDelay(pdMS_TO_TICKS(10));
	            lcd_display_string("Aqua-Vita");
	            vTaskDelay(pdMS_TO_TICKS(2));
	            
	            lcd_set_cursor(0, 13);
	            lcd_display_string(last_4_digits);
	            
	            sprintf(buffer_filter, "Yeni filtre:");
	            lcd_set_cursor(2, 3);
	            vTaskDelay(pdMS_TO_TICKS(2));
	            lcd_display_string(buffer_filter);
	            lcd_set_cursor(3, 4);
	            lcd_display_string(date);
	            
	            vTaskDelay(pdMS_TO_TICKS(2));
	            sprintf(buffer_price, "Fiyat: %d %s", litres_price, "TL/L");
	            lcd_set_cursor(1, 3); 
	            vTaskDelay(pdMS_TO_TICKS(10));
	            lcd_display_string(buffer_price);
			}
			else if(strcmp(current_language, "en") == 0){
				lcd_clear();
	            vTaskDelay(pdMS_TO_TICKS(10));
	            lcd_set_cursor(0, 3);
	            vTaskDelay(pdMS_TO_TICKS(10));
	            lcd_display_string("AquaBox");
	            vTaskDelay(pdMS_TO_TICKS(2));
	            
	            lcd_set_cursor(0, 13);
	            lcd_display_string(last_4_digits);
	            
	            sprintf(buffer_filter, "New Filter:");
	            lcd_set_cursor(2, 3);
	            vTaskDelay(pdMS_TO_TICKS(2));
	            lcd_display_string(buffer_filter);
	            lcd_set_cursor(3, 4);
	            lcd_display_string(date);
	            
	            vTaskDelay(pdMS_TO_TICKS(2));
	            sprintf(buffer_price, "Price: %d %s", litres_price, "$/L");
	            lcd_set_cursor(1, 3); 
	            vTaskDelay(pdMS_TO_TICKS(10));
	            lcd_display_string(buffer_price);
			}
			else if(strcmp(current_language, "uz") == 0){
				lcd_clear();
	            vTaskDelay(pdMS_TO_TICKS(10));
	            lcd_set_cursor(0, 3);
	            vTaskDelay(pdMS_TO_TICKS(10));
	            lcd_display_string("AquaBox");
	            vTaskDelay(pdMS_TO_TICKS(2));
	            
	            lcd_set_cursor(0, 13);
	            lcd_display_string(last_4_digits);
	            
	            sprintf(buffer_filter, "Yangi filtr:");
	            lcd_set_cursor(2, 3);
	            vTaskDelay(pdMS_TO_TICKS(2));
	            lcd_display_string(buffer_filter);
	            lcd_set_cursor(3, 4);
	            lcd_display_string(date);
	            
	            vTaskDelay(pdMS_TO_TICKS(2));
	            sprintf(buffer_price, "Narx: %d %s", litres_price, "Sum/L");
	            lcd_set_cursor(1, 3); 
	            vTaskDelay(pdMS_TO_TICKS(10));
	            lcd_display_string(buffer_price);
			}*/
        	
            
            
            
            /*sprintf(buffer_help, "Tel: %s", help_telephone);
            lcd_set_cursor(3, 0);
            lcd_display_string(buffer_help);
            lcd_set_cursor(2, strlen(buffer_price)); 
            lcd_display_custom_char(0); */
            /*sprintf(buffer_help, "Tel: %s", help_telephone);
            lcd_set_cursor(3, 0);
            lcd_display_string(buffer_help);*/
            
            
            break;
        
        case MENU_PAYMENT:
		{
		    static int lastTotalCashDigit = 0;
		    static int lastRemainingLitersDigit = 0;
	
		    if (strcmp(current_language, "tr") == 0) {
		        snprintf(lin0, sizeof(lin0), "Aqua-Vita");
		        snprintf(lin1, sizeof(lin1), "Toplam: %d TL", total_cash);
		        snprintf(lin2, sizeof(lin2), "Litre: %.2f L", remaining_liters);
		    } else if (strcmp(current_language, "uz") == 0) {
		        snprintf(lin0, sizeof(lin0), "AquaBox");
		        snprintf(lin1, sizeof(lin1), "Jami: %d Sum", total_cash);
		        snprintf(lin2, sizeof(lin2), "Litr: %.2f L", remaining_liters);
		    } else {
		        snprintf(lin0, sizeof(lin0), "AquaBox");
		        snprintf(lin1, sizeof(lin1), "Sum: %d $", total_cash);
		        snprintf(lin2, sizeof(lin2), "Litre: %.2f L", remaining_liters);
		    }
		    strcpy(lin3, "");
		
		    // 2. Если уменьшились разряды денег — точечно стираем строку 1
		    int currentDigits = get_digit_count(total_cash);
		    if (currentDigits < lastTotalCashDigit) {
		        // стираем строку 1
		        lcd_display_string_clean(1, "");
		        // можно сказать prev_line1 = "";
		    }
		    lastTotalCashDigit = currentDigits;
		
		    // Аналогично для литров
		    int currentLitersDigit = get_digit_count((int)remaining_liters);
		    if (currentLitersDigit < lastRemainingLitersDigit) {
		        lcd_display_string_clean(2, "");
		    }
		    lastRemainingLitersDigit = currentLitersDigit;
		
		    // 3. Теперь выводим готовые строки
		    //  (сравнить line0..3 c prev_line0..3, чтобы не дёргать зря)
		    if (strcmp(prev_lin0, lin0) != 0) {
		       lcd_display_string_clean(0, lin0);
		       strcpy(prev_lin0, lin0);
		    }
		    if (strcmp(prev_lin1, lin1) != 0) {
		       lcd_display_string_clean(1, lin1);
		       strcpy(prev_lin1, lin1);
		    }
		    if (strcmp(prev_lin2, lin2) != 0) {
		       lcd_display_string_clean(2, lin2);
		       strcpy(prev_lin2, lin2);
		    }
		    if (strcmp(prev_lin3, lin3) != 0) {
		       lcd_display_string_clean(3, lin3);
		       strcpy(prev_lin3, lin3);
		    }
		    lcd_set_cursor(3, 0);
		    lcd_display_string("       ");
		
		    break;
		}
		

        /*case MENU_PAYMENT:
		{
		    // Статические счётчики для контроля "уменьшения разрядности"
		    static int lastTotalCashDigit = 0;
		    static int lastRemainingLitersDigit = 0;
		
		    // Собираем новые строки в локальные буферы
		    char line0[30], line1[30], line2[30], line3[30];
		    memset(line0, 0, sizeof(line0));
		    memset(line1, 0, sizeof(line1));
		    memset(line2, 0, sizeof(line2));
		    memset(line3, 0, sizeof(line3));
		
		    //---------------------------------------------------------
		    // 1) Шапка (line0)
		    if (strcmp(current_language, "tr") == 0) {
		        snprintf(line0, sizeof(line0), "Aqua-Vita");
		    } else {
		        // Хотите – разделите на "uz"/"en", если тексты отличаются
		        snprintf(line0, sizeof(line0), "AquaBox");
		    }
		
		    //---------------------------------------------------------
		    // 2) total_cash → line1, с учётом уменьшения разрядности
		    int totalCashDigit = get_digit_count(total_cash);
		    if (totalCashDigit < lastTotalCashDigit) {
		        // Стираем предыдущую строку 1, если она не была уже пустой
		        if (strcmp(prev_line1, "") != 0) {
		            lcd_display_string_clean(1, "");
		            strcpy(prev_line1, "");
		        }
		    }
		    lastTotalCashDigit = totalCashDigit;
		
		    // Формируем line1
		    if (strcmp(current_language, "tr") == 0) {
		        snprintf(line1, sizeof(line1), "Toplam: %d TL", total_cash);
		    } else if (strcmp(current_language, "uz") == 0) {
		        snprintf(line1, sizeof(line1), "Jami: %d Sum", total_cash);
		    } else {
		        snprintf(line1, sizeof(line1), "Sum: %d $", total_cash);
		    }
		
		    //---------------------------------------------------------
		    // 3) remaining_liters → line2 (тоже учитываем уменьшение разрядности)
		    int remainingLitersDigit = get_digit_count((int)remaining_liters);
		    if (remainingLitersDigit < lastRemainingLitersDigit) {
		        if (strcmp(prev_line2, "") != 0) {
		            lcd_display_string_clean(2, "");
		            strcpy(prev_line2, "");
		        }
		    }
		    lastRemainingLitersDigit = remainingLitersDigit;
		
		    if (strcmp(current_language, "tr") == 0) {
		        snprintf(line2, sizeof(line2), "Litre: %.2f L", remaining_liters);
		    } else if (strcmp(current_language, "uz") == 0) {
		        snprintf(line2, sizeof(line2), "Litr: %.2f L", remaining_liters);
		    } else {
		        // en или общий
		        snprintf(line2, sizeof(line2), "Litre: %.2f L", remaining_liters);
		    }
		
		    //---------------------------------------------------------
		    // 4) Строка 3 в данном случае пустая
		    strcpy(line3, "");
		
		    //---------------------------------------------------------
		    // 5) Сравниваем и выводим только те строки, где текст изменился
		    if (strcmp(prev_line0, line0) != 0) {
		        lcd_display_string_clean(0, line0);
		        strcpy(prev_line0, line0);
		    }
		    if (strcmp(prev_line1, line1) != 0) {
		        lcd_display_string_clean(1, line1);
		        strcpy(prev_line1, line1);
		    }
		    if (strcmp(prev_line2, line2) != 0) {
		        lcd_display_string_clean(2, line2);
		        strcpy(prev_line2, line2);
		    }
		    if (strcmp(prev_line3, line3) != 0) {
		        lcd_display_string_clean(3, line3);
		        strcpy(prev_line3, line3);
		    }
		
		    break;
		}*/

        /*case MENU_PAYMENT:
        		static int lastTotalCashDigit = 0;
			    static int lastRemainingLitersDigit = 0;
			
			    if (strcmp(current_language, "tr") == 0) {
			        lcd_display_string_clean(0, "Aqua-Vita");
			    } else {
			        lcd_display_string_clean(0, "AquaBox");
			    }
			
			    // --- TOTAL CASH ---
			    int totalCashDigit = get_digit_count(total_cash);
			    if (totalCashDigit < lastTotalCashDigit) {
			        lcd_display_string_clean(1, ""); // Очистка строки
			        vTaskDelay(pdMS_TO_TICKS(10));
			    }
			    vTaskDelay(pdMS_TO_TICKS(1));
			    lastTotalCashDigit = totalCashDigit;
			
			    if (strcmp(current_language, "tr") == 0) {
			        snprintf(buffer3, sizeof(buffer3), "Toplam: %d TL", total_cash);
			    } else if (strcmp(current_language, "uz") == 0) {
			        snprintf(buffer3, sizeof(buffer3), "Jami: %d Sum", total_cash);
			    } else {
			        snprintf(buffer3, sizeof(buffer3), "Sum: %d $", total_cash);
			    }
			    lcd_display_string_clean(1, buffer3);
			
			    // --- REMAINING LITERS ---
			    int remainingLitersDigit = get_digit_count((int)remaining_liters);
			    if (remainingLitersDigit < lastRemainingLitersDigit) {
			        lcd_display_string_clean(2, ""); // Очистка строки
			        vTaskDelay(pdMS_TO_TICKS(10));
			    }
			    vTaskDelay(pdMS_TO_TICKS(1));
			    lastRemainingLitersDigit = remainingLitersDigit;
			    
			
			    if (strcmp(current_language, "tr") == 0) {
			        snprintf(buffer4, sizeof(buffer4), "Litre: %.2f L", remaining_liters);
			    } else if (strcmp(current_language, "uz") == 0) {
			        snprintf(buffer4, sizeof(buffer4), "Litr: %.2f L", remaining_liters);
			    } else {
			        snprintf(buffer4, sizeof(buffer4), "Litre: %.2f L", remaining_liters);
			    }
			    lcd_display_string_clean(2, buffer4);
			    lcd_set_cursor(3, 0);
			    lcd_display_string("               ");*/
			
			    //lcd_display_string_clean(3, ""); 
        	/*if (strcmp(current_language, "tr") == 0) {
		        lcd_display_string_clean(0, "Aqua-Vita");
		        snprintf(buffer3, sizeof(buffer3), "Toplam: %d TL", total_cash);
		        lcd_display_string_clean(1, buffer3);
		        snprintf(buffer4, sizeof(buffer4), "Litre: %.2f L", remaining_liters);
		        lcd_display_string_clean(2, buffer4);
		        lcd_display_string_clean(3, ""); 
		    } else if (strcmp(current_language, "en") == 0) {
		        lcd_display_string_clean(0, "AquaBox");
		        snprintf(buffer3, sizeof(buffer3), "Sum: %d TL", total_cash);
		        lcd_display_string_clean(1, buffer3);
		        snprintf(buffer4, sizeof(buffer4), "Litre: %.2f L", remaining_liters);
		        lcd_display_string_clean(2, buffer4);
		        lcd_display_string_clean(3, ""); 
		    } else if (strcmp(current_language, "uz") == 0) {
		        lcd_display_string_clean(0, "AquaBox");
		        snprintf(buffer3, sizeof(buffer3), "Jami: %d Sum", total_cash);
		        lcd_display_string_clean(1, buffer3);
		        snprintf(buffer4, sizeof(buffer4), "Litr: %.2f L", remaining_liters);
		        lcd_display_string_clean(2, buffer4);
		        lcd_display_string_clean(3, ""); 
		 }*/
        	/*if(strcmp(current_language, "en") == 0){
					lcd_set_cursor(0, 0);
		            lcd_display_string("AquaBox");
		            
		            lcd_set_cursor(0, 7);
	                lcd_display_string("          ");
		
		         	lcd_set_cursor(1, 0);
		        	char buffer3[20];
		        	snprintf(buffer3, sizeof(buffer3), "Sum: %d TL", total_cash);
		        	lcd_display_string(buffer3);
		        	
		        	lcd_set_cursor(1, 12);
	                lcd_display_string("          ");
		
		    		if (lastRemainingLiters != remaining_liters)
		    		{
		        		lcd_set_cursor(2, 0);
		        		char buffer4[20];
		        		snprintf(buffer4, sizeof(buffer4), "Litre: %.2f L", remaining_liters);
		        		lcd_display_string(buffer4);
		        		
		        		lcd_set_cursor(3, 13);
	                	lcd_display_string("          ");
		
		        		//lastRemainingLiters = remaining_liters;
		    		//}
		    
		    		vTaskDelay(pdMS_TO_TICKS(100));
				}
				
				else if(strcmp(current_language, "uz") == 0)
				{
					//lcd_clear();
				    lcd_set_cursor(0, 0);
				    lcd_display_string("AquaBox");
				    lcd_set_cursor(0, 7);
	                lcd_display_string("             ");
				
				    //static int lastTotalCash = -1;  
					lcd_set_cursor(1, 0);
				        //lcd_display_string("                "); 
				
				     char buffer3[20];
				     snprintf(buffer3, sizeof(buffer3), "Jami: %d Sum", total_cash); 
				     lcd_display_string(buffer3);
				     lcd_set_cursor(1, 14);
	                 lcd_display_string("          ");
	                 vTaskDelay(pdMS_TO_TICKS(30)); 
				    if (lastTotalCash != total_cash)
				    {
				        lcd_set_cursor(1, 0);
				        //lcd_display_string("                "); 
				
				        char buffer3[20];
				        snprintf(buffer3, sizeof(buffer3), "Jami: %d Sum", total_cash); 
				        lcd_display_string(buffer3);
				
				        lastTotalCash = total_cash;  
				    }
				    
				    
				    static float lastRemainingLiters = -1.0f;  
				
				    if (lastRemainingLiters != remaining_liters)
				    {
				        lcd_set_cursor(2, 0);
				        //lcd_display_string("                "); 
				
				        char buffer4[20];
				        snprintf(buffer4, sizeof(buffer4), "Litr: %.2f L", remaining_liters); 
				        lcd_display_string(buffer4);
				        
				        vTaskDelay(pdMS_TO_TICKS(50));
				        lcd_set_cursor(3, 13);
	                	lcd_display_string("       ");
				
				        lastRemainingLiters = remaining_liters;  
				    }
				    lcd_set_cursor(3, 0);
	                lcd_display_string("                    ");
				    vTaskDelay(pdMS_TO_TICKS(100));
				}
				else if(strcmp(current_language, "tr") == 0){
					lcd_set_cursor(0, 0);
		            lcd_display_string("Aqua-Vita");
		
		         	lcd_set_cursor(1, 0);
		        	char buffer3[20];
		        	snprintf(buffer3, sizeof(buffer3), "Toplam: %d TL", total_cash);
		        	lcd_display_string(buffer3);
		
		    		if (lastRemainingLiters != remaining_liters)
		    		{
		        		lcd_set_cursor(2, 0);
		        		char buffer4[20];
		        		snprintf(buffer4, sizeof(buffer4), "Litre: %.2f L", remaining_liters);
		        		lcd_display_string(buffer4);
		
		        		lastRemainingLiters = remaining_liters;
		    		}
		    
		    		vTaskDelay(pdMS_TO_TICKS(10));
				}*/
        	
			
            break;
            
           case MENU_WARNING:
           		lcd_clear();
           		lcd_set_cursor(0, 0);
	        	lcd_display_string("Reset after 10 sec");
	       break;

/*        case MENU_RUNNING:
            // Меню при работе помпы
            lcd_set_cursor(0, 0);
            lcd_display_string("Aqua-Vita");

            lcd_set_cursor(1, 0);
            char buffer3[20];
            snprintf(buffer3, sizeof(buffer3), "Toplam: %d TL", total_cash);
            lcd_display_string(buffer3);

            lcd_set_cursor(2, 0);
            char buffer4[20];
            snprintf(buffer4, sizeof(buffer4), "Litre: %.2f L", remaining_liters);
            lcd_display_string(buffer4);
            vTaskDelay(pdMS_TO_TICKS(20));
            char buffer_clear_line[15];
            snprintf(buffer_clear_line, sizeof(buffer_clear_line), "             ");
            vTaskDelay(pdMS_TO_TICKS(5));
            break;
*/            

    		//static bool firstRun = true;    
			/*static float lastRemainingLiters = -1.0f; 
			static float lastDispensedLiters = -1.0f;
			static int lastTotalCash = -1; */
			
			case MENU_FILL:
			{
				lcd_clear();
			    vTaskDelay(pdMS_TO_TICKS(50));
			    if (strcmp(current_language, "tr") == 0) {
			        lcd_display_string_clean(0, "     Aqua-Vita     ");
			        lcd_display_string_clean(1, "Su dolduruldu:");
			    } else if (strcmp(current_language, "uz") == 0) {
			        lcd_display_string_clean(0, "     AquaBox       ");
			        lcd_display_string_clean(1, "Suv quyildi:");
			    } else if (strcmp(current_language, "en") == 0) {
			        lcd_display_string_clean(0, "     AquaBox       ");
			        lcd_display_string_clean(1, "Fill water:");
			    }
			    snprintf(buffer1, sizeof(buffer1), "%.2f L", dispensed_liters);
			    lcd_set_cursor(1, 13);
			    lcd_display_string(buffer1);
			    /*snprintf(buffer1, sizeof(buffer1), "%.2f L", dispensed_liters);
			    lcd_display_string_clean(2, buffer1);*/
				/*if(strcmp(current_language, "tr") == 0){
					lcd_clear();
					vTaskDelay(pdMS_TO_TICKS(100));
			        lcd_set_cursor(0, 5);
			        lcd_display_string("Aqua-Vita");
			        lcd_set_cursor(0, 15);
			        lcd_display_string("");
			        
			        vTaskDelay(pdMS_TO_TICKS(50));
			        lcd_set_cursor(1, 4);
			        lcd_display_string("Su dolduruldu:");
			        
			        vTaskDelay(pdMS_TO_TICKS(50));
			        lcd_set_cursor(2, 8);
			        lcd_display_string(dispensed_liters);
			        
			        vTaskDelay(pdMS_TO_TICKS(50));
			        char buffer1[20];
			        snprintf(buffer1, sizeof(buffer1), "%.2f L", dispensed_liters);
			        lcd_set_cursor(2, 8);
			        vTaskDelay(pdMS_TO_TICKS(50));
			        lcd_display_string(buffer1);
			     }
			     else if(strcmp(current_language, "uz") == 0){
					lcd_clear();
					vTaskDelay(pdMS_TO_TICKS(100));
					lcd_set_cursor(0, 5);
			        lcd_display_string("AquaBox");
			        lcd_set_cursor(0, 15);
			        lcd_display_string("");
			        
			        vTaskDelay(pdMS_TO_TICKS(50));
			        lcd_set_cursor(1, 4);
			        lcd_display_string("Suv quyildi:");
			        
			        vTaskDelay(pdMS_TO_TICKS(50));
			        char buffer1[20];
			        snprintf(buffer1, sizeof(buffer1), "%.2f L", dispensed_liters);
			        lcd_set_cursor(2, 8);
			        vTaskDelay(pdMS_TO_TICKS(60));
			        lcd_display_string(buffer1);
				 }
				 else if(strcmp(current_language, "en") == 0){
					lcd_clear();
					vTaskDelay(pdMS_TO_TICKS(50));
					lcd_set_cursor(0, 5);
			        lcd_display_string("AquaBox");
			        lcd_set_cursor(0, 15);
			        lcd_display_string("");
			        
			        vTaskDelay(pdMS_TO_TICKS(50));
			        lcd_set_cursor(1, 4);
			        lcd_display_string("Fill water:");
			        
			        vTaskDelay(pdMS_TO_TICKS(50));
			        lcd_set_cursor(2, 8);
			        lcd_display_string(dispensed_liters);
			        vTaskDelay(pdMS_TO_TICKS(50));
			        char buffer1[20];
			        snprintf(buffer1, sizeof(buffer1), "%.2f L", dispensed_liters);
			        lcd_set_cursor(2, 8);
			        vTaskDelay(pdMS_TO_TICKS(60));
			        lcd_display_string(buffer1);
				 }*/
			 break;
			 }
			 
			 
			case MENU_RUNNING:
			{
			    // Эти переменные объявляем статическими, чтобы сохранять их значение между вызовами
			    static int lastTotalCashDigits = 0;
			    static int lastDispensedLitersDigits = 0;
			
			    // Локальные буферы для новых строк (по 30 символов с запасом)
			    char line0[30], line1[30], line2[30], line3[30];
			    memset(line0, 0, sizeof(line0));
			    memset(line1, 0, sizeof(line1));
			    memset(line2, 0, sizeof(line2));
			    memset(line3, 0, sizeof(line3));
			
			    //----------------------------------------------------------------
			    // 1. Формируем строку line0 (шапка)
			    if (strcmp(current_language, "tr") == 0) {
			        snprintf(line0, sizeof(line0), "Aqua-Vita");
			    } else {
			        // Для "uz" и "en" одинаково, если хотите — разделите
			        snprintf(line0, sizeof(line0), "AquaBox");
			    }
			
			    //----------------------------------------------------------------
			    // 2. Проверяем уменьшение разрядности total_cash
			    int totalCashDigits = get_digit_count(total_cash);
			    if (totalCashDigits < lastTotalCashDigits) {
			        // Если разрядов стало меньше — нужно сначала «стереть» прошлую строку 1
			        // Только если там что‑то было (чтобы не дёргать дисплей зря)
			        if (strcmp(prev_line1, "") != 0) {
			            lcd_display_string_clean(1, "");
			            strcpy(prev_line1, "");
			        }
			    }
			    lastTotalCashDigits = totalCashDigits;
			
			    // Формируем строку line1
			    if (strcmp(current_language, "tr") == 0) {
			        snprintf(line1, sizeof(line1), "Toplam: %d TL", total_cash);
			    } else if (strcmp(current_language, "uz") == 0) {
			        snprintf(line1, sizeof(line1), "Jami: %d Sum", total_cash);
			    } else {
			        snprintf(line1, sizeof(line1), "Sum: %d $", total_cash);
			    }
			
			    //----------------------------------------------------------------
			    // 3. Проверяем уменьшение разрядности dispensed_liters
			    int dispensedLitersDigits = get_digit_count((int)dispensed_liters);
			    if (dispensedLitersDigits < lastDispensedLitersDigits) {
			        // Если разрядов меньше — стереть предыдущую строку 2
			        if (strcmp(prev_line2, "") != 0) {
			            lcd_display_string_clean(2, "");
			            strcpy(prev_line2, "");
			        }
			    }
			    lastDispensedLitersDigits = dispensedLitersDigits;
			
			    // Формируем строку line2
			    if (strcmp(current_language, "tr") == 0) {
			        snprintf(line2, sizeof(line2), "Verildi: %.2f L", dispensed_liters);
			    } else if (strcmp(current_language, "uz") == 0) {
			        snprintf(line2, sizeof(line2), "Tuldirilgan: %.2f L", dispensed_liters);
			    } else {
			        snprintf(line2, sizeof(line2), "Dispensed: %.2f L", dispensed_liters);
			    }
			
			    //----------------------------------------------------------------
			    // 4. line3 у нас пустая
			    strcpy(line3, "");
			
			    //----------------------------------------------------------------
			    // 5. Теперь выводим ТОЛЬКО если новая строка != предыдущей
			    if (strcmp(prev_line0, line0) != 0) {
			        lcd_display_string_clean(0, line0);
			        strcpy(prev_line0, line0);
			    }
			    if (strcmp(prev_line1, line1) != 0) {
			        lcd_display_string_clean(1, line1);
			        strcpy(prev_line1, line1);
			    }
			    if (strcmp(prev_line2, line2) != 0) {
			        lcd_display_string_clean(2, line2);
			        strcpy(prev_line2, line2);
			    }
			    if (strcmp(prev_line3, line3) != 0) {
			        lcd_display_string_clean(3, line3);
			        strcpy(prev_line3, line3);
			    }
			    lcd_set_cursor(3, 0);
			    lcd_display_string("                   ");
			
			    break;
			}

			 /*case MENU_RUNNING:
			 static int lastTotalCashDigits = 0;
			 static int lastDispensedLitersDigits = 0;
			 {
			    if (strcmp(current_language, "tr") == 0) {
			        lcd_display_string_clean(0, "Aqua-Vita");
			        lcd_display_string_clean(3, ""); 
			    } else if (strcmp(current_language, "uz") == 0) {
			        lcd_display_string_clean(0, "AquaBox");
			        lcd_display_string_clean(3, ""); 
			    } else if (strcmp(current_language, "en") == 0) {
			        lcd_display_string_clean(0, "AquaBox");
			        lcd_display_string_clean(3, ""); 
			    }
			
			    int totalCashDigits = get_digit_count(total_cash);
			    if (totalCashDigits < lastTotalCashDigits) {
			        lcd_display_string_clean(1, ""); 
			    }
			    lastTotalCashDigits = totalCashDigits;
			
			    char buffer1[21];
			    if (strcmp(current_language, "tr") == 0) {
			        snprintf(buffer1, sizeof(buffer1), "Toplam: %d TL", total_cash);
			        lcd_display_string_clean(3, ""); 
			    } else if (strcmp(current_language, "uz") == 0) {
			        snprintf(buffer1, sizeof(buffer1), "Jami: %d Sum", total_cash);
			        lcd_display_string_clean(3, ""); 
			    } else if (strcmp(current_language, "en") == 0) {
			        snprintf(buffer1, sizeof(buffer1), "Sum: %d $", total_cash);
			        lcd_display_string_clean(3, ""); 
			    }
			    lcd_display_string_clean(1, buffer1);
			
			    int dispensedLitersDigits = get_digit_count((int)dispensed_liters);
			    if (dispensedLitersDigits < lastDispensedLitersDigits) {
			        lcd_display_string_clean(2, ""); 
			    }
			    lastDispensedLitersDigits = dispensedLitersDigits;
			
			    char buffer2[21];
			    if (strcmp(current_language, "tr") == 0) {
			        snprintf(buffer2, sizeof(buffer2), "Verildi: %.2f L", dispensed_liters);
			    } else if (strcmp(current_language, "uz") == 0) {
			        snprintf(buffer2, sizeof(buffer2), "Tuldirilgan: %.2f L", dispensed_liters);
			    } else if (strcmp(current_language, "en") == 0) {
			        snprintf(buffer2, sizeof(buffer2), "Dispensed: %.2f L", dispensed_liters);
			    }
			    lcd_display_string_clean(2, buffer2);
			    lcd_display_string_clean(3, ""); 
			
			    break;
			}*/

			/*static int lastTotalCashDigits = 0;
			static int lastDispensedLitersDigits = 0;
			case MENU_RUNNING:
			{
				if (strcmp(current_language, "tr") == 0) {
			        lcd_set_cursor(0, 0);
			        lcd_display_string("Aqua-Vita");
			        lcd_set_cursor(0, 9);
			        vTaskDelay(pdMS_TO_TICKS(50));
			        lcd_display_string("           ");
			        vTaskDelay(pdMS_TO_TICKS(50));
			
			        int totalCashDigits = get_digit_count(total_cash);
			        if (totalCashDigits < lastTotalCashDigits) {
			            lcd_set_cursor(1, 0);
			            lcd_display_string("                    "); // Очистка строки
			            vTaskDelay(pdMS_TO_TICKS(10));
			        }
			        lastTotalCashDigits = totalCashDigits; // Обновляем предыдущее значение
			
			        // Выводим новое значение
			        lcd_set_cursor(1, 0);
			        char buffer1[20];
			        snprintf(buffer1, sizeof(buffer1), "Toplam: %d TL", total_cash);
			        lcd_display_string(buffer1);
			
			        vTaskDelay(pdMS_TO_TICKS(50));
			
			        // Проверка уменьшения разрядности dispensed_liters
			        int dispensedLitersDigits = get_digit_count((int)dispensed_liters);
			        if (dispensedLitersDigits < lastDispensedLitersDigits) {
			            lcd_set_cursor(2, 0);
			            lcd_display_string("                    "); // Очистка строки
			            vTaskDelay(pdMS_TO_TICKS(10));
			        }
			        lastDispensedLitersDigits = dispensedLitersDigits; // Обновляем предыдущее значение
			
			        // Выводим новое значение
			        lcd_set_cursor(2, 0);
			        char buffer5[20];
			        snprintf(buffer5, sizeof(buffer5), "Verildi: %.2f L", dispensed_liters);
			        lcd_display_string(buffer5);
			        
			        lcd_set_cursor(3, 0);
			        vTaskDelay(pdMS_TO_TICKS(30));
			        lcd_display_string("                    ");
			
			        vTaskDelay(pdMS_TO_TICKS(30));
			    }
			
			    else if (strcmp(current_language, "uz") == 0) {
			        lcd_set_cursor(0, 0);
			        lcd_display_string("AquaBox");
			        vTaskDelay(pdMS_TO_TICKS(100));
			        lcd_set_cursor(0, 7);
			        lcd_display_string("          ");
			
			        // Проверка уменьшения разрядности total_cash
			        int totalCashDigits = get_digit_count(total_cash);
			        if (totalCashDigits < lastTotalCashDigits) {
			            lcd_set_cursor(1, 0);
			            lcd_display_string("                    "); // Очистка строки
			            vTaskDelay(pdMS_TO_TICKS(10));
			        }
			        lastTotalCashDigits = totalCashDigits;
			
			        lcd_set_cursor(1, 0);
			        char buffer1[20];
			        snprintf(buffer1, sizeof(buffer1), "Jami: %d Sum", total_cash);
			        lcd_display_string(buffer1);
			
			        vTaskDelay(pdMS_TO_TICKS(50));
			
			        // Проверка уменьшения разрядности dispensed_liters
			        int dispensedLitersDigits = get_digit_count((int)dispensed_liters);
			        if (dispensedLitersDigits < lastDispensedLitersDigits) {
			            lcd_set_cursor(2, 0);
			            lcd_display_string("                    "); // Очистка строки
			            vTaskDelay(pdMS_TO_TICKS(10));
			        }
			        lastDispensedLitersDigits = dispensedLitersDigits;
			
			        lcd_set_cursor(2, 0);
			        char buffer5[20];
			        snprintf(buffer5, sizeof(buffer5), "Tuldirilgan: %.2f L", dispensed_liters);
			        lcd_display_string(buffer5);
			        
			        lcd_set_cursor(3, 0);
			        vTaskDelay(pdMS_TO_TICKS(30));
			        lcd_display_string("                    ");
			
			        vTaskDelay(pdMS_TO_TICKS(30));
			    }
			
			    else if (strcmp(current_language, "en") == 0) {
			        lcd_set_cursor(0, 0);
			        lcd_display_string("AquaBox");
			        vTaskDelay(pdMS_TO_TICKS(100));
			
			        // Проверка уменьшения разрядности total_cash
			        int totalCashDigits = get_digit_count(total_cash);
			        if (totalCashDigits < lastTotalCashDigits) {
			            lcd_set_cursor(1, 0);
			            lcd_display_string("                    "); // Очистка строки
			            vTaskDelay(pdMS_TO_TICKS(10));
			        }
			        lastTotalCashDigits = totalCashDigits;
			
			        lcd_set_cursor(1, 0);
			        char buffer1[20];
			        snprintf(buffer1, sizeof(buffer1), "Sum: %d $", total_cash);
			        lcd_display_string(buffer1);
			
			        vTaskDelay(pdMS_TO_TICKS(50));
			
			        // Проверка уменьшения разрядности dispensed_liters
			        int dispensedLitersDigits = get_digit_count((int)dispensed_liters);
			        if (dispensedLitersDigits < lastDispensedLitersDigits) {
			            lcd_set_cursor(2, 0);
			            lcd_display_string("                    "); // Очистка строки
			            vTaskDelay(pdMS_TO_TICKS(10));
			        }
			        lastDispensedLitersDigits = dispensedLitersDigits;
			
			        lcd_set_cursor(2, 0);
			        char buffer5[20];
			        snprintf(buffer5, sizeof(buffer5), "Dispensed: %.2f L", dispensed_liters);
			        lcd_display_string(buffer5);
			        
			        lcd_set_cursor(3, 0);
			        vTaskDelay(pdMS_TO_TICKS(30));
			        lcd_display_string("                    ");
			
			        vTaskDelay(pdMS_TO_TICKS(40));
			    }
			
			    else {
			        return;
			    }*/
				/*if(strcmp(current_language, "tr") == 0){
			        lcd_set_cursor(0, 0);
			        lcd_display_string("Aqua-Vita");
			        lcd_set_cursor(0, 9);
			        lcd_display_string("           ");
			        vTaskDelay(pdMS_TO_TICKS(50));
			        
			        if (lastTotalCash != total_cash)
			        {
			            lcd_set_cursor(1, 0);
			            char buffer1[20];
			            snprintf(buffer1, sizeof(buffer1), "Toplam: %d TL", total_cash);
			            lcd_display_string(buffer1);
			
			            lastTotalCash = total_cash;
			        }
			        
			        
			
			        // Обновляем оставшиеся литры только при изменении
			        if (lastRemainingLiters != remaining_liters)
			        {
			            lcd_set_cursor(2, 0);
			            char buffer4[20];
			            snprintf(buffer4, sizeof(buffer4), "Kalan: %.2f L", remaining_liters);
			            lcd_display_string(buffer4);
			
			            lastRemainingLiters = remaining_liters;
			        }
			        vTaskDelay(pdMS_TO_TICKS(50));
			        if (lastDispensedLiters != dispensed_liters)
			        {
			            lcd_set_cursor(2, 0);
			            char buffer5[20];
			            snprintf(buffer5, sizeof(buffer5), "Verildi: %.2f L", dispensed_liters);
			            lcd_display_string(buffer5);
			
			            lastDispensedLiters = dispensed_liters;
			        }
			        vTaskDelay(pdMS_TO_TICKS(30));
			    }
			    
			    else if(strcmp(current_language, "uz") == 0){
			        lcd_set_cursor(0, 0);
			        lcd_display_string("AquaBox");
			
			        lcd_set_cursor(0, 7);
			        lcd_display_string("          ");
			        if (lastTotalCash != total_cash)
			        {
			            lcd_set_cursor(1, 0);
			            char buffer1[20];
			            snprintf(buffer1, sizeof(buffer1), "Jami: %d Sum", total_cash);
			            lcd_display_string(buffer1);
			
			            lastTotalCash = total_cash;
			        }
			
			        // Обновляем оставшиеся литры только при изменении
			        if (lastRemainingLiters != remaining_liters)
			        {
			            lcd_set_cursor(2, 0);
			            char buffer4[20];
			            snprintf(buffer4, sizeof(buffer4), "Qolgan: %.2f L", remaining_liters);
			            lcd_display_string(buffer4);
			
			            lastRemainingLiters = remaining_liters;
			        }
			        vTaskDelay(pdMS_TO_TICKS(50));
			        if (lastDispensedLiters != dispensed_liters)
			        {
			            lcd_set_cursor(2, 0);
			            vTaskDelay(pdMS_TO_TICKS(50));
			            char buffer5[20];
			            snprintf(buffer5, sizeof(buffer5), "Tuldirilgan: %.2f L", dispensed_liters);
			            lcd_display_string(buffer5);
			
			            lastDispensedLiters = dispensed_liters;
			            vTaskDelay(pdMS_TO_TICKS(20));
			        }
			        lcd_set_cursor(3, 0);
			        vTaskDelay(pdMS_TO_TICKS(40));
			        lcd_display_string("                    ");
			        vTaskDelay(pdMS_TO_TICKS(40));
			    }
			
			    else if(strcmp(current_language, "en") == 0){
			        lcd_set_cursor(0, 0);
			        lcd_display_string("AquaBox");
			        vTaskDelay(pdMS_TO_TICKS(100));
			        if (lastTotalCash != total_cash)
			        {
			            lcd_set_cursor(1, 0);
			            char buffer1[20];
			            snprintf(buffer1, sizeof(buffer1), "Sum: %d $", total_cash);
			            lcd_display_string(buffer1);
			
			            lastTotalCash = total_cash;
			        }
			
			        // Обновляем оставшиеся литры только при изменении
			        if (lastRemainingLiters != remaining_liters)
			        {
			            lcd_set_cursor(2, 0);
			            char buffer4[20];
			            snprintf(buffer4, sizeof(buffer4), "Left: %.2f L", remaining_liters);
			            lcd_display_string(buffer4);
			
			            lastRemainingLiters = remaining_liters;
			        }
			        vTaskDelay(pdMS_TO_TICKS(50));
			        if (lastDispensedLiters != dispensed_liters)
			        {
			            lcd_set_cursor(2, 0);
			            char buffer5[20];
			            snprintf(buffer5, sizeof(buffer5), "Dispensed: %.2f L", dispensed_liters);
			            lcd_display_string(buffer5);
			
			            lastDispensedLiters = dispensed_liters;
			        }
			        lcd_set_cursor(3, 0);
			        lcd_display_string("                    ");
			        vTaskDelay(pdMS_TO_TICKS(40));
			    }
			
			    else {
			        return;
			    }*/
				/*if(strcmp(current_language, "tr") == 0){
				lcd_set_cursor(0, 0);
	            lcd_display_string("Aqua-Vita");
	
	            lcd_set_cursor(1, 0);
	            char buffer1[20];
	            snprintf(buffer1, sizeof(buffer1), "Toplam: %d TL", total_cash);
	            lcd_display_string(buffer1);
	            
	            if (lastRemainingLiters != remaining_liters)
		    		{
		        		lcd_set_cursor(2, 0);
		        		char buffer4[20];
		        		snprintf(buffer4, sizeof(buffer4), "Litre: %.2f L", remaining_liters);
		        		lcd_display_string(buffer4);
		
		        		lastRemainingLiters = remaining_liters;
		    		}
	
	            lcd_set_cursor(2, 0);
	            char buffer2[20];
	            snprintf(buffer2, sizeof(buffer2), "Litres: %.2f L", remaining_liters);
	            lcd_display_string(buffer2);
	            
			}
			
			else if(strcmp(current_language, "uz") == 0){
				lcd_set_cursor(0, 0);
	            lcd_display_string("AquaBox");
	            
	            lcd_set_cursor(0, 7);
	            lcd_display_string("          ");
	
	            lcd_set_cursor(1, 0);
	            char buffer1[20];
	            snprintf(buffer1, sizeof(buffer1), "Jami: %d Sum", total_cash);
	            lcd_display_string(buffer1);
	            
	
	            lcd_set_cursor(2, 0);
	            char buffer2[20];
	            snprintf(buffer2, sizeof(buffer2), "Litr: %.2f L", remaining_liters);
	            lcd_display_string(buffer2);
			}
			else if(strcmp(current_language, "en") == 0){
				lcd_set_cursor(0, 0);
	            lcd_display_string("AquaBox");
	
	            lcd_set_cursor(1, 0);
	            char buffer1[20];
	            snprintf(buffer1, sizeof(buffer1), "Sum: %d $", total_cash);
	            lcd_display_string(buffer1);
	
	            lcd_set_cursor(2, 0);
	            char buffer2[20];
	            snprintf(buffer2, sizeof(buffer2), "Litres: %.2f L", sold_litres);
	            lcd_display_string(buffer2);
			}
			else{
				return;
			}*/
				
	    		/*break;
				}*/

            


            
            
            
		        case MENU_OZON:
		            lcd_display_message_ozon();
		            break;
		        case MENU_REGISTER:
		            lcd_registation_imei_device();
		            break;
		            
		        case MENU_INIT:
		            lcd_initialization_menu();
		            break;
		        case MENU_THANK:
		        	lcd_thank_menu();
		        	break;
		        case MENU_INCASHMENT:
		        	lcd_incashment_show();
		        	break;
		        case MENU_UPDATE_PRICE:
		        	update_price();
		        	break;
		        case MENU_INSERT_BALANCE:
		        	show_balance_screen();
		        	break;
		        case MENU_INHIBIT:
		        	inhibit_menu();
		        	break;
		        case MENU_PAYMENT_UZUM:
		            if(strcmp(current_language, "uz") == 0){
						online_payment_uzum();
					}
					else{
						return;
					}
		            break;
		        case MENU_PAYMENT_PAYME:
		        	if(strcmp(current_language, "uz") == 0){
						online_payment_payme();
					}
					else{
						return;
					}
		        	break;
		        case MENU_PAYMENT_CLICK:
		        	if(strcmp(current_language, "uz") == 0){
						online_payment_click();
					}
					else{
						return;
					}
					break;
				case MENU_OTA_UPDATE:
					if(ota_requested == true){
						lcd_clear();
						lcd_set_cursor(2, 0);
			            char buffer4[20];
			            lcd_display_string("Updating Firmware");
					}
					else{
						return;
					}
					
		        	break;
    }
	int64_t now = esp_timer_get_time();
	if (now - last_display_update_time > DISPLAY_REFRESH_INTERVAL_US) {
	    if (current_menu_state != MENU_IDLE) {
	        ESP_LOGI(TAG, "🔄 Принудительное обновление экрана по таймеру");
	        vTaskDelay(pdMS_TO_TICKS(200));
	        previous_state = -1;
	    }
	    last_display_update_time = now;
	}

    /*    // Принудительное обновление каждые 60 секунд
    int64_t now = esp_timer_get_time(); // текущее время в микросекундах
    if (now - last_display_update_time > DISPLAY_REFRESH_INTERVAL_US) {
        ESP_LOGI(TAG, "🔄 Принудительное обновление экрана по таймеру");
        previous_state = -1;  // Сброс, чтобы очистить кэш и перерисовать всё
        last_display_update_time = now;
    }*/

}


void lcd_clear(void) {
    lcd_send_byte(0x01, LCD_CMD); 
    vTaskDelay(pdMS_TO_TICKS(5)); 
}


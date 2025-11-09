#include "control_unit.h"
#include <inttypes.h>
#include "driver/gpio.h"
#include "driver/pulse_cnt.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "lcd.h"
#include "bill_acceptor.h"
#include "coin_counter.h"
#include "freertos/timers.h"
#include "sim800l.h"
#include "nvs.h"
#include "nvs_flash.h"
#include <string.h>
#include "ota_update.h"
#include <math.h>
#include "esp_task_wdt.h"
#include <stdint.h>
#include "sim800l.h"
#include "driver/uart.h"
#include "tds.h"
#include "bill_acceptor_ict104u.h"
#include "freertos/semphr.h"
#include "bill_acceptor_ict104u.h"

extern char transaction_id[100];

extern volatile payment_source_t current_payment_source;
extern volatile int session_ewallet_amount;

static bool is_pomp_running;
static bool is_acceptor_inhibited_by_low_liters = false;
static volatile uint64_t stop_press_start_time = 0;
#define MIN_PRESS_DURATION_US 50000  
#define MAX_PRESS_DURATION_US 2000000 

volatile bool ozon_button_push = false;
volatile bool stop_button_count = 0;


extern volatile bool g_reset_bill_acceptor;

static TimerHandle_t start_button_timer = NULL;
static TimerHandle_t stop_button_timer = NULL;


static SemaphoreHandle_t money_mutex;
static int encashment_confirm_counter = 0;


extern char date[DATE_BUFFER_SIZE];

extern QueueHandle_t mqttQueueDevice;
extern QueueHandle_t mqttQueuePayment;

extern TaskHandle_t water_system_task_handle;
extern volatile bool terminate_water_system_task;

#define INACTIVITY_TIMEOUT_MS 121000
#define FINAL_WARNING_TIME_MS 10000  
#define DEBOUNCE_PERIOD_MS 300
int32_t last_pulse_count = 0;

volatile bool start_pressed = false;

TimerHandle_t inactivity_display_timer = NULL;
int inactivity_seconds_remaining = INACTIVITY_TIMEOUT_MS / 1000;  // 180 сек
TimerHandle_t payment_refresh_timer = NULL;
extern TimerHandle_t idle_refresh_timer;
TimerHandle_t mqtt_watchdog_timer = NULL;



TimerHandle_t ozon_timer = NULL;
static int ozon_time_remaining = 10;
static TaskHandle_t warning_task_handle = NULL;
static volatile bool final_warning_triggered = false;
volatile bool ozon_blocking = false; 

TimerHandle_t inactivity_timer = NULL;
#define IMEI_MAX_LEN 16
char global_imei[IMEI_MAX_LEN] = {0};
float dispensed_liters_total;
float dispensed_liters = 0.0f;
bool ozon_active = false;

static volatile uint32_t last_start_press_time = 0;
static volatile uint32_t last_stop_press_time = 0;
static volatile uint32_t last_ozon_press_time = 0;
static volatile uint32_t last_encashment_press_time = 0;



static bool sessionEnded = false;
RTC_DATA_ATTR bool first_boot = true;
volatile bool encashment_triggered = false;
extern int sum_totalcash;
volatile int manual_added_cash = 0;
extern int delta_pulse_count;
extern int deposit_cash;  
extern int spent_cash;    
extern int delta_pulse_count;
int new_total;

#define ENCASHMENT_TRIGGER_COUNT 10
static int encashment_press_count = 0;

bool init_show = true;
int CALIBRATION_FACTOR = 475;

RTC_DATA_ATTR bool first_boot_of_session = false;
static menu_state_t previous_menu_state = MENU_IDLE;
extern bool transaction_sent;
extern volatile unsigned int total_bills;
bool register_device = false;

//#define INACTIVITY_TIMEOUT_MS 180000 

#define DEBOUNCE_DELAY_MS 200  
//static uint32_t last_press_time = 0;
extern volatile int total_cash;  
float sold_litres      = 0.0f;  
int litres_price     = 3; 
float remaining_liters = 0.0f;  
bool  pump_running     = false; 


static const char *TAG = "CONTROL_UNIT";
#define PCNT_HIGH_LIMIT  30000
#define PCNT_LOW_LIMIT   -30000
static pcnt_unit_handle_t flow_pcnt_unit = NULL;
QueueHandle_t event_queue = NULL;
/*typedef enum {
    EVENT_START_PUMP,
    EVENT_STOP_PUMP,
    EVENT_OZON_START,
    EVENT_FLOW_PULSE,
    EVENT_REGISTER_FIRST,
    EVENT_ENCASHMENT,
    EVENT_OTA_UPDATE,
    EVENT_BILL_INSERTED,
    EVENT_RESET_ATM
} water_event_t;*/
bool ozon_allowed = false;
static void IRAM_ATTR flow_sensor_isr_handler(void *arg) {
	
}

static volatile water_event_t last_sent_event = -1;

void update_calibration_factor(int new_factor) {
    if (new_factor > 0 && new_factor != CALIBRATION_FACTOR) {
        ESP_LOGI(TAG, "Получена команда на изменение CALIBRATION_FACTOR с %d на %d", CALIBRATION_FACTOR, new_factor);
        CALIBRATION_FACTOR = new_factor;
        save_calibration_factor(new_factor);
    } else {
        ESP_LOGW(TAG, "Попытка установить некорректный или такой же CALIBRATION_FACTOR: %d", new_factor);
    }
}

void button_timer_callback(TimerHandle_t xTimer){
	uint32_t button_pin = (uint32_t)pvTimerGetTimerID(xTimer);

	gpio_intr_enable((gpio_num_t)button_pin);
}

void mqtt_watchdog_callback(TimerHandle_t xTimer)
{
    ESP_LOGE(TAG, "MQTT Watchdog timeout! No publish for 2 minutes. Restarting ESP...");
    esp_restart();  
}


void inactivity_display_callback(TimerHandle_t xTimer) {
    static bool first_draw = true;  

    if (current_menu_state != MENU_PAYMENT) {
        xTimerStop(inactivity_display_timer, 0);
        first_draw = true;
        return;
    }

    if (inactivity_seconds_remaining <= 0) {
        xTimerStop(inactivity_display_timer, 0);
        first_draw = true;
        return;
    }

    inactivity_seconds_remaining--;

    if (first_draw || (inactivity_seconds_remaining % 10 == 0)) {
        char buffer[12];
        snprintf(buffer, sizeof(buffer), "%ds", inactivity_seconds_remaining);
        lcd_set_cursor(3, 16);
        lcd_display_string(buffer);
        first_draw = false;
    }
}



static void payment_refresh_callback(TimerHandle_t xTimer)
{
    if (current_menu_state == MENU_PAYMENT) {
        ESP_LOGI(TAG, "Refreshing MENU_PAYMENT after delay...");
        //vTaskDelay(pdMS_TO_TICKS(100)); 
        lcd_set_menu_state(MENU_PAYMENT);
        //menu_display();
        xTimerStart(payment_refresh_timer, 0);
        
    }
}


void idle_refresh_timer_callback(TimerHandle_t xTimer) {
    if (current_menu_state == MENU_IDLE) {
        ESP_LOGI(TAG, "⏰ IdleRefreshTimer 30s: force menu redraw.");
        previous_menu_state = -1;
        menu_display();
    }
}




/*
static void final_warning_task(void *arg) {
    while (1) {
        if (final_warning_triggered) {
            final_warning_triggered = false;

            ESP_LOGW(TAG, "Showing final warning screen...");
            lcd_set_menu_state(MENU_WARNING);
            vTaskDelay(pdMS_TO_TICKS(FINAL_WARNING_TIME_MS)); 

            if (!pump_running) {
                ESP_LOGW(TAG, "No response from user. Resetting values and restarting.");
                total_cash = 0;
                remaining_liters = 0.0f;
                sold_litres = 0.0f;
                perform_soft_reset();
                lcd_set_menu_state(MENU_IDLE);
                //esp_restart();
            } else {
                ESP_LOGI(TAG, "User resumed activity. Skipping reset.");
            }
        }

        vTaskDelay(pdMS_TO_TICKS(500));
    }
}
*/

 
void update_total_cash()
{

	if(xSemaphoreTake(money_mutex, pdMS_TO_TICKS(1000)) == pdTRUE){

    //int coins = coin_counter_get_total();
    //Pulse
    //int banknotes = bill_counter_get_total();
    //ICT104U
    int banknotes = get_ict104u_total_bills();
    //bill_counter_get_total();
    new_total =  banknotes; //coins +
    total_cash = banknotes; //coins +

    ESP_LOGI(TAG, "update_total_cash: banknotes=%d,  old total=%d, new_total=%d", 
             banknotes, total_cash, new_total); //coins,
             
    if(inactivity_timer != NULL){
		xTimerReset(inactivity_timer, 0);
	}

	
    if (new_total > deposit_cash) {  
		if (current_payment_source == PAYMENT_SOURCE_UNDEFINED) {
                current_payment_source = PAYMENT_SOURCE_CASH;
                ESP_LOGI(TAG, "Источник платежа для сессии установлен: НАЛИЧНЫЕ");
        }
        deposit_cash = new_total;  
    }

    total_cash = deposit_cash - spent_cash;
    if (total_cash < 0) total_cash = 0;  

    
    /*if (litres_price > 0.0f) {
        float new_sold_litres = (float)total_cash / litres_price;
        if (new_sold_litres > sold_litres) {
            float diff = new_sold_litres - sold_litres;
            remaining_liters += diff;
            sold_litres = new_sold_litres;
        }
        ESP_LOGI(TAG, "Updated remaining_liters: %.2f L (sold_litres=%.2f)", remaining_liters, sold_litres);
    }*/

    if (litres_price > 0) {
        float total_entitled_liters = (float)deposit_cash / litres_price;

        sold_litres = total_entitled_liters;
        
        if (dispensed_liters > sold_litres + 1.0f){
			float diff_liters = dispensed_liters - sold_litres;
			float refund_money = diff_liters * litres_price;
			
			deposit_cash += refund_money;
		}

        remaining_liters = total_entitled_liters - dispensed_liters;

        if (remaining_liters < 0) {
            remaining_liters = 0;
        }

        ESP_LOGI(TAG, "Recalculated session: Entitled=%.2f L, Dispensed=%.2f L, Remaining=%.2f L",
                 total_entitled_liters, dispensed_liters, remaining_liters);
    }

    xSemaphoreGive(money_mutex);


    if (deposit_cash > 0 || total_cash > 0 || new_total > 0) {
        lcd_set_menu_state(MENU_PAYMENT);
        ESP_LOGI(TAG, "Switching to MENU_PAYMENT (deposit_cash=%d, total_cash=%d)", deposit_cash, total_cash);
        if (payment_refresh_timer) {
		    xTimerReset(payment_refresh_timer, 0);
		}

    } else {
        lcd_set_menu_state(MENU_IDLE);
        
        if (idle_refresh_timer) {
		    xTimerReset(idle_refresh_timer, 0);
		}
        ESP_LOGI(TAG, "Switching to MENU_IDLE (deposit_cash=0)");
    }
	}
    else{
    	ESP_LOGE(TAG, "Failed to take money_mutex in update_total_cash");
    }

}


void reset_transaction_state()
{
    ESP_LOGI(TAG, "Resetting transaction variables and hardware counters...");

    if(xSemaphoreTake(money_mutex, pdMS_TO_TICKS(1000)) == pdTRUE){

		reset_transaction_sent_flag();
		pump_running = false;
		sessionEnded = true;
		ozon_button_push = false;
		new_total = 0;
		total_cash = 0;
		deposit_cash = 0;
		spent_cash = 0;
		sold_litres = 0.0f;
		remaining_liters = 0.0f;
		dispensed_liters = 0.0f;
		dispensed_liters_total = 0.0f;
		delta_pulse_count = 0;
		last_pulse_count = 0;

		coin_counter_reset();
		reset_ict104u_banknote_counts();
		//bill_counter_reset();
		//bill_counter_reset();


		if (flow_pcnt_unit) {
			pcnt_unit_clear_count(flow_pcnt_unit);
		}

		ESP_LOGI(TAG, "✅ Transaction state and counters have been reset.");

		xSemaphoreGive(money_mutex);
    	}
    else{
    	ESP_LOGE(TAG, "Failed to take money_mutex in reset_transaction_state");
    }
}



void perform_soft_reset()
{
    ESP_LOGW(TAG, "===== Performing Soft Reset of Transaction State =====");

    ESP_LOGI(TAG, "Stopping logic timers...");
    if (inactivity_timer)      xTimerStop(inactivity_timer, 0);
    if (payment_refresh_timer) xTimerStop(payment_refresh_timer, 0);
    if (idle_refresh_timer)    xTimerStop(idle_refresh_timer, 0);
    if (ozon_timer)            xTimerStop(ozon_timer, 0);


    ESP_LOGI(TAG, "Resetting event queue...");
    if (event_queue) xQueueReset(event_queue);
    
    reset_transaction_state(); 

       ESP_LOGI(TAG, "Triggering bill acceptor state machine reset...");
       trigger_bill_acceptor_reset();

    ESP_LOGI(TAG, "Resetting UI state...");
    pump_running = false;
    ozon_blocking = false;
    ozon_active = false;
    is_acceptor_inhibited_by_low_liters = false;
    gpio_set_level(PUMP_PIN, 0);
    gpio_set_level(OZON_PIN, 0);
    current_payment_source = PAYMENT_SOURCE_UNDEFINED;
    session_ewallet_amount = 0;
    transaction_id[0] = '\0';

    /*lcd_clear();
    lcd_set_menu_state(MENU_IDLE);*/

    ESP_LOGI(TAG, "Restarting inactivity timer for new session.");
    if (inactivity_timer) xTimerReset(inactivity_timer, 0);

    ESP_LOGI(TAG, "✅ Soft reset complete. System is ready for a new user.");
}

static void final_warning_task(void *arg) {
    while (1) {
        if (final_warning_triggered) {
            final_warning_triggered = false;

            ESP_LOGW(TAG, "Showing final warning screen...");
            lcd_set_menu_state(MENU_WARNING);
            vTaskDelay(pdMS_TO_TICKS(FINAL_WARNING_TIME_MS));

            if (!pump_running) {
                ESP_LOGW(TAG, "No response from user. Resetting values and restarting.");
                /*total_cash = 0;
                remaining_liters = 0.0f;
                sold_litres = 0.0f;*/
                send_transaction_message_once();
                perform_soft_reset();
                lcd_set_menu_state(MENU_IDLE);
                //esp_restart();
            } else {
                ESP_LOGI(TAG, "User resumed activity. Skipping reset.");
            }
        }

        vTaskDelay(pdMS_TO_TICKS(500));
    }
}



/*
void reset_transaction_state()
{
    pump_running = false;
    sessionEnded = true;
    new_total = 0;
    total_cash = 0;
    deposit_cash = 0;
    spent_cash = 0;
    sold_litres = 0.0f;
    remaining_liters = 0.0f;
    dispensed_liters = 0.0f;
    dispensed_liters_total = 0.0f;
    delta_pulse_count = 0;
    total_bills = 0;

    //bill_counter_reset();
    //coin_counter_reset();


    if (flow_pcnt_unit) {
        pcnt_unit_clear_count(flow_pcnt_unit);
    }
    
    
    ESP_LOGI(TAG, "Initializing coin counter...");
    coin_counter_init();
    ESP_LOGI(TAG, "Initializing bill acceptor...");
    bill_counter_init();
    //control_unit_init();
    update_total_cash();

    ESP_LOGI(TAG, "💾 Транзакция сброшена без перезапуска");
}*/


void inactivity_timer_callback(TimerHandle_t xTimer) {
    if (pump_running) {
        ESP_LOGI(TAG, "User is still using the pump, skipping reset.");
        xTimerReset(inactivity_timer, 0);
        return;
    }

    if (remaining_liters > 0.0f) {
        ESP_LOGW(TAG, "User has remaining liters, triggering warning...");
        final_warning_triggered = true;
    } else {
        ESP_LOGI(TAG, "No activity detected, resetting system...");
        lcd_set_menu_state(MENU_IDLE);
    }
}


void ozon_timer_callback(TimerHandle_t xTimer)
{
    /*if (current_menu_state != MENU_OZON) {
        xTimerStop(ozon_timer, 0);
        return;
    }*/
    if (ozon_time_remaining > 0) {
        ozon_time_remaining--;
    }

    if (ozon_time_remaining > 0 && current_menu_state == MENU_OZON) {
        char buffer[21];
        snprintf(buffer, sizeof(buffer), "Ozon: %ds", ozon_time_remaining);
        lcd_display_string_clean(2, buffer);
        ozon_time_remaining--;
    } else{
		xTimerStop(ozon_timer, 0);
        ozon_blocking = false;
        //lcd_display_string_clean(3, "Ozon finished");
        lcd_display_string_clean(3, "");
        gpio_set_level(OZON_PIN, 0);
        ozon_active = false;
        if (pump_running) {
		lcd_set_menu_state(MENU_RUNNING);
		} else if (remaining_liters > 0.0f) {
		    lcd_set_menu_state(MENU_PAYMENT);
		} else {
		    lcd_set_menu_state(MENU_IDLE);
		}
        ESP_LOGI(TAG, "Ozon finished and returned to %d", previous_menu_state);
    }
    update_total_cash();
    //update_total_cash();
}




bool is_any_other_button_pressed(int current_pin) {
    return (gpio_get_level(START_BUTTON_PIN) && current_pin != START_BUTTON_PIN) ||
           (gpio_get_level(STOP_BUTTON_PIN) && current_pin != STOP_BUTTON_PIN) ||
           (gpio_get_level(OZON_BUTTON_PIN) && current_pin != OZON_BUTTON_PIN);
}

static volatile uint32_t last_press_time = 0;  

bool check_debounce() {
    uint32_t current_time = xTaskGetTickCountFromISR() * portTICK_PERIOD_MS;
    if ((current_time - last_press_time) < 800) {
        return false;
    }
    last_press_time = current_time;
    return true;
}
bool check_debounce_per_button(volatile uint32_t *last_time) {
    uint32_t now = xTaskGetTickCountFromISR() * portTICK_PERIOD_MS;
    if ((now - *last_time) < 500) {  // 500 мс
        return false;
    }
    *last_time = now;
    return true;
}


static void IRAM_ATTR start_button_isr_handler(void *arg) {
	BaseType_t xHigherPriorityTaskWoken = pdFALSE;

    if (!check_debounce()) return;
    
    
    if (last_sent_event == EVENT_START_PUMP) return;
    last_sent_event = EVENT_START_PUMP;
    
    start_pressed = true;
    
    if (pump_running == true && ozon_blocking == true) {
        return;
    }
    if(inactivity_timer){
       xTimerResetFromISR(inactivity_timer, 0);
    }

    water_event_t event = EVENT_START_PUMP;
    xQueueSendFromISR(event_queue, &event, NULL);
}

static void IRAM_ATTR stop_button_isr_handler(void *arg) {
    if (!check_debounce()) return;

    if (last_sent_event == EVENT_STOP_PUMP) return;
    last_sent_event = EVENT_STOP_PUMP;

    
    if (total_cash <= 0) {
        ESP_EARLY_LOGW("BUTTON", "❌ STOP нажата, но new_total == 0, игнорируем");
        return;
    }
    
    BaseType_t xHigherPriorityTaskWoken = pdFALSE;
    BaseType_t xHigherPriorityTaskWoken2 = pdFALSE;
    if (inactivity_timer != NULL) {
        xTimerResetFromISR(inactivity_timer, &xHigherPriorityTaskWoken2);
    }
    
    
   if (xHigherPriorityTaskWoken || xHigherPriorityTaskWoken2) {
       portYIELD_FROM_ISR();
   }

    water_event_t event = EVENT_STOP_PUMP;
    xQueueSendFromISR(event_queue, &event, NULL);
}

static void IRAM_ATTR encashment_button_isr_handler(void *arg) {
    if (!check_debounce_per_button(&last_stop_press_time)) return;
    if (gpio_get_level(INCASHMENT_BUTTON_PIN) != 0) return;  // защита от ложного срабатывания

    ESP_EARLY_LOGW("ISR", "📥 Encashment button ISR triggered");

    encashment_triggered = true;

    if (last_sent_event == EVENT_ENCASHMENT) return;
    last_sent_event = EVENT_ENCASHMENT;

    water_event_t event = EVENT_ENCASHMENT;
    xQueueSendFromISR(event_queue, &event, NULL);
}



static void start_inactivity_display_timer(void)
{
    inactivity_seconds_remaining = INACTIVITY_TIMEOUT_MS / 1000;

    if (inactivity_display_timer == NULL) {
        inactivity_display_timer = xTimerCreate(
            "InactDisp",
            pdMS_TO_TICKS(1000),
            pdTRUE,
            NULL,
            inactivity_display_callback);
    }
    /* reset/start */
    xTimerStop(inactivity_display_timer, 0);
    xTimerStart(inactivity_display_timer, 0);
}

static void IRAM_ATTR ozon_button_isr_handler(void *arg){
    if(!check_debounce()) return;
    
    if(last_sent_event == EVENT_OZON_START) return;
    last_sent_event = EVENT_OZON_START;
    
    BaseType_t xHigherPriorityTaskWoken = pdFALSE;
    
    if(inactivity_timer){
        xTimerResetFromISR(inactivity_timer, &xHigherPriorityTaskWoken);
    }
    

    water_event_t event = EVENT_OZON_START;
    xQueueSendFromISR(event_queue, &event, &xHigherPriorityTaskWoken);
    
    if (xHigherPriorityTaskWoken) {
        portYIELD_FROM_ISR();
    }
}
/*static void IRAM_ATTR ozon_button_isr_handler(void *arg) {
    if (!check_debounce()) return;
    
    if (last_sent_event == EVENT_OZON_START) return;
    last_sent_event = EVENT_OZON_START;
    
    water_event_t event = EVENT_OZON_START;

    xQueueSendFromISR(event_queue, &event, NULL);

    BaseType_t xHigherPriorityTaskWoken = pdFALSE;  

    if (inactivity_timer) {
		xTimerStopFromISR(inactivity_timer, &xHigherPriorityTaskWoken);
        xTimerResetFromISR(inactivity_timer, &xHigherPriorityTaskWoken);
        
    }

    if (ozon_timer != NULL) {
        ozon_time_remaining = 10;
        if (xTimerIsTimerActive(ozon_timer)) {
            xTimerResetFromISR(ozon_timer, &xHigherPriorityTaskWoken);
        } else {
            xTimerStartFromISR(ozon_timer, &xHigherPriorityTaskWoken);
        }
    }

    if (xHigherPriorityTaskWoken) {
        portYIELD_FROM_ISR();
    }
}*/


/*static void IRAM_ATTR ozon_button_isr_handler(void *arg) {
    if (!check_debounce()) return;

    water_event_t event = EVENT_OZON_START;

    if (last_sent_event == EVENT_OZON_START) return;
    last_sent_event = EVENT_OZON_START;

    xQueueSendFromISR(event_queue, &event, NULL);

    //if (inactivity_timer) xTimerReset(inactivity_timer, 0);
	if (inactivity_timer) {
        xTimerResetFromISR(inactivity_timer, &xHigherPriorityTaskWoken);
    }
    if (ozon_timer != NULL) {
        ozon_time_remaining = 10; // ← СБРОС ПЕРЕД ПУСКОМ
        if (xTimerIsTimerActive(ozon_timer)) {
            xTimerReset(ozon_timer, 0);
        } else {
            xTimerStart(ozon_timer, 0);
        }
    }
    BaseType_t xHigherPriorityTaskWoken = pdFALSE;

	if (ozon_timer != NULL) {
	    ozon_time_remaining = 10;
	    if (xTimerIsTimerActive(ozon_timer)) {
	        xTimerResetFromISR(ozon_timer, &xHigherPriorityTaskWoken);
	    } else {
	        xTimerStartFromISR(ozon_timer, &xHigherPriorityTaskWoken);
	    }
	}
	if (xHigherPriorityTaskWoken) {
	    portYIELD_FROM_ISR();
	}

}*/

/*static void IRAM_ATTR encashment_button_isr_handler(void *arg) {
    if (!check_debounce_per_button(&last_stop_press_time)) return;
    if (gpio_get_level(INCASHMENT_BUTTON_PIN) != 0) return;  // защита от ложного срабатывания

    ESP_EARLY_LOGW("ISR", "📥 Encashment button ISR triggered");

    encashment_triggered = true;

    if (last_sent_event == EVENT_ENCASHMENT) return;
    last_sent_event = EVENT_ENCASHMENT;

    water_event_t event = EVENT_ENCASHMENT;
    xQueueSendFromISR(event_queue, &event, NULL);
}*/


/*static void IRAM_ATTR ozon_button_isr_handler(void *arg) {
    if (!check_debounce()) return;
    water_event_t event = EVENT_OZON_START;
    
    if (last_sent_event == EVENT_OZON_START) return;
    last_sent_event = EVENT_OZON_START;

    xQueueSendFromISR(event_queue, &event, NULL);
    if (inactivity_timer) xTimerReset(inactivity_timer, 0);
    if (ozon_timer) xTimerReset(ozon_timer, 0);
}*/

/*static void IRAM_ATTR encashment_button_isr_handler(void *arg) {
    if (!check_debounce_per_button(&last_stop_press_time)) return ;
    encashment_triggered = true;
    
    if (last_sent_event == EVENT_ENCASHMENT) return;
    last_sent_event = EVENT_ENCASHMENT;

    water_event_t event = EVENT_ENCASHMENT;
    xQueueSendFromISR(event_queue, &event, NULL);
}*/


/*static void IRAM_ATTR start_button_isr_handler(void *arg) {
    static uint32_t last_press_time = 0;
    uint32_t current_time = xTaskGetTickCountFromISR();

    if ((current_time - last_press_time) < pdMS_TO_TICKS(200)) {
        return;  // Антидребезг: игнорируем слишком быстрые нажатия
    }
    last_press_time = current_time;

    water_event_t event = EVENT_START_PUMP;
    xQueueSendFromISR(event_queue, &event, NULL);
}

static void IRAM_ATTR stop_button_isr_handler(void *arg) {
    static uint32_t last_press_time = 0;
    uint32_t current_time = xTaskGetTickCountFromISR();

    if ((current_time - last_press_time) < pdMS_TO_TICKS(200)) {
        return;  // Антидребезг
    }
    last_press_time = current_time;

    water_event_t event = EVENT_STOP_PUMP;
    xQueueSendFromISR(event_queue, &event, NULL);
    if (inactivity_timer) {
    xTimerReset(inactivity_timer, 0);
}
}

static void IRAM_ATTR ozon_button_isr_handler(void *arg) {
    static uint32_t last_press_time = 0;
    uint32_t current_time = xTaskGetTickCountFromISR();

    if ((current_time - last_press_time) < pdMS_TO_TICKS(200)) {
        return;  // Антидребезг
    }
    last_press_time = current_time;

    water_event_t event = EVENT_OZON_START;
    xQueueSendFromISR(event_queue, &event, NULL);
    if (inactivity_timer) {
    xTimerReset(inactivity_timer, 0);
}
}


static void IRAM_ATTR encashment_button_isr_handler(void *arg) {
    static uint32_t last_press_time = 0;
    uint32_t current_time = xTaskGetTickCountFromISR();

    if ((current_time - last_press_time) < pdMS_TO_TICKS(200)) {
        return;  // Антидребезг
    }
    last_press_time = current_time;

    encashment_triggered = true; // Флаг инкассации

    water_event_t event = EVENT_ENCASHMENT;
    xQueueSendFromISR(event_queue, &event, NULL);
}*/

/*static void IRAM_ATTR encashment_button_isr_handler(void *arg) {
    static uint32_t last_press_time = 0;
    uint32_t current_time = xTaskGetTickCountFromISR();

    if ((current_time - last_press_time) < pdMS_TO_TICKS(200)) {
        return;  // Антидребезг
    }
    last_press_time = current_time;

    encashment_press_count++;

    water_event_t event = (encashment_press_count >= ENCASHMENT_TRIGGER_COUNT)
                          ? EVENT_OTA_UPDATE
                          : EVENT_ENCASHMENT;
    
    xQueueSendFromISR(event_queue, &event, NULL);
}*/


/*static void IRAM_ATTR start_button_isr_handler(void *arg) {
	if(!check_debounce()) return;
    water_event_t event = EVENT_START_PUMP;
    xQueueSendFromISR(event_queue, &event, NULL);
    
    // Перезапуск таймера
    if (xTimerResetFromISR(start_button_timer, NULL) != pdPASS) {
        ESP_LOGE(TAG, "Failed to reset start button timer");
    }
}


static void IRAM_ATTR stop_button_isr_handler(void *arg) {
	if (!check_debounce()) return;
    water_event_t event = EVENT_STOP_PUMP;
    xQueueSendFromISR(event_queue, &event, NULL);
    
    
    if (inactivity_timer) {
        xTimerResetFromISR(inactivity_timer, NULL); // ← сброс таймера бездействия
    }
    // Перезапуск таймера
    if (xTimerResetFromISR(stop_button_timer, NULL) != pdPASS) {
        ESP_LOGE(TAG, "Failed to reset stop button timer");
    }
}


static void IRAM_ATTR ozon_button_isr_handler(void *arg) {
	if (!check_debounce()) return;
    water_event_t event = EVENT_OZON_START;
    xQueueSendFromISR(event_queue, &event, NULL);
    
    // Перезапуск таймера
    if (xTimerResetFromISR(ozon_button_timer, NULL) != pdPASS) {
        ESP_LOGE(TAG, "Failed to reset ozon button timer");
    }
}

static void IRAM_ATTR encashment_button_isr_handler(void *arg){
	if(!check_debounce()) return;
	encashment_press_count++;
	
	water_event_t event;
	if(encashment_press_count >= ENCASHMENT_TRIGGER_COUNT){
		encashment_triggered = true;
		event  = EVENT_OTA_UPDATE;
	}
	else{
		encashment_triggered = true;
		event = EVENT_ENCASHMENT;
	}
	xQueueSendFromISR(event_queue, &event, NULL);
}
*/
/*void inactivity_timer_callback(TimerHandle_t xTimer)
{
	
    
    ESP_LOGW(TAG, "No activity detected for 3 minutes. Resetting device...");
    esp_restart();
}
*/

void clear_register_state()
{
    nvs_handle_t my_handle;
    if (nvs_open("storage", NVS_READWRITE, &my_handle) == ESP_OK) {
        nvs_erase_key(my_handle, "registered");
        nvs_commit(my_handle);
        nvs_close(my_handle);
    }
}


bool load_register_state()
{
    nvs_handle_t my_handle;
    uint8_t value = 0;
    if (nvs_open("storage", NVS_READWRITE, &my_handle) == ESP_OK) {
        nvs_get_u8(my_handle, "registered", &value);
        nvs_close(my_handle);
    }
    ESP_LOGI(TAG, "load_register_state() = %d", value);
    return (value == 1);
}

void save_register_state(bool state)
{
    nvs_handle_t my_handle;
    if (nvs_open("storage", NVS_READWRITE, &my_handle) == ESP_OK) {
        nvs_set_u8(my_handle, "registered", state ? 1 : 0);
        nvs_commit(my_handle);
        nvs_close(my_handle);
    }
    ESP_LOGI(TAG, "save_register_state(%d)", state ? 1 : 0);
}



bool save_imei_to_nvs(const char *imei_str)
{
    nvs_handle_t my_handle;
    esp_err_t err = nvs_open("storage", NVS_READWRITE, &my_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Error opening NVS for IMEI save: %s", esp_err_to_name(err));
        return false;
    }
    err = nvs_set_str(my_handle, "imei_key", imei_str);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Error setting IMEI in NVS: %s", esp_err_to_name(err));
        nvs_close(my_handle);
        return false;
    }
    err = nvs_commit(my_handle);
    nvs_close(my_handle);

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Error committing IMEI to NVS: %s", esp_err_to_name(err));
        return false;
    }
    ESP_LOGI(TAG, "IMEI saved to NVS: %s", imei_str);
    return true;
}

bool load_imei_from_nvs(char *imei_buf, size_t buf_size)
{
    nvs_handle_t my_handle;
    esp_err_t err = nvs_open("storage", NVS_READONLY, &my_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Error opening NVS for IMEI load: %s", esp_err_to_name(err));
        return false;
    }

    size_t required_size = 0;
    err = nvs_get_str(my_handle, "imei_key", NULL, &required_size);
    if (err == ESP_OK && required_size > 0) {
        if (required_size <= buf_size) {
            err = nvs_get_str(my_handle, "imei_key", imei_buf, &required_size);
            if (err == ESP_OK) {
                nvs_close(my_handle);
                ESP_LOGI(TAG, "Loaded IMEI from NVS: %s", imei_buf);
                return true;
            }
        } else {
            ESP_LOGE(TAG, "Buffer for IMEI is too small.");
        }
    } else {
        ESP_LOGI(TAG, "IMEI not found in NVS.");
    }

    nvs_close(my_handle);
    return false;
}


void load_or_fetch_imei()
{
    char stored_imei[IMEI_MAX_LEN] = {0};
    bool have_stored_imei = load_imei_from_nvs(stored_imei, sizeof(stored_imei));
    
    ESP_LOGI(TAG, "Stored IMEI in NVS: %s", have_stored_imei ? stored_imei : "None");

    bool imei_ok = sim800l_init() && sim800l_get_imei_to_variable();
    
    if (imei_ok) {
        ESP_LOGI(TAG, "Read IMEI from SIM800L: %s", imei);
        strncpy(global_imei, imei, IMEI_MAX_LEN);
        
        if (!have_stored_imei || strcmp(stored_imei, imei) != 0) {
            ESP_LOGI(TAG, "New IMEI detected, saving to NVS...");
            save_imei_to_nvs(imei);
        }
    } else {
        ESP_LOGW(TAG, "Failed to read IMEI from SIM800L, using stored IMEI...");
        if (have_stored_imei) {
            strncpy(global_imei, stored_imei, IMEI_MAX_LEN);
        } else {
            ESP_LOGE(TAG, "No valid IMEI available, registration might be required.");
        }
    }
}

void check_registration()
{
    bool registered = load_register_state();
    
    load_or_fetch_imei();
    
    if (strlen(global_imei) == 0) {
        ESP_LOGE(TAG, "No valid IMEI available, enforcing registration.");
        registered = false;
    }


    char stored_imei[IMEI_MAX_LEN] = {0};
    bool have_stored_imei = load_imei_from_nvs(stored_imei, sizeof(stored_imei));
    if (registered && have_stored_imei && strcmp(stored_imei, global_imei) != 0) {
        ESP_LOGW(TAG, "IMEI changed! Resetting registration.");
        save_register_state(false);
        registered = false;
    }


    if (!registered) {
        lcd_set_menu_state(MENU_INIT);
        vTaskDelay(pdMS_TO_TICKS(15000));

        lcd_set_menu_state(MENU_REGISTER);
        vTaskDelay(pdMS_TO_TICKS(15000));

        save_register_state(true);
        save_imei_to_nvs(global_imei);
        lcd_set_menu_state(MENU_IDLE);
    } else {
        ESP_LOGI(TAG, "Device already registered.");
        lcd_set_menu_state(MENU_IDLE);
    }
}



static void water_system_task(void *arg) { 
	esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }
    //check_registration();
	
    water_event_t event;
    const TickType_t poll_delay = pdMS_TO_TICKS(200); 
      
    while (1) {
		if (terminate_water_system_task) {
            ESP_LOGI("Water_task", "Shutting down...");
            water_system_task_handle = NULL;
            vTaskDelete(NULL);
        }
        if (xQueueReceive(event_queue, &event, poll_delay) == pdTRUE) {
            switch (event) {
				case EVENT_REGISTER_FIRST:
				     //clear_register_state();
					break; 

                case EVENT_START_PUMP:
                	if(xSemaphoreTake(money_mutex, pdMS_TO_TICKS(1000)) == pdTRUE){

                    if (ozon_blocking) {
				        ESP_LOGW(TAG, "Ignoring START_PUMP event: Ozonation is active.");
				        xSemaphoreGive(money_mutex);
				        break;
				    }
                    sessionEnded = false;
                    if (total_cash <= 0){
                        ESP_LOGI(TAG, "Cannot start pump: no cash");
                        lcd_set_menu_state(MENU_IDLE);
                    } else {
                        pump_running = true;
                        gpio_set_level(PUMP_PIN, 1);
                        gpio_set_level(ENABLE_PIN, 1);
                        ozon_allowed = false;
                        //vTaskDelay(pdMS_TO_TICKS(200));
                        lcd_set_menu_state(MENU_RUNNING);
                        
                        ESP_LOGI(TAG, "Pump started: sold=%.2f L, remain=%.2f L", 
                                 sold_litres, remaining_liters);
                        }
                    	xSemaphoreGive(money_mutex);
                    }
                    break;
                    
                case EVENT_BILL_INSERTED:
                    ESP_LOGI(TAG, "💵 Bill inserted event received. Updating total cash...");
                    update_total_cash();

                    if (total_cash > 0) {
                        if (!pump_running) {
                           lcd_set_menu_state(MENU_PAYMENT);
                        }
                    }
                 break;
                 /*case EVENT_BILL_INSERTED:
				    if (total_cash > 0 || new_total > 0 || delta_pulse_count > 0) {
				        lcd_set_menu_state(MENU_PAYMENT);
				        ESP_LOGI(TAG, "💵 Bill inserted — switching to MENU_PAYMENT");
				    }
				 break;*/

				case EVENT_ENCASHMENT:
				    if (encashment_triggered) {
				        encashment_confirm_counter++;
				        if (encashment_confirm_counter < 2) {
				            ESP_LOGW(TAG, "⚠ Encashment requested (%d/2). Press again to confirm.", encashment_confirm_counter);
				            break;
				        }
				        encashment_confirm_counter = 0;
				        encashment_triggered = false;
				
				        ESP_LOGI(TAG, "✅ Performing encashment...");
				        lcd_set_menu_state(MENU_INCASHMENT);
				        send_encashments_message_once();
				
				        /*total_cash = 0;
				        new_total = 0;
				        sold_litres = 0.0f;
				        remaining_liters = 0.0f;*/
				
				
				        vTaskDelay(pdMS_TO_TICKS(20000));
				        /*if (reset_sum_totalcash() == ESP_OK) {
				            ESP_LOGI(TAG, "sum_totalcash successfully reset.");
				        } else {
				            ESP_LOGE(TAG, "Failed to reset sum_totalcash!");
				        }*/
				        lcd_set_menu_state(MENU_IDLE);
				    }
				    break;
				    
                case EVENT_OTA_UPDATE:
                	ESP_LOGI(TAG, "Starting OTA update...");
    				start_ota_update();  
    				encashment_press_count = 0;  
    				break;
                
                /*case EVENT_INHIBIT:
                	if(gpio_get_level(ENABLE_PIN) == 0){
						lcd_set_menu_state(MENU_IDLE);
					}
					else{
						lcd_set_menu_state(MENU_INHIBIT);
					}
				break;*/
				
				case EVENT_RESET_ATM:
				{
				    perform_soft_reset();
				
				    ESP_LOGI(TAG, "✅ Soft reset complete. Device continues running.");
				}
				break;

					
                	

                case EVENT_STOP_PUMP:
                	if(xSemaphoreTake(money_mutex, pdMS_TO_TICKS(1000)) == pdTRUE){
						ozon_button_push = false;
						pump_running = false;
						ozon_allowed = true;
						gpio_set_level(PUMP_PIN, 0);
						if(is_acceptor_inhibited_by_low_liters) {
							send_command(0x3E);
							is_acceptor_inhibited_by_low_liters = true;
						}
						gpio_set_level(ENABLE_PIN, 1);
						if (remaining_liters > 0.0f) {
							lcd_set_menu_state(MENU_PAYMENT);
							start_inactivity_display_timer();
						} else {
							lcd_set_menu_state(MENU_IDLE);
						}
						ESP_LOGI(TAG, "Pump stopped");
						xSemaphoreGive(money_mutex);
                	}
                    break;
                case EVENT_OZON_START:
                    if (xSemaphoreTake(money_mutex, pdMS_TO_TICKS(1000)) == pdTRUE) {
						if ( (ozon_allowed && total_cash > 0 && !ozon_active) || 
                             (current_menu_state == MENU_PAYMENT && !pump_running && !ozon_active)) 
                        {
                        /*if (ozon_allowed && total_cash > 0 && !ozon_active) {*/
                            if (ozon_timer != NULL) {
                                ozon_time_remaining = 10;
                                if (xTimerIsTimerActive(ozon_timer)) {
                                    xTimerReset(ozon_timer, 0);
                                } else {
                                    xTimerStart(ozon_timer, 0);
                                }
                            }
                            if(inactivity_timer){
                               xTimerReset(inactivity_timer, 0);
                            }

                            ozon_allowed = false;
                            ozon_active = true;
                            ozon_blocking = true;
                            previous_menu_state = current_menu_state;

                            gpio_set_level(OZON_PIN, 1);
                            lcd_set_menu_state(MENU_OZON);
                            lcd_display_message_ozon();
                            ESP_LOGI(TAG, "Ozon started");

                        } else {
                            ESP_LOGI(TAG, "Ozon already active or not allowed");
                        }
                        xSemaphoreGive(money_mutex);

                    } else {
                        ESP_LOGE(TAG, "Failed to take money_mutex for OZON_START");
                    }
                    break;
                /*case EVENT_OZON_START:
                	if (ozon_allowed && total_cash > 0 && !ozon_active) {
                		if (ozon_timer != NULL) {
                			ozon_time_remaining = 10;
                			if (xTimerIsTimerActive(ozon_timer)) {
                				xTimerReset(ozon_timer, 0);
                			} else {
                				xTimerStart(ozon_timer, 0);
                			}
                			}
                            if(inactivity_timer){
                               xTimerReset(inactivity_timer, 0);
                             }

                				ozon_allowed = false;
                				ozon_active = true;
                				ozon_blocking = true;
                				previous_menu_state = current_menu_state;

                				gpio_set_level(OZON_PIN, 1);
                				lcd_set_menu_state(MENU_OZON);
                				lcd_display_message_ozon();
                				ESP_LOGI(TAG, "Ozon started");
                				} else {
                					ESP_LOGI(TAG, "Ozon already active or not allowed");
                				}
                				break;*/

                    /*case EVENT_OZON_START:
					    if (ozon_allowed && total_cash > 0 && !ozon_active) {
							if (ozon_timer != NULL) {
							    ozon_time_remaining = 10; 
							    if (xTimerIsTimerActive(ozon_timer)) {
							        xTimerReset(ozon_timer, 0);
							    } else {
							        xTimerStart(ozon_timer, 0);
							    }
							}

					        ozon_allowed = false;
					        ozon_active = true;
					        ozon_blocking = true;
					        previous_menu_state = current_menu_state;
					
					        gpio_set_level(OZON_PIN, 1); 
					        lcd_set_menu_state(MENU_OZON);
					        lcd_display_message_ozon();  
					
					        ESP_LOGI(TAG, "Ozon started");

					    } else {
					        ESP_LOGI(TAG, "Ozon already active or not allowed");
					    }
					    break;*/

                   /*case EVENT_OZON_START:
				    if (ozon_allowed && total_cash > 0 && !ozon_active) {
				        if (current_menu_state != MENU_OZON) {
				            ozon_allowed = false;
				            ozon_active = true;
				            //previous_menu_state = current_menu_state;
				
				            gpio_set_level(OZON_PIN, 1);
				            lcd_set_menu_state(MENU_OZON);
				            lcd_display_message_ozon();  // Старт OZON + таймер
				
				            ESP_LOGI(TAG, "Ozon started");
				        }
				    } else {
				        ESP_LOGI(TAG, "Ozon disabled or no cash");
				    }
				    break;*/

                 /*case EVENT_OZON_START:
				    if (ozon_allowed && total_cash > 0 && !ozon_active) {
				        if (current_menu_state != MENU_OZON) {
				            ozon_allowed = false;
				            ozon_active = true;
				            previous_menu_state = current_menu_state;
				            gpio_set_level(OZON_PIN, 1);
				            ESP_LOGI(TAG, "Ozon started");
				            //lcd_set_menu_state(MENU_OZON);
				            lcd_display_message_ozon();
				            vTaskDelay(pdMS_TO_TICKS(10000));
				            gpio_set_level(OZON_PIN, 0);
				            //lcd_display_message_ozon(); // ← заменяет vTaskDelay
				            ozon_active = false;
		            		lcd_set_menu_state(previous_menu_state);
				        }
				    } else {
				        ESP_LOGI(TAG, "Ozon disabled or no cash");
				    }
				    break;*/

                /*case EVENT_OZON_START:
                	
		    			if (ozon_allowed && total_cash > 0 && !ozon_active) {
		        		if (current_menu_state != MENU_OZON) { 
		           
		            
		            	ozon_allowed = false;
		            	ozon_active = true;
		            	previous_menu_state = current_menu_state;
		            	gpio_set_level(OZON_PIN, 1);
		            	ESP_LOGI(TAG, "Ozon started");
		            	lcd_set_menu_state(MENU_OZON); 
		            	vTaskDelay(pdMS_TO_TICKS(10000));
		            	gpio_set_level(OZON_PIN, 0);
		            	ozon_active = false;
		            	lcd_set_menu_state(previous_menu_state);
		        	}
		    		} else {
		        		ESP_LOGI(TAG, "Ozon disabled or no cash");
		    		}
		    	break;*/

                case EVENT_FLOW_PULSE:
                    break;
            }
            last_sent_event = -1;
        }
        

        if(xSemaphoreTake(money_mutex, pdMS_TO_TICKS(1000)) == pdTRUE){
			if (pump_running) {
				int current_count = 0;
				if (flow_pcnt_unit) {
					pcnt_unit_get_count(flow_pcnt_unit, &current_count);
				}
					int32_t delta = current_count - last_pulse_count;
					if (delta > 0) {
						double flow_increment = (double)delta / CALIBRATION_FACTOR;
						remaining_liters   -= flow_increment;
						dispensed_liters   += flow_increment;
						dispensed_liters_total += flow_increment;

						double cost_deducted = flow_increment * litres_price;
						spent_cash += cost_deducted;
						
						if(remaining_liters <= 1.0 && pump_running && !is_acceptor_inhibited_by_low_liters ){
							send_command(0x5E);
							is_acceptor_inhibited_by_low_liters = true;
						}

						int current_cash = deposit_cash - spent_cash;
						if (current_cash < 0) current_cash = 0;
						total_cash = current_cash;

						ESP_LOGI(TAG, "Flow: %.3f L used => Remaining=%.2f L", flow_increment, remaining_liters);

					}
					last_pulse_count = current_count;

			/*//lcd_set_menu_state(MENU_RUNNING);
            int current_count = 0;
            if (flow_pcnt_unit) {
                pcnt_unit_get_count(flow_pcnt_unit, &current_count);
            }

            int32_t delta = current_count - last_pulse_count;
            if (delta > 0) {
                volatile double flow_increment = (double)delta / CALIBRATION_FACTOR;

                remaining_liters -= flow_increment;
                dispensed_liters += flow_increment; 
                
                dispensed_liters_total += dispensed_liters;
                
                
                double cost_deducted = flow_increment * litres_price;
				spent_cash += cost_deducted;  
				//update_total_cash();
				
				int16_t current_cash = deposit_cash - spent_cash;  // Пересчитываем баланс
				if (current_cash < 0) current_cash = 0;
				
				total_cash = current_cash;  */

                
                /*float cost_deducted = flow_increment * litres_price;
				int current_cash = total_cash;  
				
				if (current_cash >= cost_deducted) {
				    current_cash -= cost_deducted;
				} else {
				    current_cash = 0;
				}
				
				total_cash = current_cash; */ 
				//vTaskDelay(pdMS_TO_TICKS(100));
		        /*float cost_deducted = flow_increment * litres_price;
		        if (total_cash >= cost_deducted) {
		            total_cash -= cost_deducted;
		        } else {
		            total_cash = 0;  
		        }*/
                if (remaining_liters <= 0.0f) {
                    remaining_liters = 0.0f;
                    gpio_set_level(PUMP_PIN, 0);
                    pump_running = false; 
                    vTaskDelay(pdMS_TO_TICKS(200));
                    lcd_show_zero_cash();
        			lcd_clear();
        			vTaskDelay(pdMS_TO_TICKS(100));
        			lcd_set_menu_state(MENU_FILL);
        			vTaskDelay(pdMS_TO_TICKS(3000));
        				
        			send_transaction_message_once();

        			/*lcd_set_menu_state(MENU_THANK);
        			vTaskDelay(pdMS_TO_TICKS(3000));*/
        			esp_task_wdt_reset();
        			water_event_t event = EVENT_RESET_ATM;
                    xQueueSend(event_queue, &event, 0);
                    vTaskDelay(pdMS_TO_TICKS(100)); 
                    lcd_clear();
                    vTaskDelay(pdMS_TO_TICKS(100)); 
        			lcd_set_menu_state(MENU_IDLE);
                    
                    
                    ESP_LOGI(TAG, "Pump auto-stopped: no remaining liters");
                } else {
                    lcd_set_menu_state(MENU_RUNNING);
                }

            }
			xSemaphoreGive(money_mutex);
    } else {
        ESP_LOGE(TAG, "Failed to take money_mutex for flow calculation");
    }


}

}
static void pcnt_init_for_flow_sensor(void)
{
    pcnt_unit_config_t unit_config = {
        .high_limit = PCNT_HIGH_LIMIT,
        .low_limit  = PCNT_LOW_LIMIT,
    };
    ESP_ERROR_CHECK(pcnt_new_unit(&unit_config, &flow_pcnt_unit));
    pcnt_glitch_filter_config_t filter_config = {
        .max_glitch_ns = 1000 
    };
    ESP_ERROR_CHECK(pcnt_unit_set_glitch_filter(flow_pcnt_unit, &filter_config));
    pcnt_chan_config_t chan_config = {
        .edge_gpio_num  = FLOW_SENSOR_PIN,
        .level_gpio_num = -1  
    };
    pcnt_channel_handle_t pcnt_channel = NULL;
    ESP_ERROR_CHECK(pcnt_new_channel(flow_pcnt_unit, &chan_config, &pcnt_channel));
    ESP_ERROR_CHECK(pcnt_channel_set_edge_action(
        pcnt_channel,
        PCNT_CHANNEL_EDGE_ACTION_INCREASE, 
        PCNT_CHANNEL_EDGE_ACTION_HOLD
    ));
    ESP_ERROR_CHECK(pcnt_channel_set_level_action(
        pcnt_channel,
        PCNT_CHANNEL_LEVEL_ACTION_KEEP, 
        PCNT_CHANNEL_LEVEL_ACTION_KEEP
    ));

    ESP_ERROR_CHECK(pcnt_unit_enable(flow_pcnt_unit));
    ESP_ERROR_CHECK(pcnt_unit_clear_count(flow_pcnt_unit));
    last_pulse_count = 0;
    ESP_ERROR_CHECK(pcnt_unit_start(flow_pcnt_unit));

    ESP_LOGI(TAG, "PCNT for flow sensor initialized");
}




void control_unit_init(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);
    load_calibration_factor();
	inactivity_timer = xTimerCreate("InactivityTimer",pdMS_TO_TICKS(INACTIVITY_TIMEOUT_MS), pdFALSE,  NULL,inactivity_timer_callback);
	start_button_timer = xTimerCreate("StartBtnTmr", pdMS_TO_TICKS(DEBOUNCE_PERIOD_MS), pdFALSE, (void *)START_BUTTON_PIN, button_timer_callback);
	stop_button_timer = xTimerCreate("StopBtnTmr", pdMS_TO_TICKS(DEBOUNCE_PERIOD_MS), pdFALSE, (void *) STOP_BUTTON_PIN, button_timer_callback);

	if(!start_button_timer || !stop_button_timer){
		ESP_LOGE(TAG, "Failed to create timers for interrupt");
	}

	money_mutex = xSemaphoreCreateMutex();
	if (!inactivity_timer) {
	    ESP_LOGE(TAG, "Failed to create inactivity timer");
	} else {
	    xTimerStart(inactivity_timer, 0);
	}
	payment_refresh_timer = xTimerCreate("PaymentRefreshTimer", pdMS_TO_TICKS(1000), pdTRUE, NULL, payment_refresh_callback);
	//idle_refresh_timer = xTimerCreate("IdleRefreshTimer", pdMS_TO_TICKS(3000), pdTRUE, NULL, idle_refresh_timer_callback);

    pcnt_init_for_flow_sensor();



    gpio_config_t pump_io_conf = {
        .pin_bit_mask = (1ULL << PUMP_PIN),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE
    };
    gpio_config(&pump_io_conf);
    gpio_set_level(PUMP_PIN, 0);

    gpio_config_t ozon_io_conf = {
        .pin_bit_mask = (1ULL << OZON_PIN),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE
    };
    gpio_config(&ozon_io_conf);
    gpio_set_level(OZON_PIN, 0);
    
    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << 18),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE
    };
    gpio_config(&io_conf);
    gpio_set_level(GPIO_NUM_18, 0);
    
    
    /*gpio_config_t pull_up_buttons_conf = {
        .pin_bit_mask = (1ULL << START_BUTTON_PIN) |
                        (1ULL << INCASHMENT_BUTTON_PIN) |
                        (1ULL << OZON_BUTTON_PIN),
        .mode         = GPIO_MODE_INPUT,
        .pull_up_en   = GPIO_PULLUP_ENABLE,      
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_NEGEDGE      // Прерывание по спаду (при нажатии: 1 -> 0)
    };
    gpio_config(&pull_up_buttons_conf);

    gpio_config_t pull_down_button_conf = {
        .pin_bit_mask = (1ULL << STOP_BUTTON_PIN),
        .mode         = GPIO_MODE_INPUT,
        .pull_up_en   = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,     
        .intr_type    = GPIO_INTR_POSEDGE      // Прерывание по фронту (при нажатии: 0 -> 1)
    };
    gpio_config(&pull_down_button_conf);*/
    
    gpio_config_t button_io_conf = {
        .pin_bit_mask = (1ULL << START_BUTTON_PIN) |
                        (1ULL << STOP_BUTTON_PIN)  |
                        (1ULL << INCASHMENT_BUTTON_PIN) |
                        (1ULL << OZON_BUTTON_PIN),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_NEGEDGE
    };
    gpio_config(&button_io_conf);

    gpio_install_isr_service(1);
    gpio_isr_handler_add(START_BUTTON_PIN, start_button_isr_handler, NULL);
    gpio_isr_handler_add(STOP_BUTTON_PIN,  stop_button_isr_handler,  NULL);
    gpio_isr_handler_add(OZON_BUTTON_PIN,  ozon_button_isr_handler,  NULL);
    gpio_isr_handler_add(INCASHMENT_BUTTON_PIN, encashment_button_isr_handler, NULL);
    gpio_isr_handler_add(FLOW_SENSOR_PIN, flow_sensor_isr_handler, NULL);

    event_queue = xQueueCreate(60, sizeof(water_event_t));
    if (event_queue == NULL) {
        ESP_LOGE(TAG, "Failed to create event queue");
        return;
    }

    xTaskCreate(water_system_task, "water_system_task", 16000, NULL, 15, &water_system_task_handle);
    xTaskCreate(final_warning_task, "final_warning_task", 6000, NULL, 4, &warning_task_handle);


    ESP_LOGI(TAG, "Control unit initialized");
}

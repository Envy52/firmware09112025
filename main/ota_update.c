#include "ota_update.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>
#include "mbedtls/md5.h"
#include "sim800l.h"
#include "esp_app_desc.h"
#include "lcd.h"

#define APP_VERSION "1.0.1"

static const char *TAG = "WIFI_OTA_UPDATE";

#define OTA_URL_BASE    "aquabox-dev.uz" //aquabox-dev.uz //aqua-vita.xyz
#define OTA_PORT        7000
#define OTA_PATH        "/f/d/"
#define OTA_KEY         "1e[WKX30B[bK"


extern char imei[16];

static void md5_hex(const char *src, char out[33])
{
    mbedtls_md5_context ctx;
    unsigned char       raw[16];
    mbedtls_md5_init(&ctx);
    mbedtls_md5_starts(&ctx);
    mbedtls_md5_update(&ctx, (const unsigned char*)src, strlen(src));
    mbedtls_md5_finish(&ctx, raw);
    mbedtls_md5_free(&ctx);
    for (int i = 0; i < 16; ++i) sprintf(out + i * 2, "%02x", raw[i]);
    out[32] = '\0';
}


static void ota_task(void *pvParameter)
{
    ESP_LOGI(TAG, "Запуск задачи OTA-обновления...");

    char md5in[64], md5hex[33], path_full[256];
    snprintf(md5in, sizeof(md5in), "%s%s", OTA_KEY, imei);
    md5_hex(md5in, md5hex);
    snprintf(path_full, sizeof(path_full), "%s?t=%.8s&i=%s", OTA_PATH, md5hex, imei);


    char ota_url[512];
    snprintf(ota_url, sizeof(ota_url), "http://%s:%d%s", OTA_URL_BASE, OTA_PORT, path_full);

    ESP_LOGI(TAG, "Сформированный URL для скачивания прошивки: %s", ota_url);


    esp_http_client_config_t http_config = {
        .url = ota_url,
        .timeout_ms = 15000,
        .keep_alive_enable = true,
    };

    esp_https_ota_config_t ota_config = {
        .http_config = &http_config,
    };

    esp_err_t ret = esp_https_ota(&ota_config);


    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "ОТА обновление успешно завершено! Перезагрузка...");
        //lcd_set_cursor(0, 0);
        lcd_display_string_clean(1, "Firmware Successful");
        esp_restart();
    } else {
        ESP_LOGE(TAG, "ОТА обновление не удалось, ошибка: %s", esp_err_to_name(ret));
    }

    ESP_LOGE(TAG, "Задача OTA завершена с ошибкой. Устройство не будет перезагружено.");
    vTaskDelete(NULL);
}

esp_err_t start_ota_update(void) {
    BaseType_t ret = xTaskCreate(&ota_task, "ota_task", 8192, NULL, 5, NULL);

    if (ret != pdPASS) {
        ESP_LOGE(TAG, "Не удалось создать задачу OTA");
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "Задача OTA успешно создана.");
    return ESP_OK;
}





//Обновления по SIM800L
/*
#include "ota_update.h"
#include "sim800l.h"
#include "mbedtls/md5.h"
#include "esp_ota_ops.h"
#include "driver/uart.h"
#include "esp_log.h"
#include <string.h>
#include <stdlib.h>
#include <limits.h>

#define TAG             "OTA_UPDATE"
#define OTA_URL_BASE    "aquabox-dev.uz"
#define OTA_PORT        7000
#define OTA_PATH        "/f/d/"
#define OTA_KEY         "1e[WKX30B[bK"
#define MAX_RETRIES     3
#define READ_BUFF_SIZE  2048


extern char imei[16];
bool send_at_command_true(const char *cmd, char *response, int resp_sz, int tout_ms, const char *expect);
void send_at_command(const char *command, char *response, int response_size, int timeout_ms, const char *expected_response);


static void md5_hex(const char *src, char out[33])
{
    mbedtls_md5_context ctx;
    unsigned char       raw[16];
    mbedtls_md5_init(&ctx);
    mbedtls_md5_starts(&ctx);
    mbedtls_md5_update(&ctx, (const unsigned char*)src, strlen(src));
    mbedtls_md5_finish(&ctx, raw);
    mbedtls_md5_free(&ctx);
    for (int i = 0; i < 16; ++i) sprintf(out + i * 2, "%02x", raw[i]);
    out[32] = '\0';
}

char* strcasestr(const char* haystack, const char* needle) {
    if (!*needle) return (char*)haystack;
    for (; *haystack; ++haystack) {
        if (toupper((unsigned char)*haystack) == toupper((unsigned char)*needle)) {
            const char* h, * n;
            for (h = haystack, n = needle; *h && *n; ++h, ++n) {
                if (toupper((unsigned char)*h) != toupper((unsigned char)*n)) break;
            }
            if (!*n) return (char*)haystack;
        }
    }
    return NULL;
}


static void ota_task(void *arg)
{
    char   resp[READ_BUFF_SIZE + 128];
    char   cmd[300];

    char md5in[64], md5hex[33], path_full[256], http_request[512];
    snprintf(md5in, sizeof(md5in), "%s%s", OTA_KEY, imei);
    md5_hex(md5in, md5hex);
    snprintf(path_full, sizeof(path_full), "%s?t=%.8s&i=%s", OTA_PATH, md5hex, imei);
    snprintf(http_request, sizeof(http_request),
             "GET %s HTTP/1.1\r\nHost: %s:%d\r\nConnection: close\r\n\r\n",
             path_full, OTA_URL_BASE, OTA_PORT);
    
    ESP_LOGI(TAG, "Prepared HTTP Request:\n%s", http_request);

    for (int tr = 1; tr <= MAX_RETRIES; ++tr) {
        ESP_LOGI(TAG, "OTA Attempt %d/%d", tr, MAX_RETRIES);

        snprintf(cmd, sizeof(cmd), "AT+CIPSTART=\"TCP\",\"%s\",%d", OTA_URL_BASE, OTA_PORT);
        if (!send_at_command_true(cmd, resp, sizeof(resp), 20000, "CONNECT OK")) {
            send_at_command("AT+CIPCLOSE", resp, sizeof(resp), 3000, "OK");
            if (tr < MAX_RETRIES) vTaskDelay(pdMS_TO_TICKS(5000));
            continue;
        }

        snprintf(cmd, sizeof(cmd), "AT+CIPSEND=%d", strlen(http_request));
        if (!send_at_command_true(cmd, resp, sizeof(resp), 5000, ">")) {
            send_at_command("AT+CIPCLOSE", resp, sizeof(resp), 3000, "OK");
            if (tr < MAX_RETRIES) vTaskDelay(pdMS_TO_TICKS(5000));
            continue;
        }
        
        uart_write_bytes(UART_PORT, http_request, strlen(http_request));
        
        uart_read_bytes(UART_PORT, (uint8_t*)resp, sizeof(resp)-1, pdMS_TO_TICKS(5000));
        ESP_LOGI(TAG, "Request sent. Listening for response stream...");

         3. Потоковое чтение и запись
        uint8_t read_buf[READ_BUFF_SIZE];
        esp_ota_handle_t h = 0;
        const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
        if (!part) { ESP_LOGE(TAG, "No OTA partition"); goto fail_attempt; }
        
        //Переменные для обработки заголовка ---
        size_t expected_size = SIZE_MAX;
        bool   http_ok = false;
        char   header_buf[1024];
        size_t header_len = 0;
        bool   header_parsed = false;
        size_t total_written = 0;

        while(1) {
            int read_len = uart_read_bytes(UART_PORT, read_buf, sizeof(read_buf), pdMS_TO_TICKS(10000));
            
            if (read_len > 0) {
                //логика парсинга заголовка ---
                if (!header_parsed) {
                    if (header_len + read_len > sizeof(header_buf) -1) { // -1 для null-терминатора
                        ESP_LOGE(TAG, "Header too large, aborting.");
                        //goto fail_attempt;
                    }
                    memcpy(header_buf + header_len, read_buf, read_len);
                    header_len += read_len;
                    header_buf[header_len] = '\0'; // Всегда держим как строку

                    char *separator = strstr(header_buf, "\r\n\r\n");
                    if (!separator) continue; // Еще не весь заголовок, читаем дальше

                    header_parsed = true;
                    size_t header_bytes = separator + 4 - header_buf;

                    if (strncmp(header_buf, "HTTP/1.1 200", 12) == 0 || strncmp(header_buf, "HTTP/1.0 200", 12) == 0) {
                        http_ok = true;
                    }
                    
                    char *cl = strcasestr(header_buf, "Content-Length:");
                    if (cl) {
                        expected_size = strtoul(cl + strlen("Content-Length:"), NULL, 10);
                        ESP_LOGI(TAG, "Content-Length: %zu bytes", expected_size);
                    } else {
                        ESP_LOGW(TAG, "Content-Length not present");
                    }

                    if (!http_ok) {
                        ESP_LOGE(TAG, "HTTP error, code is not 200. Aborting.");
                        //goto fail_attempt;
                    }
                    
                    if (esp_ota_begin(part, OTA_SIZE_UNKNOWN, &h) != ESP_OK) {
                        ESP_LOGE(TAG, "esp_ota_begin failed");
                        goto fail_attempt;
                    }

                    size_t first_body_chunk = header_len - header_bytes;
                    if (first_body_chunk > 0) {
                        if (esp_ota_write(h, separator + 4, first_body_chunk) != ESP_OK) {
                            ESP_LOGE(TAG, "esp_ota_write failed (first chunk)");
                            goto fail_attempt_ota;
                        }
                        total_written += first_body_chunk;
                        ESP_LOGI(TAG, "Written first %d bytes.", total_written);
                    }
                    continue; // Заголовок обработан, переходим к следующему чтению
                }

                // Заголовки уже обработаны, просто пишем все данные
                char* closed_ptr = strstr((char*)read_buf, "CLOSED");
                if (closed_ptr) {
                    int data_before_closed = closed_ptr - (char*)read_buf;
                    if(data_before_closed > 0) {
                        if (esp_ota_write(h, (const void*)read_buf, data_before_closed) != ESP_OK) goto fail_attempt_ota;
                        total_written += data_before_closed;
                    }
                    ESP_LOGI(TAG, "Download finished. Total written: %d bytes.", total_written);
                    goto ota_success;
                } else {
                    if (esp_ota_write(h, (const void*)read_buf, read_len) != ESP_OK) goto fail_attempt_ota;
                    total_written += read_len;
                }
            } else {
                ESP_LOGW(TAG, "Read timeout. Assuming download is complete.");
                goto ota_success;
            }
        }

    ota_success:
        if (h == 0) { ESP_LOGE(TAG, "Never received HTTP body (header not found?)."); goto fail_attempt; }
        
        // Проверка размера ---
        if (expected_size != SIZE_MAX && total_written != expected_size) {
            ESP_LOGE(TAG, "Size mismatch: written %d, expected %zu. Aborting.", total_written, expected_size);
            goto fail_attempt_ota;
        }

        if (esp_ota_end(h) != ESP_OK) { ESP_LOGE(TAG, "esp_ota_end failed"); goto fail_attempt; }
        if (esp_ota_set_boot_partition(part) != ESP_OK) { ESP_LOGE(TAG, "esp_ota_set_boot_partition failed"); goto fail_attempt; }

        ESP_LOGI(TAG, "OTA OK – REBOOTING NOW!");
        esp_restart();

    fail_attempt_ota:
        esp_ota_end(h);
    fail_attempt:
        send_at_command("AT+CIPCLOSE", resp, sizeof(resp), 5000, "OK");
        esp_restart();
    }

    ESP_LOGE(TAG, "OTA failed after all retries.");
    send_at_command("AT+CIPSHUT", resp, sizeof(resp), 5000, "OK");
    vTaskDelete(NULL);
}


void start_ota_update(void)
{
    xTaskCreatePinnedToCore(ota_task, "ota_hybrid_task", 16 * 1024, NULL, configMAX_PRIORITIES - 1, NULL, 1);
}
*/






/*****************************************************************************
 *  OTA-update over SIM800L (MANUAL TCP STREAMING - FINAL HYBRID)
 *  Combines the working request method with the memory-efficient streaming.
 *****************************************************************************/
/*#include "ota_update.h"
=======
>>>>>>> 1d8a59ab27e0b324ea82a656ebf7fe76a1afe5b1
#include "sim800l.h"
#include "mbedtls/md5.h"
#include "esp_ota_ops.h"
#include "driver/uart.h"
#include "esp_log.h"
#include <string.h>
#include <stdlib.h>
#include <limits.h> // для SIZE_MAX

#define TAG             "OTA_UPDATE"
#define OTA_URL_BASE    "185.196.213.234"
#define OTA_PORT        7000
#define OTA_PATH        "/f/d/"
#define OTA_KEY         "1e[WKX30B[bK"
#define MAX_RETRIES     3
#define READ_BUFF_SIZE  1024

<<<<<<< HEAD
 Внешние данные и функции 
=======

>>>>>>> 1d8a59ab27e0b324ea82a656ebf7fe76a1afe5b1
extern char imei[16];
bool send_at_command_true(const char *cmd, char *response, int resp_sz, int tout_ms, const char *expect);
void send_at_command(const char *command, char *response, int response_size, int timeout_ms, const char *expected_response);


static void md5_hex(const char *src, char out[33])
{
    mbedtls_md5_context ctx;
    unsigned char       raw[16];
    mbedtls_md5_init(&ctx);
    mbedtls_md5_starts(&ctx);
    mbedtls_md5_update(&ctx, (const unsigned char*)src, strlen(src));
    mbedtls_md5_finish(&ctx, raw);
    mbedtls_md5_free(&ctx);
    for (int i = 0; i < 16; ++i) sprintf(out + i * 2, "%02x", raw[i]);
    out[32] = '\0';
}

char* strcasestr(const char* haystack, const char* needle) {
    if (!*needle) return (char*)haystack;
    for (; *haystack; ++haystack) {
        if (toupper((unsigned char)*haystack) == toupper((unsigned char)*needle)) {
            const char* h, * n;
            for (h = haystack, n = needle; *h && *n; ++h, ++n) {
                if (toupper((unsigned char)*h) != toupper((unsigned char)*n)) break;
            }
            if (!*n) return (char*)haystack;
        }
    }
    return NULL;
}


<<<<<<< HEAD
---------------------------------------------------------------------------
=======
>>>>>>> 1d8a59ab27e0b324ea82a656ebf7fe76a1afe5b1
static void ota_task(void *arg)
{
    char   resp[READ_BUFF_SIZE + 128];
    char   cmd[300];

    char md5in[64], md5hex[33], path_full[256], http_request[512];
    snprintf(md5in, sizeof(md5in), "%s%s", OTA_KEY, imei);
    md5_hex(md5in, md5hex);
    snprintf(path_full, sizeof(path_full), "%s?t=%.8s&i=%s", OTA_PATH, md5hex, imei);
    snprintf(http_request, sizeof(http_request),
             "GET %s HTTP/1.1\r\nHost: %s:%d\r\nConnection: close\r\n\r\n",
             path_full, OTA_URL_BASE, OTA_PORT);
    
    ESP_LOGI(TAG, "Prepared HTTP Request:\n%s", http_request);

    for (int tr = 1; tr <= MAX_RETRIES; ++tr) {
        ESP_LOGI(TAG, "OTA Attempt %d/%d", tr, MAX_RETRIES);

        snprintf(cmd, sizeof(cmd), "AT+CIPSTART=\"TCP\",\"%s\",%d", OTA_URL_BASE, OTA_PORT);
        if (!send_at_command_true(cmd, resp, sizeof(resp), 20000, "CONNECT OK")) {
            send_at_command("AT+CIPCLOSE", resp, sizeof(resp), 3000, "OK");
            if (tr < MAX_RETRIES) vTaskDelay(pdMS_TO_TICKS(5000));
            continue;
        }

        snprintf(cmd, sizeof(cmd), "AT+CIPSEND=%d", strlen(http_request));
        if (!send_at_command_true(cmd, resp, sizeof(resp), 5000, ">")) {
            send_at_command("AT+CIPCLOSE", resp, sizeof(resp), 3000, "OK");
            if (tr < MAX_RETRIES) vTaskDelay(pdMS_TO_TICKS(5000));
            continue;
        }
        
        uart_write_bytes(UART_PORT, http_request, strlen(http_request));
        
        uart_read_bytes(UART_PORT, (uint8_t*)resp, sizeof(resp)-1, pdMS_TO_TICKS(5000));
        ESP_LOGI(TAG, "Request sent. Listening for response stream...");

         3. Потоковое чтение и запись 
        uint8_t read_buf[READ_BUFF_SIZE];
        esp_ota_handle_t h = 0;
        const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
        if (!part) { ESP_LOGE(TAG, "No OTA partition"); goto fail_attempt; }
        
        //Переменные для обработки заголовка ---
        size_t expected_size = SIZE_MAX;
        bool   http_ok = false;
        char   header_buf[1024];
        size_t header_len = 0;
        bool   header_parsed = false;
        size_t total_written = 0;

        while(1) {
            int read_len = uart_read_bytes(UART_PORT, read_buf, sizeof(read_buf), pdMS_TO_TICKS(10000));
            
            if (read_len > 0) {
                //логика парсинга заголовка ---
                if (!header_parsed) {
                    if (header_len + read_len > sizeof(header_buf) -1) { // -1 для null-терминатора
                        ESP_LOGE(TAG, "Header too large, aborting.");
                        goto fail_attempt;
                    }
                    memcpy(header_buf + header_len, read_buf, read_len);
                    header_len += read_len;
                    header_buf[header_len] = '\0'; // Всегда держим как строку

                    char *separator = strstr(header_buf, "\r\n\r\n");
                    if (!separator) continue; // Еще не весь заголовок, читаем дальше

                    header_parsed = true;
                    size_t header_bytes = separator + 4 - header_buf;

                    if (strncmp(header_buf, "HTTP/1.1 200", 12) == 0 || strncmp(header_buf, "HTTP/1.0 200", 12) == 0) {
                        http_ok = true;
                    }
                    
                    char *cl = strcasestr(header_buf, "Content-Length:");
                    if (cl) {
                        expected_size = strtoul(cl + strlen("Content-Length:"), NULL, 10);
                        ESP_LOGI(TAG, "Content-Length: %zu bytes", expected_size);
                    } else {
                        ESP_LOGW(TAG, "Content-Length not present");
                    }

                    if (!http_ok) {
                        ESP_LOGE(TAG, "HTTP error, code is not 200. Aborting.");
                        goto fail_attempt;
                    }
                    
                    if (esp_ota_begin(part, OTA_SIZE_UNKNOWN, &h) != ESP_OK) {
                        ESP_LOGE(TAG, "esp_ota_begin failed");
                        goto fail_attempt;
                    }

                    size_t first_body_chunk = header_len - header_bytes;
                    if (first_body_chunk > 0) {
                        if (esp_ota_write(h, separator + 4, first_body_chunk) != ESP_OK) {
                            ESP_LOGE(TAG, "esp_ota_write failed (first chunk)");
                            goto fail_attempt_ota;
                        }
                        total_written += first_body_chunk;
                        ESP_LOGI(TAG, "Written first %d bytes.", total_written);
                    }
                    continue; // Заголовок обработан, переходим к следующему чтению
                }

                // Заголовки уже обработаны, просто пишем все данные
                char* closed_ptr = strstr((char*)read_buf, "CLOSED");
                if (closed_ptr) {
                    int data_before_closed = closed_ptr - (char*)read_buf;
                    if(data_before_closed > 0) {
                        if (esp_ota_write(h, (const void*)read_buf, data_before_closed) != ESP_OK) goto fail_attempt_ota;
                        total_written += data_before_closed;
                    }
                    ESP_LOGI(TAG, "Download finished. Total written: %d bytes.", total_written);
                    goto ota_success;
                } else {
                    if (esp_ota_write(h, (const void*)read_buf, read_len) != ESP_OK) goto fail_attempt_ota;
                    total_written += read_len;
                }
            } else {
                ESP_LOGW(TAG, "Read timeout. Assuming download is complete.");
                goto ota_success;
            }
        }

    ota_success:
        if (h == 0) { ESP_LOGE(TAG, "Never received HTTP body (header not found?)."); goto fail_attempt; }
        
        // Проверка размера ---
        if (expected_size != SIZE_MAX && total_written != expected_size) {
            ESP_LOGE(TAG, "Size mismatch: written %d, expected %zu. Aborting.", total_written, expected_size);
            goto fail_attempt_ota;
        }

        if (esp_ota_end(h) != ESP_OK) { ESP_LOGE(TAG, "esp_ota_end failed"); goto fail_attempt; }
        if (esp_ota_set_boot_partition(part) != ESP_OK) { ESP_LOGE(TAG, "esp_ota_set_boot_partition failed"); goto fail_attempt; }

        ESP_LOGI(TAG, "OTA OK – REBOOTING NOW!");
        esp_restart();

    fail_attempt_ota:
        esp_ota_end(h);
    fail_attempt:
        send_at_command("AT+CIPCLOSE", resp, sizeof(resp), 5000, "OK");
    }

    ESP_LOGE(TAG, "OTA failed after all retries.");
    send_at_command("AT+CIPSHUT", resp, sizeof(resp), 5000, "OK");
    vTaskDelete(NULL);
}


void start_ota_update(void)
{
    xTaskCreatePinnedToCore(ota_task, "ota_hybrid_task", 16 * 1024, NULL, configMAX_PRIORITIES - 1, NULL, 1);
}
*/


/*****************************************************************************
 *  OTA-update over SIM800L (MANUAL TCP STREAMING - FINAL HYBRID)
 *  Combines the working request method with the memory-efficient streaming.
 *****************************************************************************/
// #include "ota_update.h"
// #include "sim800l.h"
// #include "mbedtls/md5.h"
// #include "esp_ota_ops.h"
// #include "driver/uart.h"
// #include "esp_log.h"
// #include <string.h>
// #include <stdlib.h>

// #define TAG             "OTA_HYBRID"
// #define OTA_URL_BASE    "185.196.213.234"
// #define OTA_PORT        7000
// #define OTA_PATH        "/f/d/"
// #define OTA_KEY         "1e[WKX30B[bK"
// #define MAX_RETRIES     3
// #define READ_BUFF_SIZE  1024

// /* Внешние данные и функции */
// extern char imei[16];
// bool send_at_command_true(const char *cmd, char *response, int resp_sz, int tout_ms, const char *expect);
// void send_at_command(const char *command, char *response, int response_size, int timeout_ms, const char *expected_response);


// static void md5_hex(const char *src, char out[33])
// {
//     mbedtls_md5_context ctx;
//     unsigned char       raw[16];
//     mbedtls_md5_init(&ctx);
//     mbedtls_md5_starts(&ctx);
//     mbedtls_md5_update(&ctx, (const unsigned char*)src, strlen(src));
//     mbedtls_md5_finish(&ctx, raw);
//     mbedtls_md5_free(&ctx);
//     for (int i = 0; i < 16; ++i) sprintf(out + i * 2, "%02x", raw[i]);
//     out[32] = '\0';
// }


// /*---------------------------------------------------------------------------*/
// static void ota_task(void *arg)
// {
//     char   resp[READ_BUFF_SIZE + 128];
//     char   cmd[300];

//     char md5in[64], md5hex[33], path_full[256], http_request[512];
//     snprintf(md5in, sizeof(md5in), "%s%s", OTA_KEY, imei);
//     md5_hex(md5in, md5hex);
//     snprintf(path_full, sizeof(path_full), "%s?t=%.8s&i=%s", OTA_PATH, md5hex, imei);
//     snprintf(http_request, sizeof(http_request),
//              "GET %s HTTP/1.1\r\nHost: %s:%d\r\nConnection: close\r\n\r\n",
//              path_full, OTA_URL_BASE, OTA_PORT);
    
//     ESP_LOGI(TAG, "Prepared HTTP Request:\n%s", http_request);

//     for (int tr = 1; tr <= MAX_RETRIES; ++tr) {
//         ESP_LOGI(TAG, "OTA Attempt %d/%d", tr, MAX_RETRIES);

//         snprintf(cmd, sizeof(cmd), "AT+CIPSTART=\"TCP\",\"%s\",%d", OTA_URL_BASE, OTA_PORT);
//         if (!send_at_command_true(cmd, resp, sizeof(resp), 20000, "CONNECT OK")) {
//             send_at_command("AT+CIPCLOSE", resp, sizeof(resp), 3000, "OK");
//             if (tr < MAX_RETRIES) vTaskDelay(pdMS_TO_TICKS(5000));
//             continue;
//         }

//         snprintf(cmd, sizeof(cmd), "AT+CIPSEND=%d", strlen(http_request));
//         if (!send_at_command_true(cmd, resp, sizeof(resp), 5000, ">")) {
//             send_at_command("AT+CIPCLOSE", resp, sizeof(resp), 3000, "OK");
//             if (tr < MAX_RETRIES) vTaskDelay(pdMS_TO_TICKS(5000));
//             continue;
//         }
        
//         uart_write_bytes(UART_PORT, http_request, strlen(http_request));
        
//         // Эта часть важна: мы должны вычитать "SEND OK" и возможное начало ответа
//         int pre_read_len = uart_read_bytes(UART_PORT, (uint8_t*)resp, sizeof(resp)-1, pdMS_TO_TICKS(5000));
//         ESP_LOGI(TAG, "Request sent. Listening for response stream...");

//         /* 3. Потоковое чтение и запись */
//         uint8_t read_buf[READ_BUFF_SIZE];
//         bool header_parsed = false;
//         esp_ota_handle_t h = 0;
//         const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
//         if (!part) { ESP_LOGE(TAG, "No OTA partition"); goto fail_attempt; }
        
//         size_t total_written = 0;
        
//         // Сначала обрабатываем то, что уже прочитали вместе с SEND OK
//         if (pre_read_len > 0) {
//             char *body_start_ptr = strstr(resp, "\r\n\r\n");
//             if (body_start_ptr) {
//                 ESP_LOGI(TAG, "HTTP header separator found in pre-read buffer.");
//                 header_parsed = true;
//                 if (esp_ota_begin(part, OTA_SIZE_UNKNOWN, &h) != ESP_OK) goto fail_attempt;
//                 size_t body_chunk_len = pre_read_len - ((body_start_ptr + 4) - resp);
//                 if (body_chunk_len > 0) {
//                     if (esp_ota_write(h, (const void*)(body_start_ptr + 4), body_chunk_len) != ESP_OK) goto fail_attempt_ota;
//                     total_written += body_chunk_len;
//                     ESP_LOGI(TAG, "Written first %d bytes.", total_written);
//                 }
//             }
//         }

//         while(1) {
//             int read_len = uart_read_bytes(UART_PORT, read_buf, sizeof(read_buf), pdMS_TO_TICKS(10000));
//             if (read_len > 0) {
//                 if (!header_parsed) {
//                     char *body_start_ptr = strstr((char*)read_buf, "\r\n\r\n");
//                     if (body_start_ptr) {
//                         ESP_LOGI(TAG, "HTTP header separator found.");
//                         header_parsed = true;
//                         if (esp_ota_begin(part, OTA_SIZE_UNKNOWN, &h) != ESP_OK) goto fail_attempt;
//                         size_t body_chunk_len = read_len - ((body_start_ptr + 4) - (char*)read_buf);
//                         if (body_chunk_len > 0) {
//                             if (esp_ota_write(h, (const void*)(body_start_ptr + 4), body_chunk_len) != ESP_OK) goto fail_attempt_ota;
//                              total_written += body_chunk_len;
//                              ESP_LOGI(TAG, "Written first %d bytes.", total_written);
//                         }
//                     }
//                 } else {
//                     if (memmem(read_buf, read_len, "CLOSED", 6)) {
//                         char* closed_ptr = strstr((char*)read_buf, "CLOSED");
//                         int data_before_closed = closed_ptr - (char*)read_buf;
//                         if(data_before_closed > 0) {
//                             if (esp_ota_write(h, (const void*)read_buf, data_before_closed) != ESP_OK) goto fail_attempt_ota;
//                             total_written += data_before_closed;
//                         }
//                         ESP_LOGI(TAG, "Download finished. Total written: %d bytes.", total_written);
//                         break; 
//                     } else {
//                         if (esp_ota_write(h, (const void*)read_buf, read_len) != ESP_OK) goto fail_attempt_ota;
//                         total_written += read_len;
//                     }
//                 }
//             } else {
//                 ESP_LOGW(TAG, "Read timeout. Assuming download is complete.");
//                 break;
//             }
//         }

//         if (h == 0) { ESP_LOGE(TAG, "Never received HTTP body (header not found?)."); goto fail_attempt; }
//         if (esp_ota_end(h) != ESP_OK) { ESP_LOGE(TAG, "esp_ota_end failed"); goto fail_attempt; }
//         if (esp_ota_set_boot_partition(part) != ESP_OK) { ESP_LOGE(TAG, "esp_ota_set_boot_partition failed"); goto fail_attempt; }

//         ESP_LOGI(TAG, "OTA OK – REBOOTING NOW!");
//         esp_restart();

//     fail_attempt_ota:
//         esp_ota_end(h);
//     fail_attempt:
//         send_at_command("AT+CIPCLOSE", resp, sizeof(resp), 5000, "OK");
//     }

//     ESP_LOGE(TAG, "OTA failed after all retries.");
//     send_at_command("AT+CIPSHUT", resp, sizeof(resp), 5000, "OK");
//     vTaskDelete(NULL);
// }

// void start_ota_update(void)
// {
//     xTaskCreatePinnedToCore(ota_task, "ota_manual_task", 16 * 1024, NULL, configMAX_PRIORITIES - 1, NULL, 1);
// }


 ///рабочий код
 
 
/*#include "ota_update.h"
#include "sim800l.h"
#include "mbedtls/md5.h"
#include "esp_ota_ops.h"
#include "driver/uart.h"
#include "esp_log.h"
#include <string.h>
#include <stdlib.h>

#define TAG             "OTA_MANUAL_HTTP"
#define OTA_URL_BASE    "185.196.213.234" 
#define OTA_PORT        7000
#define OTA_PATH        "/f/d/"
#define OTA_KEY         "1e[WKX30B[bK"
#define MAX_RETRIES     3

 Внешние данные и функции 
extern char  imei[16];
bool send_at_command_true(const char *cmd, char *response, int resp_sz, int tout_ms, const char *expect);
void send_at_command(const char *command, char *response, int response_size, int timeout_ms, const char *expected_response);

---------------------------------------------------------------------------
static void md5_hex(const char *src, char out[33])
{
    mbedtls_md5_context ctx;
    unsigned char       raw[16];
    mbedtls_md5_init(&ctx);
    mbedtls_md5_starts(&ctx);
    mbedtls_md5_update(&ctx, (const unsigned char*)src, strlen(src));
    mbedtls_md5_finish(&ctx, raw);
    mbedtls_md5_free(&ctx);
    for (int i = 0; i < 16; ++i) sprintf(out + i * 2, "%02x", raw[i]);
    out[32] = '\0';
}

---------------------------------------------------------------------------
static void ota_task(void *arg)
{
    char   resp[600];
    char   cmd [300];

     1. Дублирующее закрытие TCP-соединения 
    ESP_LOGI(TAG, "Closing any previous TCP connection...");
    send_at_command("AT+CIPCLOSE", resp, sizeof(resp), 5000, "OK");
    vTaskDelay(pdMS_TO_TICKS(1000));

     2. Формируем URL и HTTP-запрос 
    char md5in[64], md5hex[33], path_full[256], http_request[512];
    snprintf(md5in, sizeof(md5in), "%s%s", OTA_KEY, imei);
    md5_hex(md5in, md5hex);
    snprintf(path_full, sizeof(path_full), "%s?t=%.8s&i=%s", OTA_PATH, md5hex, imei);
    snprintf(http_request, sizeof(http_request),
             "GET %s HTTP/1.1\r\nHost: %s:%d\r\nConnection: close\r\n\r\n",
             path_full, OTA_URL_BASE, OTA_PORT);
    ESP_LOGI(TAG, "Prepared HTTP Request:\n%s", http_request);

     3. Основной цикл OTA 
    for (int tr = 1; tr <= MAX_RETRIES; ++tr) {
        ESP_LOGI(TAG, "OTA Attempt %d/%d", tr, MAX_RETRIES);

        snprintf(cmd, sizeof(cmd), "AT+CIPSTART=\"TCP\",\"%s\",%d", OTA_URL_BASE, OTA_PORT);
        if (!send_at_command_true(cmd, resp, sizeof(resp), 20000, "CONNECT OK")) {
            send_at_command("AT+CIPCLOSE", resp, sizeof(resp), 5000, "OK");
            if (tr < MAX_RETRIES) vTaskDelay(pdMS_TO_TICKS(3000));
            continue;
        }
        ESP_LOGI(TAG, "Connected to OTA server.");

        snprintf(cmd, sizeof(cmd), "AT+CIPSEND=%d", strlen(http_request));
        if (!send_at_command_true(cmd, resp, sizeof(resp), 5000, ">")) {
            send_at_command("AT+CIPCLOSE", resp, sizeof(resp), 5000, "OK");
            if (tr < MAX_RETRIES) vTaskDelay(pdMS_TO_TICKS(3000));
            continue;
        }

        uart_write_bytes(UART_PORT, http_request, strlen(http_request));

        int read_len = uart_read_bytes(UART_PORT, (uint8_t*)resp, sizeof(resp) - 1, pdMS_TO_TICKS(5000));
        if (read_len <= 0 || !strstr(resp, "SEND OK")) {
             ESP_LOGE(TAG, "Did not receive SEND OK. Response: %s", read_len > 0 ? resp : " (empty)");
             send_at_command("AT+CIPCLOSE", resp, sizeof(resp), 5000, "OK");
             if (tr < MAX_RETRIES) vTaskDelay(pdMS_TO_TICKS(3000));
             continue;
        }
        ESP_LOGI(TAG, "HTTP request sent successfully.");

        // 3.3. Читаем ВЕСЬ ответ в память
        size_t total_read = 0;
        size_t capacity = 2048;
        uint8_t *full_response = malloc(capacity);
        if (!full_response) {
             ESP_LOGE(TAG, "Failed to allocate memory for response buffer");
             goto fail;
        }
        
        while(1) {
            read_len = uart_read_bytes(UART_PORT, (uint8_t*)resp, sizeof(resp) - 1, pdMS_TO_TICKS(5000));
            if (read_len > 0) {
                resp[read_len] = '\0';
                if (total_read + read_len >= capacity) {
                    capacity *= 2;
                    uint8_t *new_ptr = realloc(full_response, capacity);
                    if (!new_ptr) {
                        ESP_LOGE(TAG, "Failed to realloc response buffer"); // <--- ВОТ ЗДЕСЬ БЫЛА ОШИБКА
                        free(full_response);
                        goto fail;
                    }
                    full_response = new_ptr;
                }
                memcpy(full_response + total_read, resp, read_len);
                total_read += read_len;

                if (strstr(resp, "CLOSED")) {
                    break;
                }
            } else {
                ESP_LOGW(TAG, "Read timeout. Received %d bytes so far.", total_read);
                break;
            }
        }
        ESP_LOGI(TAG, "Total response size: %d bytes.", total_read);

        char *body_start = strstr((char*)full_response, "\r\n\r\n");
        if (!body_start) {
            ESP_LOGE(TAG, "Invalid HTTP response: no header/body separator found.");
            free(full_response);
            if (tr < MAX_RETRIES) vTaskDelay(pdMS_TO_TICKS(3000));
            continue;
        }
        body_start += 4;

        full_response[body_start - (char*)full_response] = '\0';
        if (!strstr((char*)full_response, "HTTP/1.1 200 OK")) {
            ESP_LOGE(TAG, "HTTP request failed. Header: %s", (char*)full_response);
            free(full_response);
            if (tr < MAX_RETRIES) vTaskDelay(pdMS_TO_TICKS(3000));
            continue;
        }

        size_t body_len = total_read - (body_start - (char*)full_response);
        ESP_LOGI(TAG, "Firmware size: %d bytes.", body_len);

        const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
        if (!part) { ESP_LOGE(TAG, "no OTA partition"); free(full_response); goto fail; }

        esp_ota_handle_t h;
        if (esp_ota_begin(part, body_len, &h) != ESP_OK) {
            ESP_LOGE(TAG, "esp_ota_begin failed"); free(full_response); goto fail;
        }

        if (esp_ota_write(h, body_start, body_len) != ESP_OK) {
            ESP_LOGE(TAG, "esp_ota_write failed"); esp_ota_end(h); free(full_response); goto fail;
        }

        if (esp_ota_end(h) != ESP_OK) { ESP_LOGE(TAG, "esp_ota_end failed"); free(full_response); goto fail; }
        if (esp_ota_set_boot_partition(part) != ESP_OK) { ESP_LOGE(TAG, "esp_ota_set_boot_partition failed"); free(full_response); goto fail; }

        ESP_LOGI(TAG, "OTA OK – rebooting now!");
        free(full_response);
        esp_restart();
    }

fail:
    ESP_LOGE(TAG, "OTA failed after all retries.");
    send_at_command("AT+CIPSHUT", resp, sizeof(resp), 5000, "OK");
    vTaskDelete(NULL);
}

void start_ota_update(void)
{
    xTaskCreatePinnedToCore(ota_task, "ota_manual_task", 16 * 1024, NULL, configMAX_PRIORITIES - 1, NULL, 1);
}*/

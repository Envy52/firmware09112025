/*
 * mqtt_change.c
 *
 *  Created on: 19 дек. 2024 г.
 *      Author: hp
 */


/*char json_data[1090];
                    snprintf(topic_buffer, sizeof(topic_buffer), "%s%s", MQTT_TOPIC, last_4_digits);
                    ESP_LOGI("MAIN", "Publishing data to topic: %s", topic_buffer);
                    
                    
                    
                    int needed = snprintf(json_data, sizeof(json_data),
                             "{\"imei\":\"%s\", \"humidity\":\"%.1f%%\", "
                             "\"temperature\":\"%.1f\", \"tds\":\"%.2f\", \"coins\":\"%d\", "
                             "\"banknotes\":\"%d\", \"total_cash\":\"%d\", \"sold_litres\":\"%f\", "
                             "\"litres_price\":\"%d\", \"amount_money\":\"%d\", \"status_atm\":\"%d\"}",
                             imei,
                             current_humidity,
                             current_temperature,
                             current_tds,
                             coins_count,
                             banknotes_count,
                             total_cash,
                             sold_litres,
                             litres_price,
                             sum_totalcash,
                             status_atm);
                             
                    //last_4_digits
                    if (needed >= sizeof(json_data)) {
                       ESP_LOGE(TAG, "JSON data buffer is too small! Needed: %d, Allocated: %d", needed, sizeof(json_data));
                       return;
                    } 
                    
                    ESP_LOGI(TAG, "Publishing data: %s", json_data);
                    if (mqtt_publish(MQTT_TOPIC, json_data))
                    {
                        ESP_LOGI(TAG, "Data published successfully.");
                    }
                    else
                    {
                        ESP_LOGE(TAG, "Failed to publish data.");
                    }
                    */
                    /*ESP_LOGI(TAG, "Publishing data: %s", json_data);
                    if (mqtt_publish(topic_buffer, json_data))
                    {
                        ESP_LOGI(TAG, "Data published successfully.");
                    }
                    else
                    {
                        ESP_LOGE(TAG, "Failed to publish data.");
                    }*/
                    
                    // Вызов функции send_transaction_message()
                    //sold_litres <= 0.0f && 
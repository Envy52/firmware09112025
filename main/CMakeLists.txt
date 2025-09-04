idf_component_register(
    SRCS main.cpp        
         sim800l.c
         lcd.c
         dht22.c
         #bill_acceptor.c
         coin_counter.c
         src/DHT_c.c
         src/ArduinoJson
         ota_update.c
         tds.c
         control_unit.c
	 bill_acceptor_ict104u.c
	 mqtt_manager.c
	 wifi_connect.c
	 sim7600.c
	 POS.c
    INCLUDE_DIRS header src include 
    REQUIRES 
    # 
)

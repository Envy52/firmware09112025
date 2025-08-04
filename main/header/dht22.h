/*
 * dht22.h
 *
 *  Created on: 5 нояб. 2024 г.
 *      Author: javamaks
 */



#ifndef HEADER_MAIN_DHT22_H_  
#define HEADER_MAIN_DHT22_H_

#ifdef __cplusplus
extern "C" {
#endif


#define DHT_OK 0
#define DHT_CHECKSUM_ERROR -1
#define DHT_TIMEOUT_ERROR -2


void 	setDHTgpio(int gpio);
void 	errorHandler(int response);
int 	readDHT();
float 	getHumidity();
float 	getTemperature();
int 	getSignalLevel( int usTimeOut, bool state );


#ifdef __cplusplus
}
#endif
#endif
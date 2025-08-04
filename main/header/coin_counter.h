
// coin_counter.h
#ifndef MAIN_HEADER_COIN_COUNTER_H
#define MAIN_HEADER_COIN_COUNTER_H

#ifdef __cplusplus
extern "C" {
#endif

void coin_counter_init(void);
int coin_counter_get_total(void);
void coin_counter_reset(void);

#ifdef __cplusplus
}
#endif

#endif // COIN_COUNTER_H
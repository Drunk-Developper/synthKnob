#ifndef CST816_H
#define CST816_H
#include "driver/i2c.h"

#ifdef __cplusplus
extern "C" {
#endif 

typedef struct {
    uint16_t x;
    uint16_t y;
} TouchPoint_t;

void Touch_Init(void);

uint8_t getTouch(TouchPoint_t *points, uint8_t max_points);

#ifdef __cplusplus
}
#endif
#endif
// Giả lập ch32v003_gpio cho test trên máy tính
#ifndef CH32V003_GPIO_H
#define CH32V003_GPIO_H
#define MCU_PIN_IS_GPIO(p) 1
#define MCU_PIN_GET_PORT(p) 0
#define MCU_PIN_GET_NUM(p) ((p) & 7)
#define INPUT_PULLUP 0
#define INPUT_PULLDOWN 1
static inline void pinMode(uint8_t pin, int mode) { (void)pin; (void)mode; }
#endif

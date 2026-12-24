// Header giả lập thanh ghi tối thiểu để biên dịch ch32v003_power.c trên máy tính (chỉ dùng cho test)
#ifndef CH32FUN_H
#define CH32FUN_H
#include <stdint.h>
#include <stddef.h>
typedef struct { uint32_t APB1PCENR, APB2PCENR, RSTSCKR, CFGR0, CTLR; } RCC_t;
typedef struct { uint32_t EVENR, INTENR, FTENR, RTENR, INTFR; } EXTI_t;
typedef struct { uint32_t AWUCSR, AWUPSC, AWUWR, CTLR; } PWR_t;
typedef struct { uint32_t EXTICR, PCFR1; } AFIO_t;
typedef struct { uint32_t CFGLR, OUTDR, BSHR; } GPIO_t;
typedef struct { uint32_t CTLR; } SysTick_t;
typedef struct { uint32_t SCTLR; } PFIC_t;
static RCC_t rccReg = {.RSTSCKR = 2};
static EXTI_t extiReg;
static PWR_t pwrReg;
static AFIO_t afioReg;
static GPIO_t gpiodReg;
static SysTick_t sysTickReg;
static PFIC_t pficReg;
#define RCC (&rccReg)
#define EXTI (&extiReg)
#define PWR (&pwrReg)
#define AFIO (&afioReg)
#define GPIOD (&gpiodReg)
#define SysTick (&sysTickReg)
#define PFIC (&pficReg)
#define RCC_APB1Periph_PWR 1
#define RCC_APB2Periph_AFIO 1
#define RCC_APB2Periph_GPIOA 4
#define RCC_APB2Periph_GPIOD 32
#define RCC_LSION 1
#define RCC_LSIRDY 2
#define RCC_PLLON 1
#define RCC_PLLRDY 2
#define RCC_SW 3
#define RCC_SWS 12
#define RCC_SW_HSI 0
#define RCC_SWS_HSI 0
#define RCC_HPRE 0xF0
#define PWR_AWUCSR_AWUEN 2
#define PWR_CTLR_PDDS 2
#define __WFE() ((void)0)
#endif

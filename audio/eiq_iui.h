/*
 * Minimal EIQ UI interface types for the KWS audio capture path.
 * Replaces the SDK eiq_iui.h dependency for Zephyr integration.
 */

#ifndef _EIQ_IUI_H_
#define _EIQ_IUI_H_

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
	uint32_t x;
	uint32_t y;
} Dims_t;

typedef void (*EIQ_INotify_t)(void);
typedef void (*EIQ_IStart_t)(void);
typedef Dims_t (*EIQ_IGetResolution_t)(void);
typedef void (*EIQ_IBufferAddrUpdater_t)(uint32_t bufferAddr);

typedef struct {
	EIQ_IGetResolution_t getResolution;
	EIQ_INotify_t notify;
	EIQ_IStart_t start;
} EIQ_IUi_t;

#ifdef __cplusplus
}
#endif

#endif /* _EIQ_IUI_H_ */

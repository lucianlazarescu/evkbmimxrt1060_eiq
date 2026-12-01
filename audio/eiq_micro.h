/*
 * Copyright 2018-2022 NXP
 * All rights reserved.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _EIQ_MICRO_H_
#define _EIQ_MICRO_H_

#if defined(__cplusplus)
extern "C" {
#endif /* __cplusplus */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "eiq_iui.h"
#include "eiq_micro_conf.h"
#include "model.h"

typedef struct
{
	EIQ_IUi_t base;
	void (*setReadyCallback)(EIQ_IBufferAddrUpdater_t updater);
	uint8_t *(*getReadyBuff)(void);
	bool (*isReady)(void);
} EIQ_Micro_t;

EIQ_Micro_t *EIQ_MicroInit(void);
status_t EIQ_MicroStartCapture(void);
void EIQ_MicroStopCapture(void);
status_t EIQ_MicroRead(int16_t *dstData, size_t sampleCount);
uint16_t EIQ_MicroGetPeakLevel(void);

/* WM8960 runtime gain control */
void wm8960SetMicGain(uint8_t gain);
void wm8960SetHeadphoneGain(uint8_t gain);
void wm8960SetSpeakerGain(uint8_t gain);

#if defined(__cplusplus)
}
#endif /* __cplusplus */

#endif /* _EIQ_MICRO_H_ */

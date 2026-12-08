/*
 * Copyright 2021-2022 NXP
 * All rights reserved.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _AUDIO_H_
#define _AUDIO_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "model.h"

#if defined(__cplusplus)
class KWS_MFCC;

extern "C" {
#endif /* __cplusplus */

status_t AUDIO_Start(void);
void AUDIO_Stop(void);
void AUDIO_RequestAbort(void);
bool AUDIO_IsStarted(void);
status_t AUDIO_GetSpectralSample(float *dstData, size_t size);
uint16_t AUDIO_GetWindowPeakLevel(void);
const char *AUDIO_GetSampleName(void);

extern "C" void AUDIO_PreprocessSample(const int16_t *srcData, size_t newFrameCount, KWS_MFCC *s_kws);

#if defined(__cplusplus)
}
#endif /* __cplusplus */

#endif /* _AUDIO_H_ */
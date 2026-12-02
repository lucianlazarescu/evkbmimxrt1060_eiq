/*
 * Copyright 2020 NXP
 * All rights reserved.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _AUDIO_H_
#define _AUDIO_H_

#include <stdbool.h>
#include <stdint.h>

#include "kws_mfcc.hpp"
#include "model.h"

#if defined(__cplusplus)
extern "C" {
#endif /* __cplusplus */

/**
 * @brief Start microphone capture and fill the initial rolling audio window.
 *
 * Audio hardware is claimed only while Func2 is active. Calling this while
 * capture is already running is a no-op.
 */
status_t AUDIO_Start(void);

/** @brief Stop microphone capture and release the audio hardware. */
void AUDIO_Stop(void);

/**
 * @brief Make a blocked or upcoming AUDIO_GetSpectralSample() return an error.
 *
 * Call before joining the keyword-spotting thread; AUDIO_Start() clears it.
 */
void AUDIO_RequestAbort(void);

/** @brief True while microphone capture is active. */
bool AUDIO_IsStarted(void);

/**
 * @brief Produce one MFCC feature block from the rolling microphone window.
 *
 * @param dstData output buffer pointer
 * @param size output buffer size in bytes
 * @retval kStatus_Success output buffer has been filled
 */
status_t AUDIO_GetSpectralSample(float *dstData, size_t size);

/** @brief Peak absolute PCM level in the current rolling audio window. */
uint16_t AUDIO_GetWindowPeakLevel(void);

/** @brief Extract new MFCC frames into the rolling feature buffer. */
void AUDIO_PreprocessSample(const int16_t *srcData, size_t newFrameCount, KWS_MFCC *s_kws);

/** @brief Current audio source name. */
const char *AUDIO_GetSampleName(void);

#if defined(__cplusplus)
}
#endif /* __cplusplus */

#endif /* _AUDIO_H_ */

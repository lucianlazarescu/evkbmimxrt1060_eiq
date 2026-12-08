/*
 * Copyright 2021-2022 NXP
 * All rights reserved.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/* Adapted for Zephyr: SDK console output replaced with Zephyr logging. */

#include "audio.h"
#include "kws_mfcc.hpp"
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

#include "demo_config.h"
#include "eiq_micro.h"

#include <cstring>
#include <new>

LOG_MODULE_REGISTER(audio_load, LOG_LEVEL_INF);

namespace {

constexpr size_t kSamplesPerAudioBlock = BUFFER_SIZE / sizeof(int16_t);
constexpr size_t kAudioWindowSamples = FRAME_LEN + (NUM_FRAMES - 1) * FRAME_SHIFT;
constexpr size_t kAudioWindowBlocks = kAudioWindowSamples / kSamplesPerAudioBlock;
/* Advance by 560 ms so the microphone ring can keep up with TFLM inference. */
constexpr size_t kAudioBlocksPerInference = 14U;
constexpr size_t kSamplesPerInference = kAudioBlocksPerInference * kSamplesPerAudioBlock;
constexpr size_t kMfccFramesPerInference = kSamplesPerInference / FRAME_SHIFT;

static_assert(kAudioWindowSamples % kSamplesPerAudioBlock == 0,
	      "The MFCC audio window must contain complete microphone blocks");
static_assert((kSamplesPerInference % FRAME_SHIFT) == 0U,
	      "Inference audio chunks must contain a whole number of MFCC frames");
static_assert(kAudioBlocksPerInference < kAudioWindowBlocks,
	      "Inference audio chunks must be smaller than the rolling window");

EIQ_Micro_t *s_microphone = nullptr;
bool s_captureStarted = false;
int16_t s_audioWindow[kAudioWindowSamples];
uint16_t s_audioWindowPeakLevel = 0U;
uint32_t s_lastPeakLogTime = 0U;
KWS_MFCC *s_kws = nullptr;
volatile bool s_abortRequested = false;

status_t readBlock(int16_t *dst)
{
	if (s_abortRequested) {
		return kStatus_Fail;
	}
	return EIQ_MicroRead(dst, kSamplesPerAudioBlock);
}

/* Min/max/mean show clipping, DC offset or a dead input; last8 shows raw sample values. */
void logWindowStats(void)
{
	int32_t minValue = INT16_MAX;
	int32_t maxValue = INT16_MIN;
	int32_t sum = 0;

	for (size_t sample = 0; sample < kAudioWindowSamples; ++sample) {
		const int32_t value = s_audioWindow[sample];

		minValue = MIN(minValue, value);
		maxValue = MAX(maxValue, value);
		sum += value;
	}

	const int16_t *last = &s_audioWindow[kAudioWindowSamples - 8U];

	LOG_DBG("Mic window: min=%d max=%d mean=%d peak=%u last8=%d %d %d %d %d %d %d %d",
		(int)minValue, (int)maxValue, (int)(sum / (int32_t)kAudioWindowSamples),
		(unsigned int)s_audioWindowPeakLevel, last[0], last[1], last[2], last[3],
		last[4], last[5], last[6], last[7]);
}

status_t fillInitialWindow(void)
{
	memset(s_audioWindow, 0, sizeof(s_audioWindow));

	for (size_t block = 0; block < kAudioWindowBlocks; ++block) {
		status_t status = readBlock(&s_audioWindow[block * kSamplesPerAudioBlock]);
		if (status != kStatus_Success) {
			LOG_ERR("Failed reading initial microphone audio (%d)", (int)status);
			return status;
		}
		if (block < 3U) {
			LOG_DBG("AUDIO_Start: got block %u", (unsigned int)block);
		}
	}

	return kStatus_Success;
}

void updatePeakLevel(void)
{
	s_audioWindowPeakLevel = 0U;
	for (size_t sample = 0; sample < kAudioWindowSamples; ++sample) {
		const int32_t value = s_audioWindow[sample];
		const uint32_t magnitude = (uint32_t)((value < 0) ? -value : value);
		if (magnitude > s_audioWindowPeakLevel) {
			s_audioWindowPeakLevel = (uint16_t)magnitude;
		}
	}
}

} /* namespace */

extern "C" {

status_t AUDIO_Start(void)
{
	if (s_captureStarted) {
		return kStatus_Success;
	}

	s_abortRequested = false;
	s_microphone = EIQ_MicroInit();
	if (s_microphone == nullptr) {
		LOG_ERR("Failed initializing microphone");
		return kStatus_Fail;
	}

	status_t status = EIQ_MicroStartCapture();
	if (status != kStatus_Success) {
		LOG_ERR("Failed starting microphone capture (%d)", (int)status);
		return status;
	}

	LOG_DBG("AUDIO_Start: capture running, allocating MFCC");
	delete s_kws;
	s_kws = new (std::nothrow) KWS_MFCC(NUM_FRAMES);
	if (s_kws == nullptr) {
		LOG_ERR("Failed allocating the MFCC feature extractor");
		EIQ_MicroStopCapture();
		return kStatus_Fail;
	}

	LOG_DBG("AUDIO_Start: MFCC ready, filling %u-block window", (unsigned int)kAudioWindowBlocks);
	status = fillInitialWindow();
	if (status != kStatus_Success) {
		delete s_kws;
		s_kws = nullptr;
		EIQ_MicroStopCapture();
		return status;
	}
	LOG_DBG("AUDIO_Start: window filled");

	updatePeakLevel();
	s_lastPeakLogTime = k_uptime_get_32();
	s_captureStarted = true;
	LOG_INF("Microphone capture started (%s, %u Hz)", AUDIO_GetSampleName(),
		(unsigned int)SAMP_FREQ);
	return kStatus_Success;
}

void AUDIO_Stop(void)
{
	if (!s_captureStarted) {
		return;
	}

	EIQ_MicroStopCapture();
	delete s_kws;
	s_kws = nullptr;
	s_captureStarted = false;
	s_audioWindowPeakLevel = 0U;
	s_lastPeakLogTime = 0U;
	LOG_INF("Microphone capture stopped");
}

void AUDIO_RequestAbort(void)
{
	s_abortRequested = true;
}

bool AUDIO_IsStarted(void)
{
	return s_captureStarted;
}

status_t AUDIO_GetSpectralSample(float *dstData, size_t size)
{
	if ((dstData == nullptr) || (size != MFCC_BUFFER_SIZE * sizeof(float))) {
		return kStatus_InvalidArgument;
	}

	status_t status = AUDIO_Start();
	if (status != kStatus_Success) {
		return status;
	}

	const size_t retainedSamples = kAudioWindowSamples - kSamplesPerInference;
	memmove(s_audioWindow, s_audioWindow + kSamplesPerInference,
		retainedSamples * sizeof(int16_t));

	for (size_t block = 0; block < kAudioBlocksPerInference; ++block) {
		status = readBlock(&s_audioWindow[retainedSamples +
						  block * kSamplesPerAudioBlock]);
		if (status != kStatus_Success) {
			LOG_ERR("Failed reading microphone audio (%d)", (int)status);
			return status;
		}
	}

	updatePeakLevel();
	const uint32_t now = k_uptime_get_32();
	if ((now - s_lastPeakLogTime) >= 2000U) {
		logWindowStats();
		s_lastPeakLogTime = now;
	}
	AUDIO_PreprocessSample(s_audioWindow, kMfccFramesPerInference, s_kws);
	s_kws->store_features(dstData);
	return kStatus_Success;
}

uint16_t AUDIO_GetWindowPeakLevel(void)
{
	return s_audioWindowPeakLevel;
}

void AUDIO_PreprocessSample(const int16_t *srcData, size_t newFrameCount, KWS_MFCC *s_kws)
{
	if ((srcData == nullptr) || (s_kws == nullptr)) {
		return;
	}

	s_kws->audio_buffer = srcData;
	s_kws->extract_features((int)newFrameCount);
}

const char *AUDIO_GetSampleName(void)
{
	return "microphone";
}

} /* extern "C" */
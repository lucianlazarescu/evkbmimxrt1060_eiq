/*
 * Copyright 2020-2022 NXP
 * All rights reserved.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include "demo_config.h"
#include "get_top_n.h"
#include "labels.h"
#include "output_postproc.h"

LOG_MODULE_REGISTER(kws_output, LOG_LEVEL_INF);

namespace {

constexpr int kLabelCount = (int)(sizeof(labels) / sizeof(labels[0]));
constexpr float kThreshold = (float)DETECTION_TRESHOLD / 100.0f;
/* One inference every 320 ms: confirm after 1 hit and mute for ~2 s (6 x 320 ms). */
constexpr float kCandidateThreshold = 0.60f;
constexpr unsigned int kConfirmationCount = 1U;
constexpr unsigned int kCooldownInferenceCount = 6U;
constexpr size_t kReportedResultCount = 3U;
constexpr int kFirstKeywordIndex = 2;

model_result_callback_t s_resultCallback = nullptr;

float s_scoreHistory[DETECTION_AVERAGING_WINDOW][kLabelCount];
float s_scoreSums[kLabelCount];
unsigned int s_historyCount;
unsigned int s_historyIndex;
int s_candidateIndex;
unsigned int s_candidateCount;
float s_candidateMaxScore;
unsigned int s_cooldownInferenceCount;
uint32_t s_sequence;
uint32_t s_lastDiagnosticTime;

void resetOutputState(void)
{
	memset(s_scoreHistory, 0, sizeof(s_scoreHistory));
	memset(s_scoreSums, 0, sizeof(s_scoreSums));
	s_historyCount = 0U;
	s_historyIndex = 0U;
	s_candidateIndex = -1;
	s_candidateCount = 0U;
	s_candidateMaxScore = 0.0f;
	s_cooldownInferenceCount = 0U;
	s_sequence = 0U;
	s_lastDiagnosticTime = 0U;
}

} /* namespace */

extern "C" {

void MODEL_SetResultCallback(model_result_callback_t callback)
{
	s_resultCallback = callback;
}

void MODEL_ResetOutput(void)
{
	resetOutputState();
}

status_t MODEL_ProcessOutput(const uint8_t *data, const tensor_dims_t *dims,
			     tensor_type_t type, int inferenceTime)
{
	if ((data == nullptr) || (dims == nullptr) || (dims->size == 0U)) {
		return kStatus_InvalidArgument;
	}

	const int outputCount = (int)dims->data[dims->size - 1];
	if ((outputCount < kFirstKeywordIndex + 1) || (outputCount > kLabelCount)) {
		LOG_ERR("Invalid model output: expected %d to %d classes, got %d",
			kFirstKeywordIndex + 1, kLabelCount, outputCount);
		return kStatus_Fail;
	}

	result_t topResults[kReportedResultCount] = {};
	float scores[kLabelCount] = {};
	float averagedScores[kLabelCount] = {};
	MODEL_GetScores(data, outputCount, type, scores);

	if (s_historyCount == DETECTION_AVERAGING_WINDOW) {
		for (int i = 0; i < outputCount; ++i) {
			s_scoreSums[i] -= s_scoreHistory[s_historyIndex][i];
		}
	} else {
		++s_historyCount;
	}

	for (int i = 0; i < outputCount; ++i) {
		s_scoreHistory[s_historyIndex][i] = scores[i];
		s_scoreSums[i] += scores[i];
		averagedScores[i] = s_scoreSums[i] / (float)s_historyCount;
	}
	s_historyIndex = (s_historyIndex + 1U) % DETECTION_AVERAGING_WINDOW;

	MODEL_GetTopN(reinterpret_cast<const uint8_t *>(averagedScores), outputCount,
		      kTensorType_FLOAT32, kReportedResultCount, 0.0f, topResults);

	const result_t best = topResults[0];
	model_result_t published = {};
	published.detected = false;
	published.bestIndex = best.index;
	published.bestScore = best.score;
	published.secondIndex = topResults[1].index;
	published.secondScore = topResults[1].score;
	published.thirdIndex = topResults[2].index;
	published.thirdScore = topResults[2].score;
	published.inferenceMs = inferenceTime / 1000;
	published.sequence = ++s_sequence;

	if (s_historyCount < DETECTION_AVERAGING_WINDOW) {
		s_candidateIndex = -1;
		s_candidateCount = 0U;
		s_candidateMaxScore = 0.0f;
	} else if (s_cooldownInferenceCount > 0U) {
		--s_cooldownInferenceCount;
		s_candidateIndex = -1;
		s_candidateCount = 0U;
		s_candidateMaxScore = 0.0f;
	} else if ((best.index >= kFirstKeywordIndex) && (best.index < outputCount) &&
		   (best.score >= kCandidateThreshold)) {
		if (best.index == s_candidateIndex) {
			++s_candidateCount;
			if (best.score > s_candidateMaxScore) {
				s_candidateMaxScore = best.score;
			}
		} else {
			s_candidateIndex = best.index;
			s_candidateCount = 1U;
			s_candidateMaxScore = best.score;
		}

		if ((s_candidateCount >= kConfirmationCount) &&
		    (s_candidateMaxScore >= kThreshold)) {
			LOG_INF("Detected keyword: %s (%d%%); alternatives: %s (%d%%), %s (%d%%)",
				labels[s_candidateIndex], (int)(s_candidateMaxScore * 100.0f),
				topResults[1].index >= 0 ? labels[topResults[1].index] : "none",
				(int)(topResults[1].score * 100.0f),
				topResults[2].index >= 0 ? labels[topResults[2].index] : "none",
				(int)(topResults[2].score * 100.0f));

			published.detected = true;
			published.detectedIndex = s_candidateIndex;
			published.detectedScore = s_candidateMaxScore;
			s_cooldownInferenceCount = kCooldownInferenceCount;
			s_candidateIndex = -1;
			s_candidateCount = 0U;
			s_candidateMaxScore = 0.0f;
		}
	} else {
		s_candidateIndex = -1;
		s_candidateCount = 0U;
		s_candidateMaxScore = 0.0f;
	}

	uint32_t now = k_uptime_get_32();
	if (!published.detected && ((now - s_lastDiagnosticTime) >= 1000U)) {
		LOG_INF("Listening: no keyword >= %d%%; best: %s (%d%%), inference: %d ms",
			DETECTION_TRESHOLD, best.index >= 0 ? labels[best.index] : "none",
			(int)(best.score * 100.0f), inferenceTime / 1000);
		s_lastDiagnosticTime = now;
	}

	if (s_resultCallback != nullptr) {
		s_resultCallback(&published);
	}
	return kStatus_Success;
}

} /* extern "C" */

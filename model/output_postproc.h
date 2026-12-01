/*
 * Copyright 2020 NXP
 * All rights reserved.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _OUTPUT_POSTPROCESS_H_
#define _OUTPUT_POSTPROCESS_H_

#include <stdbool.h>

#include "model.h"

#if defined(__cplusplus)
extern "C" {
#endif /* __cplusplus */

typedef struct
{
	bool detected;
	int detectedIndex;
	float detectedScore;
	int bestIndex;
	float bestScore;
	int secondIndex;
	float secondScore;
	int thirdIndex;
	float thirdScore;
	uint16_t peak;
	int inferenceMs;
	uint32_t sequence;
} model_result_t;

typedef void (*model_result_callback_t)(const model_result_t *result);

void MODEL_SetResultCallback(model_result_callback_t callback);
void MODEL_ResetOutput(void);
status_t MODEL_ProcessOutput(const uint8_t *data, const tensor_dims_t *dims,
			     tensor_type_t type, int inferenceTime);

#if defined(__cplusplus)
}
#endif /* __cplusplus */

#endif /* _OUTPUT_POSTPROCESS_H_ */

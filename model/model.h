/*
 * Copyright 2020 NXP
 * All rights reserved.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _MODEL_H_
#define _MODEL_H_

#include <stddef.h>
#include <stdint.h>

#if defined(__cplusplus)
extern "C" {
#endif /* __cplusplus */

/* Use SDK status definitions when available; provide minimal fallback for host/tools. */
#if defined(__has_include)
#  if __has_include("fsl_common.h")
#    include "fsl_common.h"
#  else
typedef enum
{
	kStatus_Success = 0,
	kStatus_Fail = 1,
	kStatus_InvalidArgument = 2,
} status_t;
#  endif
#else
typedef enum
{
	kStatus_Success = 0,
	kStatus_Fail = 1,
	kStatus_InvalidArgument = 2,
} status_t;
#endif

#define MAX_TENSOR_DIMS 4

typedef struct
{
	uint32_t size;
	uint32_t data[MAX_TENSOR_DIMS];
} tensor_dims_t;

typedef enum
{
	kTensorType_FLOAT32 = 0,
	kTensorType_UINT8 = 1,
	kTensorType_INT8 = 2,
	kTensorType_INT16 = 3
} tensor_type_t;

status_t MODEL_Init(void);
uint8_t *MODEL_GetInputTensorData(tensor_dims_t *dims, tensor_type_t *type);
uint8_t *MODEL_GetOutputTensorData(tensor_dims_t *dims, tensor_type_t *type);
status_t MODEL_SetInputTensorData(const float *features, size_t featureCount);
void MODEL_ConvertInput(uint8_t *data, tensor_dims_t *dims, tensor_type_t type);
status_t MODEL_RunInference(void);
const char *MODEL_GetModelName(void);

#if defined(__cplusplus)
}
#endif /* __cplusplus */

#endif /* _MODEL_H_ */

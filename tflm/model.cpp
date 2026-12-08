/* Copyright 2019 The TensorFlow Authors. All Rights Reserved.
   Copyright 2021-2023 NXP

Licensed under the Apache License, Version 2.0 (the "License");
you may not use this file except in compliance with the License.
You may obtain a copy of the License at

    http://www.apache.org/licenses/LICENSE-2.0

Unless required by applicable law or agreed to in writing, software
distributed under the License is distributed on an "AS IS" BASIS,
WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
See the License for the specific language governing permissions and
limitations under the License.
==============================================================================*/

/* Adapted for Zephyr: SDK console/clock dependencies removed. */

#include "tensorflow/lite/micro/kernels/micro_ops.h"
#include "tensorflow/lite/micro/micro_interpreter.h"
#include "tensorflow/lite/micro/micro_op_resolver.h"
#include "tensorflow/lite/schema/schema_generated.h"

#include <zephyr/logging/log.h>

#include "model.h"
#include "model_data.h"

#include <cmath>
#include <cstdio>
#include <cstring>

#if defined(CONFIG_BOARD_NATIVE_SIM)
extern "C" void DebugLog(const char *s)
{
	if (s != nullptr) {
		std::fputs(s, stderr);
	}
}
#endif

LOG_MODULE_REGISTER(tflm_model, LOG_LEVEL_INF);

namespace {

const tflite::Model *s_model = nullptr;
tflite::MicroInterpreter *s_interpreter = nullptr;
bool s_initialized = false;

/* TFLM scratch space. Placed in BSS so it is available as soon as the image boots. */
uint8_t s_tensorArena[kTensorArenaSize] __aligned(16);
uint32_t s_tensorArenaSizeUsed = 0U;

} /* namespace */

extern tflite::MicroOpResolver &MODEL_GetOpsResolver();

extern "C" {

status_t MODEL_Init(void)
{
	if (s_initialized) {
		return kStatus_Success;
	}

	s_model = tflite::GetModel(model_data);
	if (s_model->version() != TFLITE_SCHEMA_VERSION) {
		LOG_ERR("Model schema %d is not supported (expected %d)", s_model->version(),
			TFLITE_SCHEMA_VERSION);
		return kStatus_Fail;
	}

	tflite::MicroOpResolver &opResolver = MODEL_GetOpsResolver();

	static tflite::MicroInterpreter interpreter(s_model, opResolver, s_tensorArena,
						   kTensorArenaSize);
	s_interpreter = &interpreter;

	if (s_interpreter->AllocateTensors() != kTfLiteOk) {
		LOG_ERR("TFLM AllocateTensors() failed");
		s_interpreter = nullptr;
		return kStatus_Fail;
	}

	s_tensorArenaSizeUsed = (uint32_t)s_interpreter->arena_used_bytes();
	s_initialized = true;

	LOG_INF("TFLM model %s ready: model=%u B, arena=%u/%u B", MODEL_GetModelName(),
		(unsigned int)sizeof(model_data), (unsigned int)s_tensorArenaSizeUsed,
		(unsigned int)kTensorArenaSize);
	return kStatus_Success;
}

status_t MODEL_RunInference(void)
{
	if (s_interpreter == nullptr) {
		return kStatus_InvalidArgument;
	}

	if (s_interpreter->Invoke() != kTfLiteOk) {
		LOG_ERR("TFLM Invoke() failed");
		return kStatus_Fail;
	}

	return kStatus_Success;
}

static uint8_t *GetTensorData(TfLiteTensor *tensor, tensor_dims_t *dims, tensor_type_t *type)
{
	if ((tensor == nullptr) || (dims == nullptr) || (type == nullptr)) {
		return nullptr;
	}

	switch (tensor->type) {
	case kTfLiteFloat32:
		*type = kTensorType_FLOAT32;
		break;
	case kTfLiteUInt8:
		*type = kTensorType_UINT8;
		break;
	case kTfLiteInt8:
		*type = kTensorType_INT8;
		break;
	case kTfLiteInt16:
		*type = kTensorType_INT16;
		break;
	default:
		LOG_ERR("Unsupported tensor data type %d", (int)tensor->type);
		return nullptr;
	}

	if ((tensor->dims == nullptr) || (tensor->dims->size > MAX_TENSOR_DIMS)) {
		LOG_ERR("Unsupported tensor rank");
		return nullptr;
	}

	dims->size = (uint32_t)tensor->dims->size;
	for (int i = 0; i < tensor->dims->size; ++i) {
		dims->data[i] = (uint32_t)tensor->dims->data[i];
	}

	return tensor->data.uint8;
}

uint8_t *MODEL_GetInputTensorData(tensor_dims_t *dims, tensor_type_t *type)
{
	if (s_interpreter == nullptr) {
		return nullptr;
	}

	return GetTensorData(s_interpreter->input(0), dims, type);
}

static bool QuantizeInputValue(float feature, float scale, int zeroPoint, int32_t minimum,
			       int32_t maximum, int32_t *value)
{
	if (!std::isfinite(feature) || !std::isfinite(scale) || (scale <= 0.0f)) {
		return false;
	}

	const float scaledFeature = feature / scale;
	if (!std::isfinite(scaledFeature)) {
		return false;
	}

	if (scaledFeature <= (float)(minimum - zeroPoint)) {
		*value = minimum;
	} else if (scaledFeature >= (float)(maximum - zeroPoint)) {
		*value = maximum;
	} else {
		*value = (int32_t)std::round(scaledFeature) + zeroPoint;
	}
	return true;
}

#if defined(MODEL_INPUT_FEATURE_MIN) && defined(MODEL_INPUT_FEATURE_MAX)
static bool NormalizeInputFeature(float feature, float *value)
{
	if (!std::isfinite(feature) || !std::isfinite(MODEL_INPUT_FEATURE_MIN) ||
	    !std::isfinite(MODEL_INPUT_FEATURE_MAX) ||
	    (MODEL_INPUT_FEATURE_MAX <= MODEL_INPUT_FEATURE_MIN)) {
		return false;
	}

	const float normalized = (feature - MODEL_INPUT_FEATURE_MIN) /
				 (MODEL_INPUT_FEATURE_MAX - MODEL_INPUT_FEATURE_MIN);
	if (normalized <= 0.0f) {
		*value = 0.0f;
	} else if (normalized >= 1.0f) {
		*value = 1.0f;
	} else {
		*value = normalized;
	}
	return true;
}
#endif

status_t MODEL_SetInputTensorData(const float *features, size_t featureCount)
{
	if ((features == nullptr) || (s_interpreter == nullptr)) {
		return kStatus_InvalidArgument;
	}

	TfLiteTensor *inputTensor = s_interpreter->input(0);
	if ((inputTensor == nullptr) || (inputTensor->bytes == 0U)) {
		LOG_ERR("Invalid model input tensor");
		return kStatus_Fail;
	}

	switch (inputTensor->type) {
	case kTfLiteFloat32:
		if (inputTensor->bytes != featureCount * sizeof(float)) {
			LOG_ERR("Model input is %u B, expected %u MFCC floats",
				(unsigned int)inputTensor->bytes,
				(unsigned int)(featureCount * sizeof(float)));
			return kStatus_Fail;
		}
#if defined(MODEL_INPUT_FEATURE_MIN) && defined(MODEL_INPUT_FEATURE_MAX)
		for (size_t i = 0; i < featureCount; ++i) {
			if (!NormalizeInputFeature(features[i], &inputTensor->data.f[i])) {
				LOG_ERR("Invalid MFCC feature or normalization range");
				return kStatus_Fail;
			}
		}
#else
		std::memcpy(inputTensor->data.f, features, featureCount * sizeof(float));
#endif
		return kStatus_Success;

	case kTfLiteUInt8:
		if (inputTensor->bytes != featureCount * sizeof(uint8_t)) {
			LOG_ERR("Model input size does not match MFCC feature count");
			return kStatus_Fail;
		}
		for (size_t i = 0; i < featureCount; ++i) {
#if defined(MODEL_INPUT_FEATURE_MIN) && defined(MODEL_INPUT_FEATURE_MAX)
			float normalizedFeature;
			if (!NormalizeInputFeature(features[i], &normalizedFeature)) {
				LOG_ERR("Invalid MFCC feature or normalization range");
				return kStatus_Fail;
			}
			inputTensor->data.uint8[i] =
				(uint8_t)std::round(normalizedFeature * 255.0f);
#else
			int32_t value;
			if (!QuantizeInputValue(features[i], inputTensor->params.scale,
						inputTensor->params.zero_point, 0, 255, &value)) {
				LOG_ERR("Invalid quantization parameters or MFCC feature");
				return kStatus_Fail;
			}
			inputTensor->data.uint8[i] = (uint8_t)value;
#endif
		}
		return kStatus_Success;

	case kTfLiteInt8:
	case kTfLiteInt16: {
		const size_t elementSize = (inputTensor->type == kTfLiteInt16)
					       ? sizeof(int16_t)
					       : sizeof(int8_t);
		if (inputTensor->bytes != featureCount * elementSize) {
			LOG_ERR("Model input size does not match MFCC feature count");
			return kStatus_Fail;
		}

		const int32_t minimum = (inputTensor->type == kTfLiteInt8) ? -128 : -32768;
		const int32_t maximum = (inputTensor->type == kTfLiteInt8) ? 127 : 32767;
		for (size_t i = 0; i < featureCount; ++i) {
			int32_t value;
			if (!QuantizeInputValue(features[i], inputTensor->params.scale,
						inputTensor->params.zero_point, minimum, maximum,
						&value)) {
				LOG_ERR("Invalid quantization parameters or MFCC feature");
				return kStatus_Fail;
			}
			if (inputTensor->type == kTfLiteInt8) {
				inputTensor->data.int8[i] = (int8_t)value;
			} else {
				inputTensor->data.i16[i] = (int16_t)value;
			}
		}
		return kStatus_Success;
	}

	default:
		LOG_ERR("Unsupported model input tensor type %d", (int)inputTensor->type);
		return kStatus_Fail;
	}
}

uint8_t *MODEL_GetOutputTensorData(tensor_dims_t *dims, tensor_type_t *type)
{
	if (s_interpreter == nullptr) {
		return nullptr;
	}

	return GetTensorData(s_interpreter->output(0), dims, type);
}

void MODEL_ConvertInput(uint8_t *data, tensor_dims_t *dims, tensor_type_t type)
{
	if ((data == nullptr) || (dims == nullptr) || (dims->size == 0U) ||
	    (dims->size > MAX_TENSOR_DIMS)) {
		LOG_ERR("Invalid model input tensor dimensions");
		return;
	}

	size_t size = 1U;
	for (uint32_t i = 0U; i < dims->size; ++i) {
		if ((dims->data[i] == 0U) || (size > (SIZE_MAX / dims->data[i]))) {
			LOG_ERR("Invalid model input tensor dimensions");
			return;
		}
		size *= dims->data[i];
	}

	switch (type) {
	case kTensorType_UINT8:
		break;
	case kTensorType_INT8:
		for (size_t i = size; i > 0U; --i) {
			reinterpret_cast<int8_t *>(data)[i - 1U] = (int)data[i - 1U] - 128;
		}
		break;
	case kTensorType_INT16:
		for (size_t i = size; i > 0U; --i) {
			reinterpret_cast<int16_t *>(data)[i - 1U] = (int16_t)data[i - 1U];
		}
		break;
	case kTensorType_FLOAT32:
#if defined(MODEL_INPUT_FEATURE_MIN) && defined(MODEL_INPUT_FEATURE_MAX)
		for (size_t i = size; i > 0U; --i) {
			reinterpret_cast<float *>(data)[i - 1U] =
				(float)data[i - 1U] / 255.0f;
		}
#elif defined(MODEL_INPUT_MEAN) && defined(MODEL_INPUT_STD)
		for (size_t i = size; i > 0U; --i) {
			reinterpret_cast<float *>(data)[i - 1U] =
				((int)data[i - 1U] - MODEL_INPUT_MEAN) / MODEL_INPUT_STD;
		}
#else
		for (size_t i = size; i > 0U; --i) {
			reinterpret_cast<float *>(data)[i - 1U] = (float)data[i - 1U];
		}
#endif
		break;
	default:
		LOG_ERR("Unknown input tensor data type %d", (int)type);
		break;
	}
}

const char *MODEL_GetModelName(void)
{
	return MODEL_NAME;
}

} /* extern "C" */
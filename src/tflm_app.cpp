/*
 * Application wrapper around the eIQ TFLM keyword-spotting pipeline.
 */

#include "tflm_app.h"

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <string.h>

#include "audio.h"
#include "demo_info.h"
#include "kws_mfcc.hpp"
#include "labels.h"

LOG_MODULE_REGISTER(tflm_app, LOG_LEVEL_INF);

namespace {

TflmApp tflmApp;

float s_inputFeatures[MFCC_BUFFER_SIZE];

bool inputShapeValid(const tensor_dims_t &dims)
{
	if ((dims.size == 3U) && (dims.data[0] == 1U) && (dims.data[1] == NUM_FRAMES) &&
	    (dims.data[2] == NUM_MFCC_COEFFS)) {
		return true;
	}
	if ((dims.size == 4U) && (dims.data[0] == 1U) && (dims.data[1] == NUM_FRAMES) &&
	    (dims.data[2] == NUM_MFCC_COEFFS) && (dims.data[3] == 1U)) {
		return true;
	}
	return false;
}

} /* namespace */

extern "C" void tflmResultCallback(const model_result_t *result)
{
	TflmApp::onResult(result);
}

TflmApp &TflmApp::instance(void)
{
	return tflmApp;
}

const char *TflmApp::label(int index)
{
	constexpr int kLabelCount = (int)(sizeof(labels) / sizeof(labels[0]));

	if ((index < 0) || (index >= kLabelCount)) {
		return "none";
	}
	return labels[index];
}

void TflmApp::init(void)
{
	if (initState_ != InitState::NotInitialized) {
		return;
	}

	DEMO_PrintInfo();

	if (MODEL_Init() != kStatus_Success) {
		LOG_ERR("Failed initializing the keyword-spotting model");
		initState_ = InitState::Failed;
		return;
	}

	tensor_dims_t inputDims = {};
	tensor_type_t inputType = kTensorType_FLOAT32;
	if (MODEL_GetInputTensorData(&inputDims, &inputType) == nullptr) {
		LOG_ERR("Failed retrieving the model input tensor");
		initState_ = InitState::Failed;
		return;
	}

	if (!inputShapeValid(inputDims)) {
		LOG_ERR("Unexpected model input shape: %u-%u-%u (expected 1-%d-%d)",
			(unsigned int)inputDims.size, (unsigned int)inputDims.data[0],
			(unsigned int)inputDims.data[1], NUM_FRAMES, NUM_MFCC_COEFFS);
		initState_ = InitState::Failed;
		return;
	}

	outputData_ = MODEL_GetOutputTensorData(&outputDims_, &outputType_);
	if (outputData_ == nullptr) {
		LOG_ERR("Failed retrieving the model output tensor");
		initState_ = InitState::Failed;
		return;
	}

	MODEL_SetResultCallback(tflmResultCallback);
	initState_ = InitState::Ready;
	LOG_INF("Voice detection ready; microphone will start on Func2");
}

bool TflmApp::start(void)
{
	if (running_) {
		return true;
	}

	if (initState_ == InitState::NotInitialized) {
		init();
	}
	if (initState_ != InitState::Ready) {
		return false;
	}

	MODEL_ResetOutput();
	memset(&latest_, 0, sizeof(latest_));
	latest_.bestIndex = -1;
	latest_.detectedIndex = -1;
	resultPending_ = false;

	if (AUDIO_Start() != kStatus_Success) {
		return false;
	}

	running_ = true;
	return true;
}

void TflmApp::stop(void)
{
	if (!running_) {
		return;
	}

	running_ = false;
	AUDIO_Stop();
	MODEL_ResetOutput();
	resultPending_ = false;
}

bool TflmApp::process(void)
{
	if (!running_ || (initState_ != InitState::Ready)) {
		return false;
	}

	if (AUDIO_GetSpectralSample(s_inputFeatures, sizeof(s_inputFeatures)) !=
	    kStatus_Success) {
		LOG_ERR("Failed retrieving audio features");
		stop();
		return false;
	}

	if (MODEL_SetInputTensorData(s_inputFeatures, MFCC_BUFFER_SIZE) != kStatus_Success) {
		LOG_ERR("Failed preparing the model input tensor");
		stop();
		return false;
	}

	const int64_t startTimeUs = k_uptime_get() * 1000;
	if (MODEL_RunInference() != kStatus_Success) {
		LOG_ERR("Inference failed");
		stop();
		return false;
	}
	const int inferenceUs = (int)(k_uptime_get() * 1000 - startTimeUs);

	if (MODEL_ProcessOutput(outputData_, &outputDims_, outputType_, inferenceUs) !=
	    kStatus_Success) {
		LOG_ERR("Failed processing model output");
		stop();
		return false;
	}

	return true;
}

bool TflmApp::running(void) const
{
	return running_;
}

bool TflmApp::consumeStatus(Status *status)
{
	if ((status == nullptr) || !resultPending_) {
		return false;
	}

	*status = latest_;
	resultPending_ = false;
	return true;
}

void TflmApp::onResult(const model_result_t *result)
{
	if (result == nullptr) {
		return;
	}

	Status &status = tflmApp.latest_;
	status.detected = result->detected;
	status.detectedIndex = result->detectedIndex;
	status.detectedScore = result->detectedScore;
	status.bestIndex = result->bestIndex;
	status.bestScore = result->bestScore;
	status.peak = AUDIO_GetWindowPeakLevel();
	status.inferenceMs = result->inferenceMs;
	status.sequence = result->sequence;
	tflmApp.resultPending_ = true;
}

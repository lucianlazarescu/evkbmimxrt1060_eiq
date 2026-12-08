/*
 * Application wrapper around the eIQ TFLM keyword-spotting pipeline.
 */

#include "tflm_app.h"

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/spinlock.h>

#include <string.h>

#if !defined(CONFIG_BOARD_NATIVE_SIM)
#include "audio.h"
#endif
#include "demo_info.h"
#include "kws_mfcc.hpp"
#include "labels.h"

LOG_MODULE_REGISTER(tflm_app, LOG_LEVEL_INF);

/*
 * Keyword-spotting thread. Lower priority than the LVGL (main) and touch
 * threads; the EDMA ring buffer absorbs any time it spends preempted.
 */
#define KWS_THREAD_STACK_SIZE	32768
#define KWS_THREAD_PRIORITY	5

K_THREAD_STACK_DEFINE(kws_thread_stack, KWS_THREAD_STACK_SIZE);
static struct k_thread kws_thread;

namespace {

TflmApp tflmApp;

float s_inputFeatures[MFCC_BUFFER_SIZE];

/* Protects TflmApp::latest_ / resultPending_ between the worker and the UI thread. */
struct k_spinlock s_statusLock;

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

#if !defined(CONFIG_BOARD_NATIVE_SIM)
	DEMO_PrintInfo();
#endif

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

extern "C" {

static void kws_thread_entry(void *arg1, void *arg2, void *arg3)
{
	ARG_UNUSED(arg1);
	ARG_UNUSED(arg2);
	ARG_UNUSED(arg3);

	TflmApp::instance().workerLoop();
}

} /* extern "C" */

bool TflmApp::start(void)
{
	if (started_) {
		return true;
	}

	if (initState_ == InitState::NotInitialized) {
		init();
	}
	if (initState_ != InitState::Ready) {
		return false;
	}

	MODEL_ResetOutput();

	k_spinlock_key_t key = k_spin_lock(&s_statusLock);

	memset(&latest_, 0, sizeof(latest_));
	latest_.bestIndex = -1;
	latest_.detectedIndex = -1;
	resultPending_ = false;
	k_spin_unlock(&s_statusLock, key);

#if !defined(CONFIG_BOARD_NATIVE_SIM)
	if (AUDIO_Start() != kStatus_Success) {
		return false;
	}
#endif

	running_ = true;
	started_ = true;

	k_thread_create(&kws_thread, kws_thread_stack, K_THREAD_STACK_SIZEOF(kws_thread_stack),
			kws_thread_entry, NULL, NULL, NULL, K_PRIO_PREEMPT(KWS_THREAD_PRIORITY), 0,
			K_NO_WAIT);
	k_thread_name_set(&kws_thread, "kws");
	return true;
}

void TflmApp::stop(void)
{
	if (!started_) {
		return;
	}

	/* Let the worker leave AUDIO_GetSpectralSample(), wait for it, then release the hardware. */
	LOG_INF("Stopping keyword spotting");
	running_ = false;
#if !defined(CONFIG_BOARD_NATIVE_SIM)
	AUDIO_RequestAbort();
#endif
	if (k_thread_join(&kws_thread, K_MSEC(3000)) != 0) {
		/* Never freeze the UI on a stuck worker. */
		LOG_WRN("Keyword-spotting thread did not stop in time; aborting it");
		k_thread_abort(&kws_thread);
	}

#if !defined(CONFIG_BOARD_NATIVE_SIM)
	AUDIO_Stop();
#endif
	LOG_INF("Keyword spotting stopped");
	MODEL_ResetOutput();

	k_spinlock_key_t key = k_spin_lock(&s_statusLock);

	resultPending_ = false;
	k_spin_unlock(&s_statusLock, key);

	started_ = false;
}

void TflmApp::workerLoop(void)
{
	LOG_INF("Keyword-spotting thread started");

	while (running_) {
		if (!runOnce()) {
			running_ = false;
			break;
		}
	}

	LOG_INF("Keyword-spotting thread finished");
}

bool TflmApp::runOnce(void)
{
#if !defined(CONFIG_BOARD_NATIVE_SIM)
	if (AUDIO_GetSpectralSample(s_inputFeatures, sizeof(s_inputFeatures)) !=
	    kStatus_Success) {
		if (running_) {
			LOG_ERR("Failed retrieving audio features");
		}
		return false;
	}
#else
	memset(s_inputFeatures, 0, sizeof(s_inputFeatures));
	k_msleep(20);
#endif

	if (MODEL_SetInputTensorData(s_inputFeatures, MFCC_BUFFER_SIZE) != kStatus_Success) {
		LOG_ERR("Failed preparing the model input tensor");
		return false;
	}

	const uint32_t startCycles = k_cycle_get_32();
#if defined(CONFIG_THREAD_RUNTIME_STATS)
	k_thread_runtime_stats_t cpuBefore = {};

	(void)k_thread_runtime_stats_get(&kws_thread, &cpuBefore);
#endif

	if (MODEL_RunInference() != kStatus_Success) {
		LOG_ERR("Inference failed");
		return false;
	}

	const int inferenceUs = (int)k_cyc_to_us_floor32(k_cycle_get_32() - startCycles);
#if defined(CONFIG_THREAD_RUNTIME_STATS)
	k_thread_runtime_stats_t cpuAfter = {};

	(void)k_thread_runtime_stats_get(&kws_thread, &cpuAfter);

	/* Wall time includes preemption by the UI/touch threads; CPU time does not. */
	static uint32_t s_timingLogCount;

	if ((s_timingLogCount++ % 5U) == 0U) {
		const int cpuUs = (int)k_cyc_to_us_floor64(cpuAfter.execution_cycles -
							   cpuBefore.execution_cycles);

		LOG_INF("Inference: wall=%d ms, CPU=%d ms", inferenceUs / 1000, cpuUs / 1000);
	}
#else
	static uint32_t s_timingLogCount;

	if ((s_timingLogCount++ % 5U) == 0U) {
		LOG_INF("Inference: wall=%d ms", inferenceUs / 1000);
	}
#endif

	if (MODEL_ProcessOutput(outputData_, &outputDims_, outputType_, inferenceUs) !=
	    kStatus_Success) {
		LOG_ERR("Failed processing model output");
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
	bool pending;

	if (status == nullptr) {
		return false;
	}

	k_spinlock_key_t key = k_spin_lock(&s_statusLock);

	pending = resultPending_;
	if (pending) {
		*status = latest_;
		resultPending_ = false;
	}
	k_spin_unlock(&s_statusLock, key);

	return pending;
}

void TflmApp::onResult(const model_result_t *result)
{
	if (result == nullptr) {
		return;
	}

	/* Read the audio level before taking the lock: it is only a plain load. */
#if !defined(CONFIG_BOARD_NATIVE_SIM)
	const uint16_t peak = AUDIO_GetWindowPeakLevel();
#else
	const uint16_t peak = 0U;
#endif
	k_spinlock_key_t key = k_spin_lock(&s_statusLock);
	Status &status = tflmApp.latest_;

	status.detected = result->detected;
	status.detectedIndex = result->detectedIndex;
	status.detectedScore = result->detectedScore;
	status.bestIndex = result->bestIndex;
	status.bestScore = result->bestScore;
	status.peak = peak;
	status.inferenceMs = result->inferenceMs;
	status.sequence = result->sequence;
	tflmApp.resultPending_ = true;
	k_spin_unlock(&s_statusLock, key);
}

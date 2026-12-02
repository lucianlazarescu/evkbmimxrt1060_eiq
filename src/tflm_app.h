/*
 * Application wrapper around the eIQ TFLM keyword-spotting pipeline.
 *
 * Both the model and microphone hardware are initialized only when Func2 is
 * opened. Capture, MFCC and inference run in a dedicated thread so the
 * main/LVGL loop is never blocked waiting for audio. The UI only calls
 * start(), stop(), running() and consumeStatus(); camera and audio are still
 * never active at the same time.
 */

#ifndef TFLM_APP_H_
#define TFLM_APP_H_

#include <stdbool.h>
#include <stdint.h>

#include "model.h"
#include "output_postproc.h"

class TflmApp {
public:
	struct Status {
		bool detected;
		int detectedIndex;
		float detectedScore;
		int bestIndex;
		float bestScore;
		uint16_t peak;
		int inferenceMs;
		uint32_t sequence;
	};

	TflmApp() = default;

	static TflmApp &instance();

	/** Prepare TFLM and install the result callback. Does not touch audio hardware. */
	void init();

	/** Claim the microphone and start the keyword-spotting thread. */
	bool start();

	/** Stop the thread, release the microphone and reset inference state. */
	void stop();

	/** True while the keyword-spotting thread is running. */
	bool running() const;

	/** Copy the newest published result for the UI. Safe from any thread. */
	bool consumeStatus(Status *status);

	static const char *label(int index);

	/* Internal: C callback trampoline target (runs in the keyword-spotting thread). */
	static void onResult(const model_result_t *result);

	/* Internal: body of the keyword-spotting thread. */
	void workerLoop();

private:
	enum class InitState {
		NotInitialized,
		Ready,
		Failed,
	};

	/** One capture + MFCC + inference + post-processing step. */
	bool runOnce();

	InitState initState_;
	bool started_;			/* hardware claimed and thread created */
	volatile bool running_;		/* worker should keep going */
	bool resultPending_;		/* guarded by the status lock */
	Status latest_;			/* guarded by the status lock */
	tensor_dims_t outputDims_;
	tensor_type_t outputType_;
	uint8_t *outputData_;
};

#endif /* TFLM_APP_H_ */

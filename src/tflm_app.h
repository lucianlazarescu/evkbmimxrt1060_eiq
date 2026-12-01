/*
 * Application wrapper around the eIQ TFLM keyword-spotting pipeline.
 *
 * Both the model and microphone hardware are initialized only when Func2 is
 * opened. A single inference step is driven from the main/LVGL loop so camera
 * and audio are never active at the same time.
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

	/** Claim the microphone and start keyword spotting. */
	bool start();

	/** Release the microphone and reset inference state. */
	void stop();

	/** Run one audio/inference window. Safe to call while stopped. */
	bool process();

	bool running() const;

	/** Copy the newest published result for the UI. */
	bool consumeStatus(Status *status);

	static const char *label(int index);

	/* Internal: C callback trampoline target. */
	static void onResult(const model_result_t *result);

private:

	enum class InitState {
		NotInitialized,
		Ready,
		Failed,
	};

	InitState initState_;
	bool running_;
	bool resultPending_;
	Status latest_;
	tensor_dims_t outputDims_;
	tensor_type_t outputType_;
	uint8_t *outputData_;
};

#endif /* TFLM_APP_H_ */

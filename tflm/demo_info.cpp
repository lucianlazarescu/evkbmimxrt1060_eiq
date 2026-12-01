/*
 * Copyright 2021-2022 NXP
 * All rights reserved.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "demo_info.h"

#include <zephyr/logging/log.h>

#include "model.h"

LOG_MODULE_REGISTER(tflm_demo_info, LOG_LEVEL_INF);

void DEMO_PrintInfo(void)
{
	LOG_INF("%s example using a %s model", EXAMPLE_NAME, FRAMEWORK_NAME);
	LOG_INF("Detection threshold: %d%%", DETECTION_TRESHOLD);
	LOG_INF("Prediction averaging window: %d inference outputs", DETECTION_AVERAGING_WINDOW);
	LOG_INF("Model: %s", MODEL_GetModelName());
}

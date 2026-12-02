/*
 * Copyright 2021 NXP
 * All rights reserved.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _DEMO_CONFIG_H_
#define _DEMO_CONFIG_H_

#define EXAMPLE_NAME       "Keyword spotting"
#define FRAMEWORK_NAME     "TensorFlow Lite Micro"
/*
 * Inference now advances every 320 ms (8 audio blocks), not every 80 ms, so a
 * short word is only inside the 1 s window for 1-2 inferences. Average fewer
 * outputs and use a lower threshold than the original 90% / 3 values.
 */
#define DETECTION_TRESHOLD 70
#define DETECTION_AVERAGING_WINDOW 2
#define NUM_RESULTS        1
#define DEMO_VERBOSE       false
#define EOL                "\r\n"

#endif // _DEMO_CONFIG_H_

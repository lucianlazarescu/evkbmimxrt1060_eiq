/*
 * Copyright 2020-2022 NXP
 * All rights reserved.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef _EIQ_MICRO_CONF_H_
#define _EIQ_MICRO_CONF_H_

#include <stdint.h>

#if !defined(CONFIG_BOARD_NATIVE_SIM)
#include "fsl_common.h"
#include "fsl_sai.h"
#define DEMO_SAI                SAI1
#define DEMO_SAI_CHANNEL        (0U)
#define DEMO_AUDIO_BIT_WIDTH    kSAI_WordWidth16bits
#endif


/* Audio capture format. */
#define DEMO_AUDIO_SAMPLE_RATE  16000U
#define DEMO_AUDIO_DATA_CHANNEL (1U)

/*
 * 40 ms @ 16 kHz, 16-bit mono per block (25 blocks/s). The EDMA keeps 3 blocks
 * in flight, so the consumer can hold at most BUFFER_NUM - 3 completed blocks.
 */
#define BUFFER_SIZE             (640U * 2U)
#define BUFFER_NUM              (12U)

#endif /* _EIQ_MICRO_CONF_H_ */

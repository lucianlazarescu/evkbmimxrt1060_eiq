# Copyright 2026 NXP
# SPDX-License-Identifier: BSD-3-Clause

zephyr_library_named(tflm_audio)

zephyr_library_sources(
	kws_mfcc.cpp
	mfcc.cpp
)

target_include_directories(tflm_audio PUBLIC
	.
	${ZEPHYR_BASE}/../modules/lib/cmsis-dsp/Include
)

# Copyright 2026 NXP
# SPDX-License-Identifier: BSD-3-Clause
	
zephyr_library_named(tflm_audio)

zephyr_library_sources(
	mfcc.cpp
	kws_mfcc.cpp
)

target_include_directories(tflm_audio PUBLIC
	${CMAKE_CURRENT_SOURCE_DIR}
	${CMAKE_CURRENT_SOURCE_DIR}/../model
	${CMAKE_CURRENT_SOURCE_DIR}/../audio
)

target_link_libraries(tflm_audio PUBLIC model)
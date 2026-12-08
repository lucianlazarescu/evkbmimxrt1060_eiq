# Copyright 2026 NXP
# SPDX-License-Identifier: BSD-3-Clause

zephyr_library_named(tflm)

zephyr_library_sources(
	model.cpp
)

target_include_directories(tflm PUBLIC
	${CMAKE_CURRENT_SOURCE_DIR}
	${CMAKE_CURRENT_SOURCE_DIR}/../model
	${CMAKE_CURRENT_SOURCE_DIR}/../audio
)
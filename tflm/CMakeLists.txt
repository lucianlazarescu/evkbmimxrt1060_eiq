# Copyright 2026 NXP
# SPDX-License-Identifier: BSD-3-Clause

zephyr_library_named(tflm)

zephyr_library_sources(
	model.cpp
)

if(NOT CONFIG_BOARD_NATIVE_SIM)
	zephyr_library_sources(
		demo_info.cpp
		debug_log.cpp
	)
endif()


zephyr_library_include_directories(
	.
	${CMAKE_CURRENT_SOURCE_DIR}/../model
	${CMAKE_CURRENT_SOURCE_DIR}/../audio
)

add_dependencies(tflm zephyr_generated_headers)
target_link_libraries(tflm PUBLIC model)
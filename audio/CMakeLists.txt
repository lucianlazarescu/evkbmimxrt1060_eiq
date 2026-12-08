# Copyright 2026 NXP
# SPDX-License-Identifier: BSD-3-Clause

zephyr_library_named(audio)

zephyr_library_include_directories(
	.
	${CMAKE_CURRENT_SOURCE_DIR}/../model
	${CMAKE_CURRENT_SOURCE_DIR}/../tflm_audio
)

if(CONFIG_BOARD_NATIVE_SIM)
	zephyr_library_sources(
		audio_load.cpp
		eiq_micro_native.cpp	
	)
else()
	set(_nxp_hal_root "${ZEPHYR_BASE}/../modules/hal/nxp/mcux/mcux-sdk-ng")
	if(DEFINED ENV{NXP_ZEPHYR_HAL_ROOT} AND NOT "$ENV{NXP_ZEPHYR_HAL_ROOT}" STREQUAL "")
		set(_nxp_hal_root "$ENV{NXP_ZEPHYR_HAL_ROOT}")
	endif()

	zephyr_library_sources(
		audio_load.cpp
		eiq_micro.cpp
		${_nxp_hal_root}/drivers/sai/fsl_sai.c
	)

	zephyr_library_include_directories(
		${_nxp_hal_root}/drivers/common
		${_nxp_hal_root}/drivers/sai
		${_nxp_hal_root}/drivers/lpi2c
		${_nxp_hal_root}/devices/RT/RT1060/MIMXRT1062
		${_nxp_hal_root}/devices/RT/RT1060/MIMXRT1062/drivers
		${ZEPHYR_BASE}/../modules/lib/cmsis-dsp/Include
	)
endif()

target_link_libraries(audio PUBLIC model tflm_audio)
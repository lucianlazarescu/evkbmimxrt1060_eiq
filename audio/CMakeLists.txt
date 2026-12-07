# Copyright 2026 NXP
# SPDX-License-Identifier: BSD-3-Clause

zephyr_library_named(audio)

zephyr_library_include_directories(
	.
	${CMAKE_CURRENT_SOURCE_DIR}/../model
	${CMAKE_CURRENT_SOURCE_DIR}/../tflm_audio
)

if(NOT CONFIG_BOARD_NATIVE_SIM)
	set(NXP_SDK_ROOT
		"D:/nxp/MIMXRT1060-EVKB_env/mcuxsdk/mcuxsdk"
		CACHE PATH "NXP MCUXpresso SDK root")
	set(NXP_ZEPHYR_HAL_ROOT
		"D:/nxp/zephyrproject/modules/hal/nxp/mcux/mcux-sdk-ng"
		CACHE PATH "Zephyr NXP HAL root")

	zephyr_library_sources(
		audio_load.cpp
		eiq_micro.cpp

		${NXP_ZEPHYR_HAL_ROOT}/drivers/sai/fsl_sai.c
	)

	zephyr_library_include_directories(
		${NXP_ZEPHYR_HAL_ROOT}/drivers/common
		${NXP_ZEPHYR_HAL_ROOT}/drivers/sai
		${NXP_ZEPHYR_HAL_ROOT}/drivers/lpi2c
		${NXP_ZEPHYR_HAL_ROOT}/devices/RT/RT1060/MIMXRT1062
		${NXP_ZEPHYR_HAL_ROOT}/devices/RT/RT1060/MIMXRT1062/drivers
		${ZEPHYR_BASE}/../modules/lib/cmsis-dsp/Include
	)
else()
	zephyr_library_sources(
		native_sim_stub.c
	)
endif()

target_link_libraries(audio PUBLIC model tflm_audio)
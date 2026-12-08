# Copyright 2026 NXP
# SPDX-License-Identifier: BSD-3-Clause

cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(evkbmimxrt1060_eiq)

add_subdirectory(model)
add_subdirectory(tflm)
add_subdirectory(tflm_audio)
add_subdirectory(audio)

target_sources(app PRIVATE
	src/main.cpp
	src/fota_ui.cpp
	src/tflm_app.cpp
	src/app_settings.cpp
	src/camera_preview.cpp
	src/touch_cal_screen.cpp
	src/resistive_touch.cpp
)

target_include_directories(app PRIVATE
	src
	model
	tflm
	tflm_audio
	audio
)

foreach(helper_lib audio tflm tflm_audio model)
	if(TARGET ${helper_lib})
		add_dependencies(${helper_lib} zephyr_generated_headers)
	endif()
endforeach()
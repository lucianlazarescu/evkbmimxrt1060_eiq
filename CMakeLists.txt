# Copyright 2026 NXP
# SPDX-License-Identifier: BSD-3-Clause

cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(evkbmimxrt1060_eiq)

set(_nxp_tflm_root
	"/mnt/d/nxp/MIMXRT1060-EVKB_env/mcuxsdk/mcuxsdk/middleware/eiq/tensorflow-lite")

zephyr_include_directories(
	${_nxp_tflm_root}
	${_nxp_tflm_root}/tensorflow/lite/experimental/microfrontend/lib
	${_nxp_tflm_root}/third_party/fft2d
	${_nxp_tflm_root}/third_party/flatbuffers/include
	${_nxp_tflm_root}/third_party/gemmlowp
	${_nxp_tflm_root}/third_party/kissfft
	${_nxp_tflm_root}/third_party/ruy	
)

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

target_link_libraries(app PRIVATE
	audio
	tflm_audio
	tflm
	model
)
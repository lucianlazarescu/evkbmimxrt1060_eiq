# Copyright 2026 NXP
# SPDX-License-Identifier: BSD-3-Clause

set(_nxp_tflm_root
	"/mnt/d/nxp/MIMXRT1060-EVKB_env/mcuxsdk/mcuxsdk/middleware/eiq/tensorflow-lite")
	
zephyr_library_named(tflm_audio)

zephyr_library_sources(
	mfcc.cpp
	kws_mfcc.cpp
)

target_include_directories(tflm_audio PUBLIC
	${CMAKE_CURRENT_SOURCE_DIR}
	${CMAKE_CURRENT_SOURCE_DIR}/../model
	${CMAKE_CURRENT_SOURCE_DIR}/../audio
	${_nxp_tflm_root}/tensorflow/lite/experimental/microfrontend/lib
	${_nxp_tflm_root}/third_party/fft2d	
)

target_link_libraries(tflm_audio PUBLIC model)
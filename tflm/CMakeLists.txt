# Copyright 2026 NXP
# SPDX-License-Identifier: BSD-3-Clause

set(_nxp_tflm_root
	"/mnt/d/nxp/MIMXRT1060-EVKB_env/mcuxsdk/mcuxsdk/middleware/eiq/tensorflow-lite")
	
zephyr_library_named(tflm)

zephyr_library_sources(
	model.cpp
)

zephyr_library_include_directories(
	.
	${CMAKE_CURRENT_SOURCE_DIR}/../model
	${CMAKE_CURRENT_SOURCE_DIR}/../audio
)

target_include_directories(tflm PUBLIC
	${_nxp_tflm_root}
	${_nxp_tflm_root}/tensorflow/lite/experimental/microfrontend/lib
	${_nxp_tflm_root}/third_party/fft2d
	${_nxp_tflm_root}/third_party/flatbuffers/include
	${_nxp_tflm_root}/third_party/gemmlowp
	${_nxp_tflm_root}/third_party/kissfft
	${_nxp_tflm_root}/third_party/ruy
)

add_dependencies(tflm zephyr_generated_headers)
target_link_libraries(tflm PUBLIC model)
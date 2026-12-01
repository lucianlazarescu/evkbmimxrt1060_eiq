# Copyright 2026 NXP
# SPDX-License-Identifier: BSD-3-Clause

# NXP eIQ TFLM ships as a prebuilt CM7 GCC archive for the RT1060.
set(TFLM_MIDDLEWARE_ROOT
    "D:/nxp/MIMXRT1060-EVKB_env/mcuxsdk/mcuxsdk/middleware/eiq/tensorflow-lite"
    CACHE PATH "NXP eIQ TensorFlow Lite Micro middleware root")

zephyr_library_named(tflm)

zephyr_library_sources(
	model.cpp
	demo_info.cpp
	debug_log.cpp
)

target_include_directories(tflm PUBLIC
	.
	${TFLM_MIDDLEWARE_ROOT}
	${TFLM_MIDDLEWARE_ROOT}/third_party/flatbuffers/include
	${TFLM_MIDDLEWARE_ROOT}/third_party/gemmlowp
	${TFLM_MIDDLEWARE_ROOT}/third_party/kissfft
	${TFLM_MIDDLEWARE_ROOT}/third_party/ruy
	${CMAKE_CURRENT_SOURCE_DIR}/../model
)
target_link_libraries(tflm PUBLIC
	model
)

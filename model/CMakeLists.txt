# Copyright 2026 NXP
# SPDX-License-Identifier: BSD-3-Clause

set(TFLM_MIDDLEWARE_ROOT
    "D:/nxp/MIMXRT1060-EVKB_env/mcuxsdk/mcuxsdk/middleware/eiq/tensorflow-lite"
    CACHE PATH "NXP eIQ TensorFlow Lite Micro middleware root")

zephyr_library_named(model)

zephyr_library_sources(
	get_top_n.cpp
	model_ds_cnn_ops_micro.cpp
	output_postproc.cpp
)

zephyr_library_include_directories(
	.
)

target_include_directories(model PUBLIC
	${TFLM_MIDDLEWARE_ROOT}
	${TFLM_MIDDLEWARE_ROOT}/third_party/flatbuffers/include
	${TFLM_MIDDLEWARE_ROOT}/third_party/gemmlowp
	${TFLM_MIDDLEWARE_ROOT}/third_party/kissfft
	${TFLM_MIDDLEWARE_ROOT}/third_party/ruy
)

target_link_libraries(model PUBLIC
	-Wl,--whole-archive
	"${TFLM_MIDDLEWARE_ROOT}/lib/cm7/armgcc/libtflm.a"
	-Wl,--no-whole-archive
)

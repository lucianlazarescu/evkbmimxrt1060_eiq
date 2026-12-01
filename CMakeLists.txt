# Copyright (c) 2026 Espressif Systems (Shanghai) Co., Ltd.
# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.28.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(evkbmimxrt1060_eiq)

# NXP's prebuilt libtflm.a is compiled with the static-memory (micro) ABI.
# Keep every wrapper source on the same TfLiteTensor/TfLiteNode layout.
add_compile_definitions(TF_LITE_STATIC_MEMORY)

target_sources(app PRIVATE
	src/main.cpp
	src/app_settings.cpp
	src/fota_ui.cpp
	src/resistive_touch.cpp
	src/touch_cal_screen.cpp
	src/camera_preview.cpp
	src/tflm_app.cpp
	tflm/debug_log.cpp
)
target_include_directories(app PRIVATE
	src
	audio
	tflm
	tflm_audio
	model
	${ZEPHYR_BASE}/../modules/lib/cmsis-dsp/Include
)

add_subdirectory(audio)
add_subdirectory(tflm)
add_subdirectory(tflm_audio)
add_subdirectory(model)

target_link_libraries(app PRIVATE audio tflm model tflm_audio)

# These helper libraries are created in application mode, so they are not in
# Zephyr's library list that normally receives the generated-header dependency.
# Without this, a parallel rebuild can compile them before offsets.h /
# heap_constants.h exist.
foreach(helper_lib audio tflm tflm_audio model)
  add_dependencies(${helper_lib} zephyr_generated_headers)
endforeach()


if(CONFIG_FOTA_HTTP_TLS)
  set(gen_dir ${ZEPHYR_BINARY_DIR}/include/generated/)
  generate_inc_file_for_target(app src/ca_cert.pem ${gen_dir}/ca_cert.pem.inc)
endif()

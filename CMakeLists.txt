# Copyright 2026 NXP
# SPDX-License-Identifier: BSD-3-Clause

cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(evkbmimxrt1060_eiq)

if(CONFIG_BOARD_NATIVE_SIM AND CONFIG_FLASH_SIMULATOR)
  set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -D_FILE_OFFSET_BITS=64")
  if(TARGET drivers__flash)
    target_compile_definitions(drivers__flash PRIVATE _FILE_OFFSET_BITS=64)
  endif()
endif()

set(_nxp_tflm_root
	"/mnt/d/nxp/MIMXRT1060-EVKB_env/mcuxsdk/mcuxsdk/middleware/eiq/tensorflow-lite")
set(_nxp_micro "${_nxp_tflm_root}/tensorflow/lite/micro")
set(_nxp_kernels "${_nxp_micro}/kernels")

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
if(CONFIG_BOARD_NATIVE_SIM AND CONFIG_FLASH_SIMULATOR)
  add_subdirectory(native_sim)
endif()

target_sources(app PRIVATE
	src/main.cpp
	src/fota_ui.cpp
	src/tflm_app.cpp
	src/app_settings.cpp
	src/camera_preview.cpp
	src/touch_cal_screen.cpp
	src/resistive_touch.cpp
	# Microfrontend & FFT2D
	${_nxp_tflm_root}/tensorflow/lite/experimental/microfrontend/lib/fft.cpp
	${_nxp_tflm_root}/third_party/fft2d/fftsg.c
	# TFLM core & api
	${_nxp_tflm_root}/tensorflow/lite/core/api/flatbuffer_conversions.cpp
	${_nxp_tflm_root}/tensorflow/lite/core/api/tensor_utils.cpp
	${_nxp_tflm_root}/tensorflow/lite/core/c/common.cpp
	${_nxp_tflm_root}/tensorflow/lite/kernels/internal/quantization_util.cpp
	${_nxp_tflm_root}/tensorflow/lite/kernels/internal/tensor_utils.cpp
	${_nxp_tflm_root}/tensorflow/compiler/mlir/lite/core/api/error_reporter.cpp
	${_nxp_tflm_root}/tensorflow/compiler/mlir/lite/schema/schema_utils.cpp
	${_nxp_tflm_root}/tensorflow/lite/kernels/internal/common.cpp
	${_nxp_tflm_root}/tensorflow/lite/kernels/kernel_util.cpp
	${_nxp_tflm_root}/tensorflow/lite/kernels/internal/reference/portable_tensor_utils.cpp
	${_nxp_tflm_root}/tensorflow/lite/kernels/internal/portable_tensor_utils.cpp	
	# TFLM micro runtime
	${_nxp_micro}/flatbuffer_utils.cpp
	${_nxp_micro}/hexdump.cpp
	${_nxp_micro}/memory_helpers.cpp
	${_nxp_micro}/micro_allocation_info.cpp
	${_nxp_micro}/micro_allocator.cpp
	${_nxp_micro}/micro_context.cpp
	${_nxp_micro}/micro_interpreter.cpp
	${_nxp_micro}/micro_interpreter_context.cpp
	${_nxp_micro}/micro_interpreter_graph.cpp
	${_nxp_micro}/micro_log.cpp
	${_nxp_micro}/micro_op_resolver.cpp
	${_nxp_micro}/micro_profiler.cpp
	${_nxp_micro}/micro_resource_variable.cpp
	${_nxp_micro}/micro_time.cpp
	${_nxp_micro}/micro_utils.cpp
	${_nxp_micro}/recording_micro_allocator.cpp
	${_nxp_micro}/system_setup.cpp
	# Arena allocator, memory planner, tflite_bridge
	${_nxp_micro}/arena_allocator/non_persistent_arena_buffer_allocator.cpp
	${_nxp_micro}/arena_allocator/persistent_arena_buffer_allocator.cpp
	${_nxp_micro}/arena_allocator/recording_single_arena_buffer_allocator.cpp
	${_nxp_micro}/arena_allocator/single_arena_buffer_allocator.cpp
	${_nxp_micro}/memory_planner/greedy_memory_planner.cpp
	${_nxp_micro}/memory_planner/linear_memory_planner.cpp
	${_nxp_micro}/memory_planner/non_persistent_buffer_planner_shim.cpp
	${_nxp_micro}/tflite_bridge/flatbuffer_conversions_bridge.cpp
	${_nxp_micro}/tflite_bridge/micro_error_reporter.cpp
	# Reference kernels for DS-CNN ops
	${_nxp_kernels}/conv.cpp
	${_nxp_kernels}/conv_common.cpp
	${_nxp_kernels}/depthwise_conv.cpp
	${_nxp_kernels}/depthwise_conv_common.cpp
	${_nxp_kernels}/dequantize.cpp
	${_nxp_kernels}/dequantize_common.cpp
	${_nxp_kernels}/fully_connected.cpp
	${_nxp_kernels}/fully_connected_common.cpp
	${_nxp_kernels}/kernel_util.cpp
	${_nxp_kernels}/pooling.cpp
	${_nxp_kernels}/pooling_common.cpp
	${_nxp_kernels}/quantize.cpp
	${_nxp_kernels}/quantize_common.cpp
	${_nxp_kernels}/reshape.cpp
	${_nxp_kernels}/reshape_common.cpp
	${_nxp_kernels}/softmax.cpp
	${_nxp_kernels}/softmax_common.cpp
)

target_include_directories(app PRIVATE
	src
	model
	tflm
	tflm_audio
	audio
)

if(CONFIG_BOARD_NATIVE_SIM AND CONFIG_FLASH_SIMULATOR)
	target_include_directories(app PRIVATE native_sim)
endif()

target_link_libraries(app PRIVATE
	audio
	tflm_audio
	tflm
	model
)

if(CONFIG_BOARD_NATIVE_SIM AND CONFIG_FLASH_SIMULATOR)
	target_link_libraries(app PRIVATE app_native_sim)
endif()
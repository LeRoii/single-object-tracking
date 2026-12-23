cmake_minimum_required(VERSION 3.13)
project(nanotrack_v3 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(CTest)
find_package(Threads REQUIRED)

option(ENABLE_RKNN_RUNTIME "Build the RKNN/OpenCV runtime executable" OFF)
option(BUILD_ANNOTATION_TOOLS "Build host-only annotation tools" OFF)
option(BUILD_A8_ADAPTER_TESTS "Build host A8 adapter tests with OpenCV and SDK headers" OFF)
set(A8_SDK_INCLUDE_DIR "" CACHE PATH "Directory containing A8 native-lib.h")

if(BUILD_ANNOTATION_TOOLS)
  find_package(OpenCV REQUIRED COMPONENTS core imgproc imgcodecs videoio tracking)
  add_library(nanotrack_bidirectional_annotation
    src/bidirectional_annotation.cpp
  )
  target_include_directories(nanotrack_bidirectional_annotation
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include ${OpenCV_INCLUDE_DIRS}
  )
  target_link_libraries(nanotrack_bidirectional_annotation
    PUBLIC nanotrack_math ${OpenCV_LIBS}
  )
  target_compile_options(nanotrack_bidirectional_annotation
    PRIVATE -Wall -Wextra -Wpedantic
  )

  add_executable(generate_bidirectional_candidates
    tools/generate_bidirectional_candidates.cpp
  )
  target_link_libraries(generate_bidirectional_candidates
    PRIVATE nanotrack_bidirectional_annotation ${OpenCV_LIBS}
  )
  target_compile_options(generate_bidirectional_candidates
    PRIVATE -Wall -Wextra -Wpedantic
  )
endif()

add_library(nanotrack_production_deployment_config src/production_deployment_config.cpp)
target_include_directories(nanotrack_production_deployment_config
  PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
)
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 9)
  target_link_libraries(nanotrack_production_deployment_config PUBLIC stdc++fs)
endif()
target_compile_options(nanotrack_production_deployment_config PRIVATE -Wall -Wextra -Wpedantic)

add_library(nanotrack_math src/tracker_math.cpp)
target_include_directories(nanotrack_math PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_options(nanotrack_math PRIVATE -Wall -Wextra -Wpedantic)

add_library(nanotrack_cli src/cli.cpp src/runtime_config.cpp)
target_include_directories(nanotrack_cli PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(nanotrack_cli PUBLIC nanotrack_math)
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 9)
  target_link_libraries(nanotrack_cli PUBLIC stdc++fs)
endif()
target_compile_options(nanotrack_cli PRIVATE -Wall -Wextra -Wpedantic)

add_library(nanotrack_interactive_control src/interactive_control.cpp)
target_include_directories(nanotrack_interactive_control
  PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_compile_options(nanotrack_interactive_control PRIVATE -Wall -Wextra -Wpedantic)

add_library(nanotrack_controller_support
  src/detector_track_identity.cpp
  src/adaptive_display_box.cpp
  src/controller_config.cpp
  src/long_term_controller.cpp
  src/vehicle_passage.cpp
  src/vehicle_end.cpp
  src/long_term_runtime.cpp
  src/long_term_types.cpp
  src/recent_safe_templates.cpp
  src/response_baseline.cpp
  src/recovery_candidates.cpp
  src/target_class.cpp
  src/motion_estimator.cpp
  src/occlusion_evidence.cpp
  src/tracking_log.cpp
)
target_include_directories(nanotrack_controller_support PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(nanotrack_controller_support PUBLIC nanotrack_math)
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 9)
  target_link_libraries(nanotrack_controller_support PUBLIC stdc++fs)
endif()
target_compile_options(nanotrack_controller_support PRIVATE -Wall -Wextra -Wpedantic)

add_library(nanotrack_debug_telemetry
  src/debug_telemetry.cpp
  src/interactive_debug_overlay.cpp
)
target_include_directories(nanotrack_debug_telemetry
  PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(nanotrack_debug_telemetry PUBLIC nanotrack_controller_support)
target_compile_options(nanotrack_debug_telemetry PRIVATE -Wall -Wextra -Wpedantic)

add_library(nanotrack_detector_adapter src/yolo_detector_adapter.cpp)
target_include_directories(nanotrack_detector_adapter PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(nanotrack_detector_adapter PUBLIC nanotrack_controller_support Threads::Threads)
target_compile_options(nanotrack_detector_adapter PRIVATE -Wall -Wextra -Wpedantic)

add_library(nanotrack_yolov8_postprocess src/yolov8_postprocess.cpp)
target_include_directories(nanotrack_yolov8_postprocess PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(nanotrack_yolov8_postprocess PUBLIC nanotrack_math)
target_compile_options(nanotrack_yolov8_postprocess PRIVATE -Wall -Wextra -Wpedantic)

add_library(nanotrack_sha256 src/sha256.cpp)
target_include_directories(nanotrack_sha256 PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_options(nanotrack_sha256 PRIVATE -Wall -Wextra -Wpedantic)

if(BUILD_TESTING)
  find_package(OpenCV QUIET COMPONENTS core imgproc video)
  if(OpenCV_FOUND)
    add_executable(test_native_geometry tests/test_native_geometry.cpp)
    target_include_directories(test_native_geometry PRIVATE ${OpenCV_INCLUDE_DIRS})
    target_link_libraries(test_native_geometry PRIVATE nanotrack_controller_support ${OpenCV_LIBS})
    add_test(NAME native_geometry COMMAND test_native_geometry)
  endif()
  if(BUILD_A8_ADAPTER_TESTS)
    find_package(OpenCV REQUIRED COMPONENTS core imgproc)
    if(NOT EXISTS "${A8_SDK_INCLUDE_DIR}/native-lib.h" OR
       NOT EXISTS "${RKNN_INCLUDE_DIR}/rknn_api.h")
      message(FATAL_ERROR "A8 tests require A8_SDK_INCLUDE_DIR and RKNN_INCLUDE_DIR")
    endif()
    foreach(tool test_fused_preprocess benchmark_fused_preprocess)
      if(tool STREQUAL "test_fused_preprocess")
        set(tool_source tests/test_fused_preprocess.cpp)
      else()
        set(tool_source tools/preprocess_experiment/benchmark.cpp)
      endif()
      add_executable(${tool} ${tool_source})
      target_include_directories(${tool} PRIVATE include adapters/a8 ${OpenCV_INCLUDE_DIRS})
      target_link_libraries(${tool} PRIVATE ${OpenCV_LIBS} Threads::Threads)
      target_compile_options(${tool} PRIVATE -O2 -Wall -Wextra)
    endforeach()
    add_test(NAME fused_preprocess COMMAND test_fused_preprocess)
    add_executable(replay_corner_consensus tools/corner_experiment/replay.cpp)
    target_include_directories(replay_corner_consensus PRIVATE ${OpenCV_INCLUDE_DIRS})
    target_link_libraries(replay_corner_consensus PRIVATE ${OpenCV_LIBS})
    target_compile_options(replay_corner_consensus PRIVATE -O2 -Wall -Wextra)
    add_executable(test_corner_consensus tests/test_corner_consensus.cpp)
    target_include_directories(test_corner_consensus PRIVATE ${OpenCV_INCLUDE_DIRS})
    target_link_libraries(test_corner_consensus PRIVATE ${OpenCV_LIBS})
    target_compile_options(test_corner_consensus PRIVATE -O2 -Wall -Wextra)
    add_test(NAME corner_consensus COMMAND test_corner_consensus)
    add_executable(analyze_corner_capture tools/analyze_corner_capture.cpp)
    target_include_directories(analyze_corner_capture PRIVATE ${OpenCV_INCLUDE_DIRS})
    target_link_libraries(analyze_corner_capture PRIVATE ${OpenCV_LIBS})
    add_test(NAME corner_analysis COMMAND analyze_corner_capture --self-test)
    add_executable(test_corner_capture tests/test_corner_capture.cpp)
    target_include_directories(test_corner_capture PRIVATE adapters/a8 ${OpenCV_INCLUDE_DIRS})
    target_link_libraries(test_corner_capture PRIVATE ${OpenCV_LIBS} Threads::Threads)
    add_test(NAME corner_capture COMMAND test_corner_capture)
    add_executable(test_a8_preprocess tests/test_a8_preprocess.cpp)
    target_include_directories(test_a8_preprocess PRIVATE include adapters/a8 ${OpenCV_INCLUDE_DIRS})
    target_link_libraries(test_a8_preprocess PRIVATE ${OpenCV_LIBS} Threads::Threads)
    target_compile_options(test_a8_preprocess PRIVATE -O2 -Wall -Wextra)
    add_test(NAME a8_preprocess COMMAND test_a8_preprocess)
    add_executable(test_a8_adapter tests/test_a8_adapter.cpp)
    target_include_directories(test_a8_adapter PRIVATE
      adapters/a8 ${A8_SDK_INCLUDE_DIR} ${RKNN_INCLUDE_DIR} ${OpenCV_INCLUDE_DIRS})
    target_link_libraries(test_a8_adapter PRIVATE nanotrack_controller_support ${OpenCV_LIBS})
    # Test the actual C callback with injected tracker/detector interfaces.
    # Uncalled production RKNN model factories are discarded, not mocked.
    target_compile_options(test_a8_adapter PRIVATE -O2 -Wall -Wextra -Wpedantic
      -ffunction-sections -fdata-sections)
    target_link_options(test_a8_adapter PRIVATE -Wl,--gc-sections)
    add_test(NAME a8_adapter COMMAND test_a8_adapter)
    add_executable(test_detector_profile tests/test_detector_profile.cpp)
    target_include_directories(test_detector_profile PRIVATE include ${RKNN_INCLUDE_DIR} ${OpenCV_INCLUDE_DIRS})
    target_link_libraries(test_detector_profile PRIVATE nanotrack_sha256 nanotrack_cli ${OpenCV_LIBS})
    target_compile_options(test_detector_profile PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME detector_profile COMMAND test_detector_profile)
    # This standalone host probe provides mock RKNN entry points. No SDK library.
    add_executable(road3_engine_probe EXCLUDE_FROM_ALL
      tests/road3_engine_probe.cpp src/yolo_rknn_engine.cpp)
    target_include_directories(road3_engine_probe PRIVATE include
      ${RKNN_INCLUDE_DIR} ${OpenCV_INCLUDE_DIRS})
    target_link_libraries(road3_engine_probe PRIVATE nanotrack_detector_adapter
      nanotrack_yolov8_postprocess nanotrack_sha256 ${OpenCV_LIBS})
    target_compile_options(road3_engine_probe PRIVATE -Wall -Wextra -Wpedantic)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
      find_package(Python3 REQUIRED COMPONENTS Interpreter)
      add_test(NAME a8_stop COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_a8_stop.py)
    endif()
  endif()
  add_executable(test_camera_search_motion tests/test_camera_search_motion.cpp)
  target_link_libraries(test_camera_search_motion PRIVATE nanotrack_controller_support)
  add_test(NAME camera_search_motion COMMAND test_camera_search_motion)
  add_executable(test_detector_track_identity tests/test_detector_track_identity.cpp)
  target_link_libraries(test_detector_track_identity PRIVATE nanotrack_controller_support)
  add_test(NAME detector_track_identity COMMAND test_detector_track_identity)
  if(BUILD_ANNOTATION_TOOLS)
    add_executable(test_bidirectional_annotation
      tests/test_bidirectional_annotation.cpp
    )
    target_link_libraries(test_bidirectional_annotation
      PRIVATE nanotrack_bidirectional_annotation ${OpenCV_LIBS}
    )
    add_test(NAME bidirectional_annotation COMMAND test_bidirectional_annotation)
  endif()

  add_executable(test_production_deployment_config tests/test_production_deployment_config.cpp)
  target_link_libraries(test_production_deployment_config PRIVATE nanotrack_production_deployment_config)
  add_test(NAME production_deployment_config COMMAND test_production_deployment_config)

  add_executable(test_occlusion_evidence tests/test_occlusion_evidence.cpp)
  target_link_libraries(test_occlusion_evidence PRIVATE nanotrack_controller_support)
  add_test(NAME occlusion_evidence COMMAND test_occlusion_evidence)

  add_executable(test_adaptive_display_box tests/test_adaptive_display_box.cpp)
  target_link_libraries(test_adaptive_display_box PRIVATE nanotrack_controller_support)
  add_test(NAME adaptive_display_box COMMAND test_adaptive_display_box)

  add_executable(test_target_class tests/test_target_class.cpp)
  target_link_libraries(test_target_class PRIVATE nanotrack_controller_support)
  add_test(NAME target_class COMMAND test_target_class)

  add_executable(test_tracker_math tests/test_tracker_math.cpp)
  target_link_libraries(test_tracker_math PRIVATE nanotrack_math)
  add_test(NAME tracker_math COMMAND test_tracker_math)

  add_executable(test_rknn_target tests/test_rknn_target.cpp)
  target_include_directories(test_rknn_target PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
  add_test(NAME rknn_target COMMAND test_rknn_target)

  add_executable(test_cli tests/test_cli.cpp)
  target_link_libraries(test_cli PRIVATE nanotrack_cli)
  target_compile_definitions(test_cli
    PRIVATE NANOTRACK_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
  )
  add_test(NAME cli COMMAND test_cli)

  add_executable(test_interactive_control tests/test_interactive_control.cpp)
  target_link_libraries(test_interactive_control PRIVATE nanotrack_interactive_control)
  add_test(NAME interactive_control COMMAND test_interactive_control)

  add_executable(test_controller_support tests/test_controller_support.cpp)
  target_link_libraries(test_controller_support PRIVATE nanotrack_controller_support)
  add_test(NAME controller_support COMMAND test_controller_support)

  add_executable(test_vehicle_passage tests/test_vehicle_passage.cpp)
  target_link_libraries(test_vehicle_passage PRIVATE nanotrack_controller_support)
  add_test(NAME vehicle_passage COMMAND test_vehicle_passage)

  add_executable(test_long_term_controller tests/test_long_term_controller.cpp)
  target_link_libraries(test_long_term_controller PRIVATE nanotrack_debug_telemetry)
  add_test(NAME long_term_controller COMMAND test_long_term_controller)

  add_executable(test_long_term_runtime tests/test_long_term_runtime.cpp)
  target_link_libraries(test_long_term_runtime PRIVATE nanotrack_controller_support)
  add_test(NAME long_term_runtime COMMAND test_long_term_runtime)

  add_executable(test_recent_safe_templates tests/test_recent_safe_templates.cpp)
  target_link_libraries(test_recent_safe_templates PRIVATE nanotrack_controller_support)
  add_test(NAME recent_safe_templates COMMAND test_recent_safe_templates)

  add_executable(test_response_baseline tests/test_response_baseline.cpp)
  target_link_libraries(test_response_baseline PRIVATE nanotrack_controller_support)
  add_test(NAME response_baseline COMMAND test_response_baseline)

  add_executable(test_recovery_candidates tests/test_recovery_candidates.cpp)
  target_link_libraries(test_recovery_candidates PRIVATE nanotrack_controller_support)
  add_test(NAME recovery_candidates COMMAND test_recovery_candidates)

  add_executable(test_tracking_log tests/test_tracking_log.cpp)
  target_link_libraries(test_tracking_log PRIVATE nanotrack_controller_support)
  add_test(NAME tracking_log COMMAND test_tracking_log)

  add_executable(test_debug_telemetry tests/test_debug_telemetry.cpp)
  target_link_libraries(test_debug_telemetry PRIVATE nanotrack_debug_telemetry)
  add_test(NAME debug_telemetry COMMAND test_debug_telemetry)

  add_executable(test_interactive_debug_overlay
    tests/test_interactive_debug_overlay.cpp
  )
  target_link_libraries(test_interactive_debug_overlay
    PRIVATE nanotrack_debug_telemetry
  )
  add_test(NAME interactive_debug_overlay COMMAND test_interactive_debug_overlay)

  add_executable(test_long_term_replay tests/test_long_term_replay.cpp)
  target_link_libraries(test_long_term_replay PRIVATE nanotrack_controller_support)
  add_test(NAME long_term_replay COMMAND test_long_term_replay)

  add_executable(test_yolo_detector_adapter tests/test_yolo_detector_adapter.cpp)
  target_link_libraries(test_yolo_detector_adapter PRIVATE nanotrack_detector_adapter)
  add_test(NAME yolo_detector_adapter COMMAND test_yolo_detector_adapter)

  add_executable(test_yolov8_postprocess tests/test_yolov8_postprocess.cpp)
  target_link_libraries(test_yolov8_postprocess PRIVATE nanotrack_yolov8_postprocess)
  add_test(NAME yolov8_postprocess COMMAND test_yolov8_postprocess)
  add_executable(road3_decoder_probe EXCLUDE_FROM_ALL tests/road3_decoder_probe.cpp)
  target_link_libraries(road3_decoder_probe PRIVATE nanotrack_yolov8_postprocess)
  target_compile_options(road3_decoder_probe PRIVATE -Wall -Wextra -Wpedantic)
  add_executable(road3_click_probe EXCLUDE_FROM_ALL tests/road3_click_probe.cpp)
  target_link_libraries(road3_click_probe PRIVATE nanotrack_controller_support)
  target_compile_options(road3_click_probe PRIVATE -Wall -Wextra -Wpedantic)

  add_executable(test_sha256 tests/test_sha256.cpp)
  target_link_libraries(test_sha256 PRIVATE nanotrack_sha256)
  if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 9)
    target_link_libraries(test_sha256 PRIVATE stdc++fs)
  endif()
  add_test(NAME sha256 COMMAND test_sha256)

  add_executable(test_scoped_cleanup tests/test_scoped_cleanup.cpp)
  target_include_directories(test_scoped_cleanup PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
  add_test(NAME scoped_cleanup COMMAND test_scoped_cleanup)

  add_test(
    NAME verify_board_schema
    COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_verify_board_schema.sh
            ${CMAKE_CURRENT_SOURCE_DIR}/scripts/verify_board.sh
  )
endif()

if(ENABLE_RKNN_RUNTIME)
  if(NOT DEFINED RKNN_INCLUDE_DIR OR NOT DEFINED RKNN_LIBRARY)
    message(FATAL_ERROR "Set RKNN_INCLUDE_DIR and RKNN_LIBRARY")
  endif()
  find_package(OpenCV REQUIRED COMPONENTS core imgproc video imgcodecs videoio highgui)
  add_library(nanotrack_runtime
    src/rknn_model.cpp
    src/nanotrack_v3.cpp
  )
  target_include_directories(nanotrack_runtime
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include ${RKNN_INCLUDE_DIR} ${OpenCV_INCLUDE_DIRS}
  )
  target_link_libraries(nanotrack_runtime PUBLIC nanotrack_controller_support ${RKNN_LIBRARY} ${OpenCV_LIBS} dl)
  target_compile_options(nanotrack_runtime PRIVATE -Wall -Wextra -Wpedantic)

  add_library(nanotrack_yolo_detector src/yolo_rknn_engine.cpp)
  target_include_directories(nanotrack_yolo_detector
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include ${RKNN_INCLUDE_DIR} ${OpenCV_INCLUDE_DIRS}
  )
  target_link_libraries(nanotrack_yolo_detector
    PUBLIC nanotrack_detector_adapter nanotrack_yolov8_postprocess
           nanotrack_sha256 ${RKNN_LIBRARY} ${OpenCV_LIBS} dl
  )
  if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 9)
    target_link_libraries(nanotrack_yolo_detector PUBLIC stdc++fs)
  endif()
  target_compile_options(nanotrack_yolo_detector PRIVATE -Wall -Wextra -Wpedantic)

  if(BUILD_TESTING)
    add_executable(test_phase_camera_motion tests/test_phase_camera_motion.cpp)
    target_include_directories(test_phase_camera_motion PRIVATE include ${OpenCV_INCLUDE_DIRS})
    target_link_libraries(test_phase_camera_motion PRIVATE ${OpenCV_LIBS})
    add_test(NAME phase_camera_motion COMMAND test_phase_camera_motion)
  endif()

  if(BUILD_TESTING AND BUILD_A8_ADAPTER_TESTS)
    include(tests/road3_rc1_offline.cmake)
    road3_add_offline("${CMAKE_CURRENT_SOURCE_DIR}" nanotrack_runtime nanotrack_yolo_detector)
  endif()

  add_executable(nanotrack_v3 src/main.cpp)
  target_link_libraries(nanotrack_v3
    PRIVATE nanotrack_cli nanotrack_runtime nanotrack_yolo_detector
            nanotrack_detector_adapter nanotrack_interactive_control
            nanotrack_debug_telemetry ${OpenCV_LIBS}
  )
  if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 9)
    target_link_libraries(nanotrack_v3 PRIVATE stdc++fs)
  endif()
  target_compile_options(nanotrack_v3 PRIVATE -Wall -Wextra -Wpedantic)

  add_executable(yolo_detector_smoke src/yolo_detector_smoke.cpp)
  target_link_libraries(yolo_detector_smoke
    PRIVATE nanotrack_yolo_detector ${OpenCV_LIBS}
  )
  target_compile_options(yolo_detector_smoke PRIVATE -Wall -Wextra -Wpedantic)

  add_executable(yolo_roi_replay src/yolo_roi_replay.cpp)
  target_link_libraries(yolo_roi_replay
    PRIVATE nanotrack_yolo_detector ${OpenCV_LIBS}
  )
  target_compile_options(yolo_roi_replay PRIVATE -Wall -Wextra -Wpedantic)

  add_executable(road3_roi_benchmark EXCLUDE_FROM_ALL tools/road3_roi_benchmark.cpp)
  target_link_libraries(road3_roi_benchmark PRIVATE nanotrack_yolo_detector ${OpenCV_LIBS})
  target_compile_options(road3_roi_benchmark PRIVATE -Wall -Wextra -Wpedantic)

  add_executable(road3_async_benchmark EXCLUDE_FROM_ALL tools/road3_async_benchmark.cpp)
  target_link_libraries(road3_async_benchmark PRIVATE nanotrack_runtime nanotrack_yolo_detector)
  target_compile_options(road3_async_benchmark PRIVATE -Wall -Wextra -Wpedantic)

  # Offline diagnostic only: this does not participate in recovery decisions.
  add_executable(nanotrack_reverse_probe tools/nanotrack_reverse_probe.cpp)
  target_link_libraries(nanotrack_reverse_probe PRIVATE nanotrack_runtime ${OpenCV_LIBS})
  target_compile_options(nanotrack_reverse_probe PRIVATE -Wall -Wextra -Wpedantic)

  add_executable(yolo_frame_replay tools/yolo_frame_replay.cpp)
  target_link_libraries(yolo_frame_replay PRIVATE nanotrack_yolo_detector ${OpenCV_LIBS})
  target_compile_options(yolo_frame_replay PRIVATE -Wall -Wextra -Wpedantic)
endif()

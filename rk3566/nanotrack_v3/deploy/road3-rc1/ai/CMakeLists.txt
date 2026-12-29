cmake_minimum_required(VERSION 3.16)
project(Road3Rc1AI LANGUAGES CXX)

# In an isolated SDK copy put the exported RC1 sources in ai_alg/road3.
# Retain the SDK include, sr_include and include_A6_A8 directories.
if(NOT PLATFORM_TYPE STREQUAL "A8")
  message(FATAL_ERROR "Road3-RC1 is for the A8 SDK only")
endif()
set(ROAD3_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/road3")
set(ROAD3_SOURCES
  adapters/a8/native-lib_impl.cpp
  src/adaptive_display_box.cpp
  src/controller_config.cpp
  src/detector_track_identity.cpp
  src/long_term_controller.cpp
  src/long_term_runtime.cpp
  src/long_term_types.cpp
  src/motion_estimator.cpp
  src/nanotrack_v3.cpp
  src/occlusion_evidence.cpp
  src/production_deployment_config.cpp
  src/recent_safe_templates.cpp
  src/recovery_candidates.cpp
  src/response_baseline.cpp
  src/rknn_model.cpp
  src/sha256.cpp
  src/target_class.cpp
  src/tracker_math.cpp
  src/tracking_log.cpp
  src/vehicle_end.cpp
  src/vehicle_passage.cpp
  src/yolo_detector_adapter.cpp
  src/yolo_rknn_engine.cpp
  src/yolov8_postprocess.cpp
)
list(TRANSFORM ROAD3_SOURCES PREPEND "${ROAD3_ROOT}/")
add_library(AI STATIC ${ROAD3_SOURCES})
set_target_properties(AI PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED YES CXX_EXTENSIONS NO)
target_compile_options(AI PRIVATE -O2 -Wall -Wextra -Wpedantic)
target_compile_definitions(AI PRIVATE AI_PLATFORM_NAME=A8 AI_PLATFORM_A8 NDEBUG)
target_include_directories(AI BEFORE PRIVATE
  "${ROAD3_ROOT}/include" "${ROAD3_ROOT}/adapters/a8"
  "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/sr_include"
  "${CMAKE_CURRENT_SOURCE_DIR}/include_A6_A8")
# appearance_history.hpp uses calcOpticalFlowPyrLK. Keep video ahead of
# imgproc/core for the SDK's static OpenCV link.
target_link_libraries(AI PUBLIC rknnrt pthread dl opencv_imgcodecs opencv_video opencv_imgproc opencv_core yaml-cpp spdlog)
install(TARGETS AI ARCHIVE DESTINATION bin)

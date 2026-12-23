cmake_minimum_required(VERSION 3.16)
project(road3_host_replay LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(CMAKE_CROSSCOMPILING OR NOT CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|amd64")
  message(FATAL_ERROR "This diagnostic is for the x86 host only")
endif()

# Use just the committed ONNX bridge. The controller, tracker, detector,
# preprocessing, geometry and diagnostic writers come from this source tree.
find_package(Git REQUIRED)
find_package(OpenCV REQUIRED COMPONENTS core imgproc video videoio)
find_package(Python3 3.10 EXACT COMPONENTS Development REQUIRED)
get_filename_component(nt "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
set(ENABLE_RKNN_RUNTIME OFF CACHE BOOL "" FORCE)
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
add_subdirectory("${nt}" nt EXCLUDE_FROM_ALL)
target_compile_definitions(nanotrack_controller_support PUBLIC NANOTRACK_HOST_DISPLAY_CADENCE=1)
set(bridge 98ea1a54a38c73eb936cfae49d38268f4daf9395)
foreach(input IN ITEMS x86/rknn_api.h src/rknn_api_onnx.cpp src/onnx_rknn_bridge.py)
  get_filename_component(name "${input}" NAME)
  execute_process(COMMAND "${GIT_EXECUTABLE}" show "${bridge}:rk3566/nanotrack_v3/${input}"
    WORKING_DIRECTORY "${nt}" RESULT_VARIABLE result
    OUTPUT_FILE "${CMAKE_CURRENT_BINARY_DIR}/${name}")
  if(NOT result EQUAL 0)
    message(FATAL_ERROR "The x86-debug bridge commit ${bridge} is required")
  endif()
endforeach()
# The host bridge reports float predictions. Expose two more enum names so
# the current manifest parser compiles, without pretending to run int8.
file(READ "${CMAKE_CURRENT_BINARY_DIR}/rknn_api.h" api)
string(REPLACE "RKNN_TENSOR_FLOAT32 = 2" "RKNN_TENSOR_FLOAT32 = 2, RKNN_TENSOR_INT8 = 3" api "${api}")
string(REPLACE "RKNN_TENSOR_QNT_NONE = 0" "RKNN_TENSOR_QNT_NONE = 0, RKNN_TENSOR_QNT_AFFINE_ASYMMETRIC = 1" api "${api}")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/rknn_api.h" "${api}")
file(READ "${CMAKE_CURRENT_BINARY_DIR}/rknn_api_onnx.cpp" cpp)
string(REPLACE "case RKNN_TENSOR_UINT8:" "case RKNN_TENSOR_INT8: return \"INT8\";\n    case RKNN_TENSOR_UINT8:" cpp "${cpp}")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/rknn_api_onnx.cpp" "${cpp}")
# Change filenames in the build directory only. No .onnx artifact is renamed.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${nt}/src/nanotrack_v3.cpp")
file(READ "${nt}/src/nanotrack_v3.cpp" tracker)
string(REPLACE ".rknn\"" ".onnx\"" tracker "${tracker}")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/tracker_onnx.cpp" "${tracker}")
add_library(road3_host_runtime STATIC
  "${nt}/src/yolo_rknn_engine.cpp" "${nt}/src/rknn_model.cpp"
  "${CMAKE_CURRENT_BINARY_DIR}/tracker_onnx.cpp" "${CMAKE_CURRENT_BINARY_DIR}/rknn_api_onnx.cpp")
target_include_directories(road3_host_runtime PUBLIC
  "${CMAKE_CURRENT_BINARY_DIR}" "${nt}/include" ${OpenCV_INCLUDE_DIRS})
target_compile_definitions(road3_host_runtime PRIVATE X86_BRIDGE_SOURCE_DIR="${CMAKE_CURRENT_BINARY_DIR}")
target_compile_options(road3_host_runtime PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(road3_host_runtime PUBLIC nanotrack_detector_adapter
  nanotrack_yolov8_postprocess nanotrack_sha256 Python3::Python ${OpenCV_LIBS} dl)

add_executable(road3_host_replay replay.cpp)
add_executable(road3_async_benchmark ../road3_async_benchmark.cpp)
foreach(target IN ITEMS road3_host_replay road3_async_benchmark)
  target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
  target_link_libraries(${target} PRIVATE road3_host_runtime)
endforeach()

# Exercise the real video CLI and its metadata/CSV writers without board I/O.
# The CLI also checks for the tracker's original RKNN files beside the ONNXs.
option(ROAD3_HOST_CLI "Build the ONNX-only video entry point for host tests" OFF)
if(ROAD3_HOST_CLI)
  find_package(OpenCV REQUIRED COMPONENTS core imgproc video videoio highgui imgcodecs)
  add_executable(road3_host_cli "${nt}/src/main.cpp")
  target_compile_options(road3_host_cli PRIVATE -Wall -Wextra -Wpedantic)
  target_link_libraries(road3_host_cli PRIVATE road3_host_runtime nanotrack_cli
    nanotrack_interactive_control nanotrack_debug_telemetry ${OpenCV_LIBS})
endif()

# This check drives the A8 callback on real CPU ONNX results, with normal
# YoloDetectorAdapter worker scheduling and no fixed-delay detector.
if(A8_SDK_INCLUDE_DIR)
  include("${nt}/tests/road3_rc1_offline.cmake")
  road3_add_offline("${nt}" road3_host_runtime)
  target_compile_definitions(road3_rc1_offline PRIVATE ROAD3_OFFLINE_ONNX=1)
endif()

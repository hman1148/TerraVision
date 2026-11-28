cmake_minimum_required(VERSION 3.22)
project(terravision_vision LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(TV_WITH_CUDA "Build the CUDA preprocessing kernels" ON)
option(TV_WITH_TENSORRT "Build the TensorRT inference backend (requires CUDA)" OFF)
option(TV_BUILD_SERVER "Build the gRPC server" ON)
option(TV_BUILD_TESTS "Build unit tests" ON)

find_package(OpenCV REQUIRED COMPONENTS core imgproc imgcodecs dnn)
if(OpenCV_VERSION VERSION_LESS 4.8)
  message(WARNING "OpenCV ${OpenCV_VERSION}: its DNN module cannot execute YOLOv8/YOLO11 ONNX graphs. "
                  "The 'opencv' backend will fail its startup warm-up; use TensorRT, or OpenCV >= 4.8 "
                  "(Dockerfile.cpu builds one). Image decoding and the CUDA path are unaffected.")
endif()

if(TV_WITH_CUDA)
  include(CheckLanguage)
  check_language(CUDA)
  if(CMAKE_CUDA_COMPILER)
    enable_language(CUDA)
    find_package(CUDAToolkit REQUIRED)
    if(NOT DEFINED CMAKE_CUDA_ARCHITECTURES)
      # T4 (75), A10G/A100 (80/86), L4 (89). Override with -DCMAKE_CUDA_ARCHITECTURES=native.
      set(CMAKE_CUDA_ARCHITECTURES 75 80 86 89)
    endif()
  else()
    message(WARNING "TV_WITH_CUDA=ON but no CUDA compiler found; building CPU-only")
    set(TV_WITH_CUDA OFF)
  endif()
endif()

if(TV_WITH_TENSORRT AND NOT TV_WITH_CUDA)
  message(FATAL_ERROR "TV_WITH_TENSORRT requires CUDA")
endif()

# ---------------------------------------------------------------- core library
add_library(tv_vision_core
  src/preprocess_cpu.cpp
  src/yolo_decoder.cpp
  src/lead_tracker.cpp
  src/frame_analyzer.cpp
  src/engines/engine_factory.cpp
  src/engines/opencv_dnn_engine.cpp)
target_include_directories(tv_vision_core PUBLIC include)
target_link_libraries(tv_vision_core PUBLIC ${OpenCV_LIBS})
target_compile_options(tv_vision_core PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra>)

if(TV_WITH_CUDA)
  target_sources(tv_vision_core PRIVATE src/cuda/preprocess.cu)
  target_compile_definitions(tv_vision_core PUBLIC TV_WITH_CUDA)
  target_link_libraries(tv_vision_core PUBLIC CUDA::cudart)
  set_target_properties(tv_vision_core PROPERTIES CUDA_SEPARABLE_COMPILATION OFF)
endif()

if(TV_WITH_TENSORRT)
  find_path(TENSORRT_INCLUDE_DIR NvInfer.h HINTS $ENV{TENSORRT_ROOT}/include /usr/include/x86_64-linux-gnu)
  find_library(TENSORRT_LIB nvinfer HINTS $ENV{TENSORRT_ROOT}/lib /usr/lib/x86_64-linux-gnu)
  if(NOT TENSORRT_INCLUDE_DIR OR NOT TENSORRT_LIB)
    message(FATAL_ERROR "TensorRT not found; set TENSORRT_ROOT")
  endif()
  target_sources(tv_vision_core PRIVATE src/engines/tensorrt_engine.cpp)
  target_include_directories(tv_vision_core PRIVATE ${TENSORRT_INCLUDE_DIR})
  target_link_libraries(tv_vision_core PUBLIC ${TENSORRT_LIB})
  target_compile_definitions(tv_vision_core PUBLIC TV_WITH_TENSORRT)
endif()

# ---------------------------------------------------------------- gRPC server
if(TV_BUILD_SERVER)
  find_package(Protobuf REQUIRED)
  find_package(gRPC CONFIG QUIET)
  if(NOT gRPC_FOUND)
    # Some distro packages (e.g. Ubuntu 22.04, used by NVIDIA's TensorRT images) ship only pkg-config files.
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(GRPCPP REQUIRED IMPORTED_TARGET grpc++)
    add_library(gRPC::grpc++ ALIAS PkgConfig::GRPCPP)
  endif()
  find_program(GRPC_CPP_PLUGIN grpc_cpp_plugin REQUIRED)

  set(PROTO_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../proto)
  set(PROTO_FILE ${PROTO_ROOT}/terravision/vision/v1/vision.proto)
  set(GEN_DIR ${CMAKE_CURRENT_BINARY_DIR}/gen)
  set(GEN_SRCS
    ${GEN_DIR}/terravision/vision/v1/vision.pb.cc
    ${GEN_DIR}/terravision/vision/v1/vision.grpc.pb.cc)
  file(MAKE_DIRECTORY ${GEN_DIR})
  add_custom_command(
    OUTPUT ${GEN_SRCS}
    COMMAND protobuf::protoc
      --proto_path=${PROTO_ROOT}
      --cpp_out=${GEN_DIR}
      --grpc_out=${GEN_DIR}
      --plugin=protoc-gen-grpc=${GRPC_CPP_PLUGIN}
      ${PROTO_FILE}
    DEPENDS ${PROTO_FILE}
    COMMENT "Generating gRPC stubs from vision.proto")

  add_executable(terravision-vision src/main.cpp ${GEN_SRCS})
  target_include_directories(terravision-vision PRIVATE ${GEN_DIR})
  target_link_libraries(terravision-vision PRIVATE tv_vision_core gRPC::grpc++ protobuf::libprotobuf)
  install(TARGETS terravision-vision RUNTIME DESTINATION bin)
endif()

# ---------------------------------------------------------------- tests
if(TV_BUILD_TESTS)
  enable_testing()
  find_package(GTest REQUIRED)
  add_executable(tv_vision_tests
    tests/test_preprocess.cpp
    tests/test_decoder.cpp
    tests/test_tracker.cpp)
  target_link_libraries(tv_vision_tests PRIVATE tv_vision_core GTest::gtest_main)
  include(GoogleTest)
  gtest_discover_tests(tv_vision_tests)
endif()

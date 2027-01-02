cmake_minimum_required(VERSION 3.20)
project(VideoTranscodingEngine LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Threads REQUIRED)
find_package(Protobuf CONFIG REQUIRED)
find_package(gRPC CONFIG REQUIRED)

# Shared code: linked by the tests now, and by the CLI and workers later.
add_library(transcoder_core
  src/process/process_runner.cpp
  src/media/ffmpeg_command.cpp
  src/media/media_probe.cpp
  src/media/video_transcoder.cpp
  src/media/segmenter.cpp
  src/media/merger.cpp
  src/pipeline/pipeline.cpp
  src/coordinator/task_manager.cpp
)
target_include_directories(transcoder_core PUBLIC src)
target_link_libraries(transcoder_core PUBLIC Threads::Threads)
target_compile_options(transcoder_core PRIVATE -Wall -Wextra -Wpedantic)

# Generate C++ from the message definitions: *.pb.* holds the messages, and
# *.grpc.pb.* the client and server classes.
set(PROTO_FILE ${CMAKE_CURRENT_SOURCE_DIR}/proto/coordinator.proto)
set(GENERATED_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated)
file(MAKE_DIRECTORY ${GENERATED_DIR})
add_custom_command(
  OUTPUT
    ${GENERATED_DIR}/coordinator.pb.cc ${GENERATED_DIR}/coordinator.pb.h
    ${GENERATED_DIR}/coordinator.grpc.pb.cc ${GENERATED_DIR}/coordinator.grpc.pb.h
  COMMAND protobuf::protoc
    --proto_path=${CMAKE_CURRENT_SOURCE_DIR}/proto
    --cpp_out=${GENERATED_DIR}
    --grpc_out=${GENERATED_DIR}
    --plugin=protoc-gen-grpc=$<TARGET_FILE:gRPC::grpc_cpp_plugin>
    ${PROTO_FILE}
  DEPENDS ${PROTO_FILE}
)
add_library(coordinator_proto
  ${GENERATED_DIR}/coordinator.pb.cc
  ${GENERATED_DIR}/coordinator.grpc.pb.cc
)
# SYSTEM: do not show warnings from generated code.
target_include_directories(coordinator_proto SYSTEM PUBLIC ${GENERATED_DIR})
target_link_libraries(coordinator_proto PUBLIC gRPC::grpc++ protobuf::libprotobuf)

# The coordinator's network side. Separate, so that the command-line program does not
# need gRPC.
add_library(coordinator_service src/coordinator/coordinator_service.cpp)
target_compile_options(coordinator_service PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(coordinator_service PUBLIC transcoder_core coordinator_proto)

# The worker.
add_library(worker_loop src/worker/worker.cpp)
target_compile_options(worker_loop PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(worker_loop PUBLIC transcoder_core PRIVATE coordinator_proto)

add_executable(worker src/worker/main.cpp)
target_compile_options(worker PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(worker PRIVATE worker_loop)

# The command-line program.
add_executable(transcoder src/main.cpp)
target_compile_options(transcoder PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(transcoder PRIVATE transcoder_core)

# Tests
include(CTest)
if(BUILD_TESTING)
  include(FetchContent)
  FetchContent_Declare(
    googletest
    GIT_REPOSITORY https://github.com/google/googletest.git
    GIT_TAG v1.17.0
    GIT_SHALLOW TRUE
  )
  set(INSTALL_GTEST OFF)
  FetchContent_MakeAvailable(googletest)

  include(GoogleTest)

  # Builds tests/<name>.cpp. The timeout turns a hang into a failed test.
  function(add_component_test name timeout_seconds)
    add_executable(${name} tests/${name}.cpp)
    target_compile_options(${name} PRIVATE -Wall -Wextra -Wpedantic)
    target_link_libraries(${name} PRIVATE transcoder_core GTest::gtest_main)
    gtest_discover_tests(${name} PROPERTIES TIMEOUT ${timeout_seconds})
  endfunction()

  add_component_test(process_runner_test 10)
  add_component_test(media_probe_test 60)
  add_component_test(video_transcoder_test 60)
  add_component_test(segmenter_test 60)
  add_component_test(merger_test 60)
  add_component_test(pipeline_test 60)
  add_component_test(task_manager_test 10)
  add_component_test(coordinator_service_test 30)
  target_link_libraries(coordinator_service_test PRIVATE coordinator_service)

  # These tests run the real programs, so they need to know where those are.
  add_component_test(worker_test 60)
  target_link_libraries(worker_test PRIVATE worker_loop coordinator_service)
  target_compile_definitions(worker_test PRIVATE WORKER_PATH="$<TARGET_FILE:worker>")
  add_dependencies(worker_test worker)

  add_component_test(cli_test 60)
  target_compile_definitions(cli_test PRIVATE TRANSCODER_PATH="$<TARGET_FILE:transcoder>")
  add_dependencies(cli_test transcoder)
endif()

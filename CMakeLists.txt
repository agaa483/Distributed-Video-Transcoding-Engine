cmake_minimum_required(VERSION 3.20)
project(VideoTranscodingEngine LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Threads REQUIRED)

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

  # This test runs the real program, so it needs to know where it is.
  add_component_test(cli_test 60)
  target_compile_definitions(cli_test PRIVATE TRANSCODER_PATH="$<TARGET_FILE:transcoder>")
  add_dependencies(cli_test transcoder)
endif()

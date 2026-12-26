# Standalone build of the offline replay tool and the eye kit golden test, without the driver, SteamVR or Vulkan.
# Used by .github/workflows/replay-tool.yml (this branch only). Not part of the runtime build.
cmake_minimum_required(VERSION 3.24)
project(eye_kit_replay CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(RT ${CMAKE_CURRENT_SOURCE_DIR}/../..)
set(THIRD_PARTY ${RT}/../third_party)
set(BABBLE_EXECUTORCH_PREFIX "" CACHE PATH "Install prefix of the ExecuTorch build (tools/build_executorch.sh)")
find_package(executorch CONFIG REQUIRED PATHS "${BABBLE_EXECUTORCH_PREFIX}/lib/cmake/ExecuTorch" NO_DEFAULT_PATH)

add_library(replay_core STATIC
    ${RT}/src/core/log.cpp
    ${RT}/src/model/image_ops.cpp
    ${RT}/src/model/executorch_runner.cpp
    ${RT}/src/model/eye_kit.cpp)
target_include_directories(replay_core PUBLIC ${RT}/src)
target_include_directories(replay_core SYSTEM PUBLIC ${THIRD_PARTY}/nlohmann_json/single_include)
target_link_libraries(replay_core PUBLIC pthread ${CMAKE_DL_LIBS}
    executorch extension_module_static extension_tensor extension_threadpool
    xnnpack_backend executorch_selected_kernels portable_kernels)

add_executable(eye_kit_replay ${RT}/tools/eye_kit_replay.cpp)
target_link_libraries(eye_kit_replay PRIVATE replay_core)

add_executable(eye_kit_golden_test ${RT}/tests/main.cpp ${RT}/tests/test_eye_kit.cpp)
target_link_libraries(eye_kit_golden_test PRIVATE replay_core)
target_include_directories(eye_kit_golden_test SYSTEM PRIVATE ${THIRD_PARTY}/doctest)
target_compile_definitions(eye_kit_golden_test PRIVATE
    BABBLE_TEST_DATA_DIR="${RT}/tests/data" BABBLE_MODELS_DIR="${RT}/resources/models")

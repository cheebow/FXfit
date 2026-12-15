# SPDX-License-Identifier: AGPL-3.0-or-later
# FXfit P5: タイムストレッチの DSP の比較プログラム (製品のビルドには入らない。README.md)。
#   cmake -S tools/stretch-eval -B <ビルドのフォルダー> -DCMAKE_BUILD_TYPE=Release
# 依存は完全なコミットに固定する。手元の写しは -DFETCHCONTENT_SOURCE_DIR_<NAME>=<フォルダー> (同じコミットであること)。
cmake_minimum_required(VERSION 3.25)
project(fxfit_stretch_eval LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

include(FetchContent)
# Rubber Band v4.0.0 (FXfit と同じ固定。GPL-2.0-or-later)
FetchContent_Declare(rubberband GIT_REPOSITORY https://github.com/breakfastquay/rubberband.git
    GIT_TAG 1d95888bec3ae0a17c0c4af791810d5a63f6bc35)
# Signalsmith Stretch 1.4.0 (MIT)。依存の Signalsmith Linear は、1.4.0 の CMakeLists.txt が指定する 0.6.4 (MIT)
FetchContent_Declare(signalsmith_stretch GIT_REPOSITORY https://github.com/Signalsmith-Audio/signalsmith-stretch.git
    GIT_TAG a670068d9aeb64913331d5cc29337b19a457a7df)
FetchContent_Declare(signalsmith_linear GIT_REPOSITORY https://github.com/Signalsmith-Audio/linear.git
    GIT_TAG de55e6a50ffcf6f8f43f649692d94691c7025151)
# Bungee v2.4.39 (MPL-2.0)。サブモジュールの Eigen (MPL-2.0 が主) と PFFFT (BSD 系) を使う。cxxopts (コマンド用) は使わない
FetchContent_Declare(bungee GIT_REPOSITORY https://github.com/bungee-audio-stretch/bungee.git
    GIT_TAG 61f52bf34be577d189d388772ddfa3696dee77d8 GIT_SUBMODULES submodules/eigen submodules/pffft)
FetchContent_Populate(rubberband)
FetchContent_Populate(bungee)
FetchContent_Populate(signalsmith_stretch)
FetchContent_Populate(signalsmith_linear)

add_library(eval_rubberband STATIC ${rubberband_SOURCE_DIR}/single/RubberBandSingle.cpp)
target_include_directories(eval_rubberband SYSTEM PUBLIC ${rubberband_SOURCE_DIR})
target_compile_options(eval_rubberband PRIVATE -w)
target_link_libraries(eval_rubberband PUBLIC "-framework Accelerate")

add_executable(stretch_eval stretch_eval.cpp)
target_include_directories(stretch_eval SYSTEM PRIVATE ${signalsmith_stretch_SOURCE_DIR} ${signalsmith_linear_SOURCE_DIR}/include)
# Linear の CMake と同じ: Apple では Accelerate を使う
target_compile_definitions(stretch_eval PRIVATE SIGNALSMITH_USE_ACCELERATE ACCELERATE_NEW_LAPACK)
target_link_libraries(stretch_eval PRIVATE eval_rubberband "-framework Accelerate")

# Bungee: 元の CMakeLists.txt の bungee_library・pffft と同じソースと設定で、静的ライブラリーに (CMake 3.30 を要求しないように、ここで組む)
file(GLOB BUNGEE_SOURCES ${bungee_SOURCE_DIR}/src/*.cpp)
add_library(eval_pffft STATIC ${bungee_SOURCE_DIR}/submodules/pffft/pffft.c ${bungee_SOURCE_DIR}/submodules/pffft/fftpack.c)
target_compile_options(eval_pffft PRIVATE -ffast-math -fno-finite-math-only -fno-exceptions -w)
add_library(eval_bungee STATIC ${BUNGEE_SOURCES})
target_include_directories(eval_bungee PRIVATE ${bungee_SOURCE_DIR}/submodules/eigen ${bungee_SOURCE_DIR}/submodules/pffft ${bungee_SOURCE_DIR})
target_include_directories(eval_bungee SYSTEM INTERFACE ${bungee_SOURCE_DIR})
target_compile_definitions(eval_bungee PRIVATE BUNGEE_VISIBILITY= BUNGEE_SELF_TEST=0 eigen_assert=BUNGEE_ASSERT1 EIGEN_DONT_PARALLELIZE=1
    BUNGEE_VERSION="2.4.39")
target_compile_options(eval_bungee PRIVATE -fwrapv -w)
target_link_libraries(eval_bungee PRIVATE eval_pffft)
target_link_libraries(stretch_eval PRIVATE eval_bungee)

cmake_minimum_required(VERSION 3.24)
project(SokuryoTrainer LANGUAGES CXX)

# 専用認識器の学習ツール（設計書 6.4、9.5）。LibTorch を使うので、コア本体とは別のプロジェクトにしてある。
# 画面からは別プロセスとして起動する。コアのDLL（ONNX Runtime）とは同じプロセスに入れない。
#
#   CPU版:  cmake -G "Visual Studio 17 2022" -A x64 -S core/trainer -B core/build_trainer_cpu -DTORCH_ROOT=core/third_party/libtorch_cpu
#   GPU版:  cmake -G "Visual Studio 17 2022" -A x64 -S core/trainer -B core/build_trainer_gpu -DTORCH_ROOT=core/third_party/libtorch_cu128
#   ビルド: cmake --build <上の -B> --config Release      （LibTorch の配布物は Release 用。Debug ではビルドしない）
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_compile_options(/utf-8 /W3 /EHsc)
add_compile_definitions(NOMINMAX _CRT_SECURE_NO_WARNINGS)

set(TP ${CMAKE_CURRENT_SOURCE_DIR}/../third_party)
if(NOT TORCH_ROOT)
  set(TORCH_ROOT ${TP}/libtorch_cpu)
endif()
get_filename_component(TORCH_ROOT ${TORCH_ROOT} ABSOLUTE BASE_DIR ${CMAKE_SOURCE_DIR}/../..)
if(NOT EXISTS ${TORCH_ROOT}/share/cmake/Torch)
  message(FATAL_ERROR "LibTorch がありません: ${TORCH_ROOT}（pwsh core/fetch_deps.ps1 -Trainer で取得）")
endif()
list(APPEND CMAKE_PREFIX_PATH ${TORCH_ROOT})
find_package(Torch REQUIRED)
set(OpenCV_DIR ${TP}/opencv/build)
find_package(OpenCV REQUIRED)

add_executable(sokuryo_trainer main.cpp)
target_include_directories(sokuryo_trainer PRIVATE ${TP}/json)
target_link_libraries(sokuryo_trainer PRIVATE ${TORCH_LIBRARIES} ${OpenCV_LIBS})

# 実行に必要なDLLを出力先へ集める
file(GLOB TORCH_DLLS ${TORCH_ROOT}/lib/*.dll)
add_custom_command(TARGET sokuryo_trainer POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${TORCH_DLLS} ${TP}/opencv/build/x64/vc16/bin/opencv_world510.dll
          $<TARGET_FILE_DIR:sokuryo_trainer>)

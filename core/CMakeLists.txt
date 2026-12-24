cmake_minimum_required(VERSION 3.24)
project(SokuryoCore LANGUAGES CXX)

# Visual Studio 2022 で開ける。生成: cmake -G "Visual Studio 17 2022" -A x64 -B build
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_compile_options(/utf-8 /W3 /permissive- /EHsc)
add_compile_definitions(NOMINMAX _CRT_SECURE_NO_WARNINGS)

set(TP ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
if(NOT EXISTS ${TP}/onnxruntime/include)
  message(FATAL_ERROR "third_party がありません。先に pwsh core/fetch_deps.ps1 を実行してください。")
endif()

set(OpenCV_DIR ${TP}/opencv/build)
find_package(OpenCV REQUIRED)
set(PDFium_DIR ${TP}/pdfium)
find_package(PDFium REQUIRED)

add_library(onnxruntime SHARED IMPORTED)
set_target_properties(onnxruntime PROPERTIES
  IMPORTED_IMPLIB ${TP}/onnxruntime/lib/onnxruntime.lib
  IMPORTED_LOCATION ${TP}/onnxruntime/lib/onnxruntime.dll
  INTERFACE_INCLUDE_DIRECTORIES ${TP}/onnxruntime/include)

# コア: 解析処理の本体。C# の画面からは sokuryo_core.dll の C API（src/capi.cpp）を呼ぶ
file(GLOB CORE_SOURCES CONFIGURE_DEPENDS src/*.cpp)
list(FILTER CORE_SOURCES EXCLUDE REGEX "capi\\.cpp$")
add_library(sokuryo_static STATIC ${CORE_SOURCES})
target_include_directories(sokuryo_static PUBLIC src ${TP}/json)
target_link_libraries(sokuryo_static PUBLIC ${OpenCV_LIBS} pdfium onnxruntime Normaliz)

set(APP_TARGETS sokuryo_cli)
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/src/capi.cpp)
  add_library(sokuryo_core SHARED src/capi.cpp)
  target_link_libraries(sokuryo_core PRIVATE sokuryo_static)
  target_compile_definitions(sokuryo_core PRIVATE SOKURYO_EXPORTS)
  list(APPEND APP_TARGETS sokuryo_core)
endif()

# コマンドライン版（試作 proto/sokuryo/cli.py に対応）
add_executable(sokuryo_cli app/main.cpp)
target_link_libraries(sokuryo_cli PRIVATE sokuryo_static)

# 実行に必要なDLLを出力先へ集める
foreach(tgt ${APP_TARGETS})
  add_custom_command(TARGET ${tgt} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      ${TP}/onnxruntime/lib/onnxruntime.dll
      ${TP}/onnxruntime/lib/onnxruntime_providers_shared.dll
      ${TP}/onnxruntime/lib/onnxruntime_providers_cuda.dll
      ${TP}/pdfium/bin/pdfium.dll
      $<IF:$<CONFIG:Debug>,${TP}/opencv/build/x64/vc16/bin/opencv_world510d.dll,${TP}/opencv/build/x64/vc16/bin/opencv_world510.dll>
      $<TARGET_FILE_DIR:${tgt}>)
endforeach()

cmake_minimum_required(VERSION 3.30)
project(ball_fight VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# 产物统一放 build/bin/<Config>/ball_fight.exe
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

add_executable(ball_fight
  src/main.cpp
  src/app/game.cpp
  src/app/headless.cpp
  src/app/video_recorder.cpp
  src/audio/sound_bank.cpp
  src/audio/sound_player.cpp
  src/core/rng.cpp
  src/core/world.cpp
  src/render/win32_renderer.cpp
)

target_include_directories(ball_fight PRIVATE src)

if(MSVC)
  target_compile_options(ball_fight PRIVATE
    /W4          # 高警告等级
    /utf-8       # 源码与执行字符集统一 UTF-8（中文输出不乱码）
    /Zc:__cplusplus
    /permissive-
  )
  # 允许使用标准 C 的 fopen 等函数（不报 C4996 弃用警告）
  target_compile_definitions(ball_fight PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

if(WIN32)
  # 统一使用宽字符版 Windows API（IDC_ARROW 等宏会展开成 W 版本）
  target_compile_definitions(ball_fight PRIVATE UNICODE _UNICODE)
  # ole32：COM 初始化；winmm：waveOut 音效；
  # msimg32：AlphaBlend（毒气云半透明贴图叠加）；
  # mfplat/mfreadwrite/mfuuid：Media Foundation 录像编码 H.264 → MP4
  target_link_libraries(ball_fight PRIVATE
    user32 gdi32 msimg32 ole32 winmm mfplat mfreadwrite mfuuid)
endif()

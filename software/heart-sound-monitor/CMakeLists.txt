cmake_minimum_required(VERSION 3.20)
project(HeartSoundMonitor C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

add_executable(HeartSoundMonitor WIN32 src/main.c)
target_compile_definitions(HeartSoundMonitor PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN)
target_link_libraries(HeartSoundMonitor PRIVATE winmm gdi32 user32 shell32)

# 独立的声道对调版本：物理 R 作为参考声道，物理 L 作为主心音声道。
add_executable(HeartSoundMonitor_LR_Swapped WIN32 src/main.c)
target_compile_definitions(HeartSoundMonitor_LR_Swapped PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN SWAP_INPUT_CHANNELS)
target_link_libraries(HeartSoundMonitor_LR_Swapped PRIVATE winmm gdi32 user32 shell32)

if(MSVC)
  target_compile_options(HeartSoundMonitor PRIVATE /W4 /utf-8)
  target_compile_options(HeartSoundMonitor_LR_Swapped PRIVATE /W4 /utf-8)
endif()

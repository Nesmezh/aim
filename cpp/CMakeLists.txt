cmake_minimum_required(VERSION 3.18)
project(cheat C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_C_FLAGS   "${CMAKE_C_FLAGS} -O2 -fPIC -Wall -fvisibility=hidden")
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -O2 -fPIC -Wall -fvisibility=hidden")

# Загружаем ImGui
include(FetchContent)
FetchContent_Declare(
  imgui
  GIT_REPOSITORY https://github.com/ocornut/imgui.git
  GIT_TAG v1.90.1
)
FetchContent_MakeAvailable(imgui)

add_library(imgui_lib STATIC
  ${imgui_SOURCE_DIR}/imgui.cpp
  ${imgui_SOURCE_DIR}/imgui_draw.cpp
  ${imgui_SOURCE_DIR}/imgui_tables.cpp
  ${imgui_SOURCE_DIR}/imgui_widgets.cpp
  ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp
)
target_include_directories(imgui_lib PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)

# Загружаем Dobby (master ветка)
FetchContent_Declare(
  Dobby
  GIT_REPOSITORY https://github.com/jmpews/Dobby.git
  GIT_TAG master
)
FetchContent_MakeAvailable(Dobby)

add_executable(injector injector.c)
target_link_libraries(injector dl)

add_library(aimbot SHARED libaimbot.cpp)
target_link_libraries(aimbot log dl android EGL GLESv3 imgui_lib dobby)
set_target_properties(aimbot PROPERTIES OUTPUT_NAME "aimbot")

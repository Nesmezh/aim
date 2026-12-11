cmake_minimum_required(VERSION 3.18)
project(cheat C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_C_FLAGS   "${CMAKE_C_FLAGS} -O2 -fPIC -Wall -fvisibility=hidden")
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -O2 -fPIC -Wall -fvisibility=hidden")

add_executable(injector injector.c)
target_link_libraries(injector dl)

add_library(aimbot SHARED libaimbot.cpp)
target_link_libraries(aimbot log dl)
set_target_properties(aimbot PROPERTIES OUTPUT_NAME "aimbot")

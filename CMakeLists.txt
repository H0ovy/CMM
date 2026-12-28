cmake_minimum_required(VERSION 3.15)
project(cmm C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

add_executable(cmm src/cmm.c)

if(UNIX)
    target_link_libraries(cmm PRIVATE m)
endif()

cmake_minimum_required(VERSION 3.20)
project(size LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Static CRT so the shipped size.exe runs on machines without the VC++
# redistributable installed.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_executable(size
    src/main.cpp
    src/common.cpp
    src/tree.cpp
    src/mft.cpp
    src/walk.cpp
    src/report.cpp
)

target_compile_definitions(size PRIVATE UNICODE _UNICODE)
target_link_libraries(size PRIVATE ntdll)

if (MSVC)
    target_compile_options(size PRIVATE /W4 /permissive- /utf-8 /EHsc)
    target_compile_options(size PRIVATE $<$<CONFIG:Release>:/O2 /GL>)
    target_link_options(size PRIVATE $<$<CONFIG:Release>:/LTCG /OPT:REF /OPT:ICF>)
endif()

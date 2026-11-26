cmake_minimum_required(VERSION 3.16)
project(disk_tree LANGUAGES CXX)

set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)


add_library(disk_tree_core STATIC
    src/scanner.cpp
)

target_include_directories(disk_tree_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)


target_compile_features(disk_tree_core PUBLIC cxx_std_17)

add_executable(disk-tree
    apps/cli/main.cpp
)

target_link_libraries(disk-tree
    PRIVATE
        disk_tree_core
)

if (MSVC)
    target_compile_options(disk_tree_core PRIVATE /W4)
    target_compile_options(disk-tree PRIVATE /W4)
else()
    target_compile_options(disk_tree_core PRIVATE -Wall -Wextra -pedantic)
    target_compile_options(disk-tree PRIVATE -Wall -Wextra -pedantic)
endif()

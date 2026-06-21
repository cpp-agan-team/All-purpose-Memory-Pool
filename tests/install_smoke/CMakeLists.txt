cmake_minimum_required(VERSION 3.20)
project(ump_install_smoke LANGUAGES CXX)

find_package(universal_memory_pool CONFIG REQUIRED)

foreach(required_target IN ITEMS
        universal_memory_pool::universal_memory_pool
        universal_memory_pool::global_new_delete
        universal_memory_pool::libc_interpose
        universal_memory_pool::preload)
    if(NOT TARGET ${required_target})
        message(FATAL_ERROR "Missing exported target: ${required_target}")
    endif()
endforeach()

add_executable(ump_install_smoke main.cpp)
target_compile_features(ump_install_smoke PRIVATE cxx_std_20)
target_link_libraries(ump_install_smoke
    PRIVATE universal_memory_pool::universal_memory_pool
)

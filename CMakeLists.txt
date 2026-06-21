cmake_minimum_required(VERSION 3.20)

project(universal_memory_pool VERSION 0.1.0 LANGUAGES C CXX)

include(CMakePackageConfigHelpers)
include(GNUInstallDirs)

option(UMP_ENABLE_ASAN "Enable AddressSanitizer instrumentation" OFF)
option(UMP_ENABLE_UBSAN "Enable UndefinedBehaviorSanitizer instrumentation" OFF)

function(ump_apply_sanitizers target_name)
    if(NOT TARGET ${target_name})
        message(FATAL_ERROR "ump_apply_sanitizers called for unknown target: ${target_name}")
    endif()

    get_target_property(ump_target_type ${target_name} TYPE)

    if(MSVC)
        if(UMP_ENABLE_ASAN)
            target_compile_options(${target_name} PRIVATE /fsanitize=address)
            if(NOT ump_target_type STREQUAL "STATIC_LIBRARY")
                target_link_options(${target_name} PRIVATE /fsanitize=address)
            endif()
        endif()
        if(UMP_ENABLE_UBSAN)
            message(WARNING "UMP_ENABLE_UBSAN is not supported by MSVC and will be ignored")
        endif()
        return()
    endif()

    set(ump_sanitizers)
    if(UMP_ENABLE_ASAN)
        list(APPEND ump_sanitizers address)
    endif()
    if(UMP_ENABLE_UBSAN)
        list(APPEND ump_sanitizers undefined)
    endif()

    if(ump_sanitizers)
        list(JOIN ump_sanitizers "," ump_sanitizer_arg)
        target_compile_options(${target_name} PRIVATE
            "-fsanitize=${ump_sanitizer_arg}"
            -fno-omit-frame-pointer
        )
        if(NOT ump_target_type STREQUAL "STATIC_LIBRARY" AND
           NOT ump_target_type STREQUAL "OBJECT_LIBRARY")
            target_link_options(${target_name} PRIVATE "-fsanitize=${ump_sanitizer_arg}")
        endif()
    endif()
endfunction()

add_library(universal_memory_pool
    src/arena.cpp
    src/c_api.cpp
    src/malloc_shim.cpp
    src/memory_pool.cpp
    src/page_provider.cpp
    src/pmr.cpp
    src/system_stats.cpp
)
add_library(universal_memory_pool::universal_memory_pool ALIAS universal_memory_pool)
set_target_properties(universal_memory_pool PROPERTIES
    POSITION_INDEPENDENT_CODE ON
)

add_library(universal_memory_pool_global_new_delete OBJECT
    src/global_new_delete.cpp
)
add_library(universal_memory_pool::global_new_delete ALIAS universal_memory_pool_global_new_delete)
set_target_properties(universal_memory_pool_global_new_delete PROPERTIES
    EXPORT_NAME global_new_delete
)

add_library(universal_memory_pool_libc_interpose OBJECT
    src/libc_interpose.cpp
)
add_library(universal_memory_pool::libc_interpose ALIAS universal_memory_pool_libc_interpose)
set_target_properties(universal_memory_pool_libc_interpose PROPERTIES
    EXPORT_NAME libc_interpose
)

if(NOT WIN32)
    add_library(universal_memory_pool_preload SHARED
        src/libc_interpose.cpp
    )
    add_library(universal_memory_pool::preload ALIAS universal_memory_pool_preload)
    set_target_properties(universal_memory_pool_preload PROPERTIES
        OUTPUT_NAME universal_memory_pool_preload
        EXPORT_NAME preload
    )
endif()

target_compile_features(universal_memory_pool PUBLIC cxx_std_20)
target_include_directories(universal_memory_pool
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

target_compile_features(universal_memory_pool_global_new_delete PUBLIC cxx_std_20)
target_link_libraries(universal_memory_pool_global_new_delete
    PUBLIC universal_memory_pool::universal_memory_pool
)
target_compile_features(universal_memory_pool_libc_interpose PUBLIC cxx_std_20)
target_link_libraries(universal_memory_pool_libc_interpose
    PUBLIC universal_memory_pool::universal_memory_pool
)
if(NOT WIN32 AND CMAKE_DL_LIBS)
    target_link_libraries(universal_memory_pool_libc_interpose
        PUBLIC ${CMAKE_DL_LIBS}
    )
endif()
if(TARGET universal_memory_pool_preload)
    target_compile_features(universal_memory_pool_preload PUBLIC cxx_std_20)
    target_link_libraries(universal_memory_pool_preload
        PRIVATE universal_memory_pool::universal_memory_pool
    )
    if(CMAKE_DL_LIBS)
        target_link_libraries(universal_memory_pool_preload
            PRIVATE ${CMAKE_DL_LIBS}
        )
    endif()
endif()

if(MSVC)
    target_compile_options(universal_memory_pool PRIVATE /W4 /permissive-)
    target_compile_options(universal_memory_pool_global_new_delete PRIVATE /W4 /permissive-)
    target_compile_options(universal_memory_pool_libc_interpose PRIVATE /W4 /permissive-)
else()
    target_compile_options(universal_memory_pool PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(universal_memory_pool_global_new_delete PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(universal_memory_pool_libc_interpose PRIVATE -Wall -Wextra -Wpedantic)
    if(TARGET universal_memory_pool_preload)
        target_compile_options(universal_memory_pool_preload PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endif()

add_executable(ump_basic_example examples/basic.cpp)
target_link_libraries(ump_basic_example PRIVATE universal_memory_pool::universal_memory_pool)

add_executable(ump_object_pool_example examples/object_pool.cpp)
target_link_libraries(ump_object_pool_example PRIVATE universal_memory_pool::universal_memory_pool)

add_executable(ump_arena_request_example examples/arena_request.cpp)
target_link_libraries(ump_arena_request_example PRIVATE universal_memory_pool::universal_memory_pool)

add_executable(ump_pmr_vector_example examples/pmr_vector.cpp)
target_link_libraries(ump_pmr_vector_example PRIVATE universal_memory_pool::universal_memory_pool)

add_executable(ump_stats_example examples/stats.cpp)
target_link_libraries(ump_stats_example PRIVATE universal_memory_pool::universal_memory_pool)

add_executable(ump_debug_checks_example examples/debug_checks.cpp)
target_link_libraries(ump_debug_checks_example PRIVATE universal_memory_pool::universal_memory_pool)

add_executable(ump_trim_example examples/trim.cpp)
target_link_libraries(ump_trim_example PRIVATE universal_memory_pool::universal_memory_pool)

add_executable(ump_rss_purge_example examples/rss_purge.cpp)
target_link_libraries(ump_rss_purge_example PRIVATE universal_memory_pool::universal_memory_pool)

add_executable(ump_malloc_shim_example examples/malloc_shim.cpp)
target_link_libraries(ump_malloc_shim_example PRIVATE universal_memory_pool::universal_memory_pool)

add_executable(ump_multithread_example examples/multithread.cpp)
target_link_libraries(ump_multithread_example PRIVATE universal_memory_pool::universal_memory_pool)

add_executable(ump_remote_free_example examples/remote_free.cpp)
target_link_libraries(ump_remote_free_example PRIVATE universal_memory_pool::universal_memory_pool)

add_executable(ump_c_api_example examples/c_api.c)
target_link_libraries(ump_c_api_example PRIVATE universal_memory_pool::universal_memory_pool)
set_target_properties(ump_c_api_example PROPERTIES LINKER_LANGUAGE CXX)

add_executable(ump_memory_pool_bench benchmarks/memory_pool_bench.cpp)
target_link_libraries(ump_memory_pool_bench PRIVATE universal_memory_pool::universal_memory_pool)

enable_testing()

add_executable(ump_global_new_delete_smoke tests/global_new_delete_smoke.cpp)
target_link_libraries(ump_global_new_delete_smoke
    PRIVATE universal_memory_pool::global_new_delete
)

add_executable(ump_libc_interpose_smoke tests/libc_interpose_smoke.cpp)
target_link_libraries(ump_libc_interpose_smoke
    PRIVATE universal_memory_pool::libc_interpose
)

if(TARGET universal_memory_pool_preload)
    add_executable(ump_libc_preload_smoke tests/libc_preload_smoke.c)
    add_executable(ump_libc_preload_fork_smoke tests/libc_preload_fork_smoke.c)
endif()

add_executable(ump_tests
    tests/arena_tests.cpp
    tests/fixed_pool_tests.cpp
    tests/malloc_shim_tests.cpp
    tests/memory_pool_tests.cpp
    tests/object_pool_tests.cpp
    tests/pmr_tests.cpp
    tests/radix_page_map_tests.cpp
    tests/stats_debug_tests.cpp
    tests/c_api_tests.cpp
    tests/concurrency_tests.cpp
    tests/test_runner.cpp
)
target_link_libraries(ump_tests PRIVATE universal_memory_pool::universal_memory_pool)
add_test(NAME ump_tests COMMAND ump_tests)
add_test(NAME ump_global_new_delete_smoke COMMAND ump_global_new_delete_smoke)
add_test(NAME ump_libc_interpose_smoke COMMAND ump_libc_interpose_smoke)
if(TARGET universal_memory_pool_preload)
    add_test(NAME ump_libc_preload_smoke
        COMMAND ${CMAKE_COMMAND} -E env
                "LD_PRELOAD=$<TARGET_FILE:universal_memory_pool_preload>"
                $<TARGET_FILE:ump_libc_preload_smoke>
    )
    add_test(NAME ump_libc_preload_fork_smoke
        COMMAND ${CMAKE_COMMAND} -E env
                "LD_PRELOAD=$<TARGET_FILE:universal_memory_pool_preload>"
                $<TARGET_FILE:ump_libc_preload_fork_smoke>
    )
endif()
if(UMP_ENABLE_ASAN)
    set_tests_properties(ump_libc_interpose_smoke PROPERTIES
        DISABLED TRUE
        DISABLED_REASON "ASan runtime also interposes malloc symbols"
    )
    if(TEST ump_libc_preload_smoke)
        set_tests_properties(ump_libc_preload_smoke PROPERTIES
            DISABLED TRUE
            DISABLED_REASON "ASan runtime also interposes malloc symbols"
        )
    endif()
    if(TEST ump_libc_preload_fork_smoke)
        set_tests_properties(ump_libc_preload_fork_smoke PROPERTIES
            DISABLED TRUE
            DISABLED_REASON "ASan runtime also interposes malloc symbols"
        )
    endif()
endif()

set(UMP_SANITIZER_TARGETS
    universal_memory_pool
    universal_memory_pool_global_new_delete
    universal_memory_pool_libc_interpose
    universal_memory_pool_preload
    ump_basic_example
    ump_object_pool_example
    ump_arena_request_example
    ump_pmr_vector_example
    ump_stats_example
    ump_debug_checks_example
    ump_trim_example
    ump_rss_purge_example
    ump_malloc_shim_example
    ump_multithread_example
    ump_remote_free_example
    ump_c_api_example
    ump_memory_pool_bench
    ump_global_new_delete_smoke
    ump_libc_interpose_smoke
    ump_libc_preload_smoke
    ump_libc_preload_fork_smoke
    ump_tests
)

foreach(ump_target IN LISTS UMP_SANITIZER_TARGETS)
    if(TARGET ${ump_target})
        ump_apply_sanitizers(${ump_target})
    endif()
endforeach()

install(TARGETS
        universal_memory_pool
        universal_memory_pool_global_new_delete
        universal_memory_pool_libc_interpose
    EXPORT universal_memory_poolTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    OBJECTS DESTINATION ${CMAKE_INSTALL_LIBDIR}/universal_memory_pool/objects
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)

if(TARGET universal_memory_pool_preload)
    install(TARGETS universal_memory_pool_preload
        EXPORT universal_memory_poolTargets
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    )
endif()

install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

configure_package_config_file(
    cmake/universal_memory_poolConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/universal_memory_poolConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/universal_memory_pool
)

write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/universal_memory_poolConfigVersion.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)

install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/universal_memory_poolConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/universal_memory_poolConfigVersion.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/universal_memory_pool
)

install(EXPORT universal_memory_poolTargets
    NAMESPACE universal_memory_pool::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/universal_memory_pool
)

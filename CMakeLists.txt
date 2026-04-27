cmake_minimum_required(VERSION 3.13)
project(libcache LANGUAGES C VERSION 1.0.0)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_VISIBILITY_PRESET hidden)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

option(LIBCACHE_BUILD_TESTS  "Build tests"     ON)
option(LIBCACHE_BUILD_BENCH  "Build benchmark" ON)
option(LIBCACHE_BUILD_EXAMPLES "Build examples (requires SQLite3)" OFF)

# ----- core sources -----
set(LIBCACHE_SOURCES
    src/memory_pool.c
    src/hash_map.c
    src/lru_cache.c
    src/cache_api.c
    src/thread_safe.c
)

add_library(cache        SHARED ${LIBCACHE_SOURCES})
add_library(cache_static STATIC ${LIBCACHE_SOURCES})
set_target_properties(cache_static PROPERTIES OUTPUT_NAME cache)

foreach(target cache cache_static)
    target_include_directories(${target} PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include/libcache>
    )
    target_compile_options(${target} PRIVATE
        -Wall -Wextra -Wpedantic
    )
    find_package(Threads REQUIRED)
    target_link_libraries(${target} PUBLIC Threads::Threads)
endforeach()

# ----- tests -----
if(LIBCACHE_BUILD_TESTS)
    enable_testing()
    foreach(t test_memory_pool test_hash_map test_lru_cache
              test_thread_safety test_ttl)
        add_executable(${t} tests/${t}.c)
        target_link_libraries(${t} PRIVATE cache_static)
        add_test(NAME ${t} COMMAND ${t})
    endforeach()
endif()

# ----- benchmark -----
if(LIBCACHE_BUILD_BENCH)
    add_executable(bench benchmark/bench.c)
    target_link_libraries(bench PRIVATE cache_static)
endif()

# ----- examples -----
if(LIBCACHE_BUILD_EXAMPLES)
    find_package(SQLite3)
    if(SQLite3_FOUND)
        add_executable(c_direct_example examples/c_direct_example/main.c)
        target_link_libraries(c_direct_example PRIVATE cache_static SQLite::SQLite3)
    endif()
endif()

# ----- install -----
include(GNUInstallDirs)
install(TARGETS cache cache_static
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/libcache
        FILES_MATCHING PATTERN "*.h")

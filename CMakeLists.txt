cmake_minimum_required(VERSION 3.16)
project(taskpool VERSION 1.0.0 DESCRIPTION "Small header-only C++17 thread pool" LANGUAGES CXX)

include(GNUInstallDirs)
find_package(Threads REQUIRED)

# Header-only library: link to taskpool::taskpool and include <taskpool/thread_pool.hpp>
add_library(taskpool INTERFACE)
add_library(taskpool::taskpool ALIAS taskpool)
target_include_directories(taskpool INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_compile_features(taskpool INTERFACE cxx_std_17)
target_link_libraries(taskpool INTERFACE Threads::Threads)

# Tests and the example are built only when taskpool is the main project,
# not when another project pulls it in with add_subdirectory/FetchContent.
if(CMAKE_PROJECT_NAME STREQUAL PROJECT_NAME)
    option(TASKPOOL_BUILD_TESTS "Build tests and examples" ON)
else()
    option(TASKPOOL_BUILD_TESTS "Build tests and examples" OFF)
endif()
set(TASKPOOL_SANITIZER "" CACHE STRING "Sanitizer for tests: address,undefined or thread")

if(TASKPOOL_BUILD_TESTS)
    if(TASKPOOL_SANITIZER)
        add_compile_options(-fsanitize=${TASKPOOL_SANITIZER} -fno-omit-frame-pointer)
        add_link_options(-fsanitize=${TASKPOOL_SANITIZER})
    endif()

    enable_testing()
    add_executable(test_thread_pool tests/test_thread_pool.cpp)
    add_executable(primes examples/primes.cpp)
    foreach(target IN ITEMS test_thread_pool primes)
        target_link_libraries(${target} PRIVATE taskpool::taskpool)
        if(NOT MSVC)
            target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Wshadow -Wconversion)
        endif()
    endforeach()
    add_test(NAME thread_pool COMMAND test_thread_pool)
endif()

# Installation, so that other projects can use find_package(taskpool)
include(CMakePackageConfigHelpers)
set(TASKPOOL_CMAKE_DIR ${CMAKE_INSTALL_DATADIR}/cmake/taskpool)

install(TARGETS taskpool EXPORT taskpoolTargets)
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(EXPORT taskpoolTargets NAMESPACE taskpool:: DESTINATION ${TASKPOOL_CMAKE_DIR})

configure_package_config_file(cmake/taskpoolConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/taskpoolConfig.cmake
    INSTALL_DESTINATION ${TASKPOOL_CMAKE_DIR})
write_basic_package_version_file(${CMAKE_CURRENT_BINARY_DIR}/taskpoolConfigVersion.cmake
    COMPATIBILITY SameMajorVersion
    ARCH_INDEPENDENT)
install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/taskpoolConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/taskpoolConfigVersion.cmake
    DESTINATION ${TASKPOOL_CMAKE_DIR})

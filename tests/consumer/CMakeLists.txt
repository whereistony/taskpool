# A separate project that uses an installed taskpool through find_package().
# CI builds it to make sure the installed CMake package works.
cmake_minimum_required(VERSION 3.16)
project(taskpool_consumer LANGUAGES CXX)

find_package(taskpool 1.0 REQUIRED)

add_executable(consumer main.cpp)
target_link_libraries(consumer PRIVATE taskpool::taskpool)

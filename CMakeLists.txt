cmake_minimum_required(VERSION 3.25)

# Default build type (must be set before project() for CMake 4.x Ninja rules,
# while respecting an explicit CMAKE_BUILD_TYPE environment variable)
if(NOT CMAKE_BUILD_TYPE AND "$ENV{CMAKE_BUILD_TYPE}" STREQUAL "")
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

project(ResoluteSDK
    VERSION 0.1.0
    DESCRIPTION "Resolute-SDK: shared UI library, icons, and build policies for the Resolute suite"
    LANGUAGES CXX
)

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/ResoluteSdk.cmake")

resolute_sdk_add_libraries()

option(RESOLUTE_BUILD_TESTS "Build the Catch2 test suite" ON)
if(RESOLUTE_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

resolute_assert_warnings_complete()

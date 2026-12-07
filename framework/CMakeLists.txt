cmake_minimum_required(VERSION 3.25)
project(ResoluteFramework VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

set(RESOLUTEFRAMEWORK_SOURCES
    src/app.cpp
    src/localization.cpp
    src/logging.cpp
    src/settings.cpp
)

add_library(ResoluteFramework_static STATIC ${RESOLUTEFRAMEWORK_SOURCES})
resolute_set_warnings(ResoluteFramework_static)
target_include_directories(ResoluteFramework_static PUBLIC include)
target_link_libraries(ResoluteFramework_static PUBLIC ResoluteUI_static psapi shell32 ole32 advapi32)

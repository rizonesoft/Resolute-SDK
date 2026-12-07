# The Resolute-SDK Catch2 suite. D00 T01 §3 (moved from Resolute D00 T02 §1).
#
# Catch2 arrives through FetchContent pinned to the exact commit v3.16.0
# resolves to (annotated tag fd79eadb -> commit 317ac1ed4c0bb6e6b91eafc817e05c488feffcb3).

include(FetchContent)

FetchContent_Declare(
    Catch2
    GIT_REPOSITORY https://github.com/catchorg/Catch2.git
    GIT_TAG        317ac1ed4c0bb6e6b91eafc817e05c488feffcb3  # v3.16.0
    GIT_SHALLOW    FALSE
)
FetchContent_MakeAvailable(Catch2)

file(GLOB RESOLUTE_TEST_SOURCES CONFIGURE_DEPENDS "*_test.cpp")

add_executable(resolute_tests
    ${RESOLUTE_TEST_SOURCES}
    fixtures/fixtures.cpp
    fixtures/suite_teardown.cpp
    parity/parity.cpp
    focus_guard.cpp
    fence.cpp
    motion_default.cpp
    main.cpp
)

target_compile_definitions(resolute_tests PRIVATE
    RESOLUTE_CONTRACT_PATH="${CMAKE_SOURCE_DIR}/docs/captures/house-style/contract.md"
    RESOLUTE_FIXTURE_ROOT="${CMAKE_BINARY_DIR}/fixtures"
    RESOLUTE_ICON_MANIFEST="${CMAKE_CURRENT_SOURCE_DIR}/icon_manifest.txt"
    RESOLUTE_SOURCE_ROOT="${CMAKE_SOURCE_DIR}"
    RESOLUTE_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/golden"
    RESOLUTE_RENDER_OUT="${CMAKE_BINARY_DIR}/render-out"
    RESOLUTE_CENSUS_DIR="${CMAKE_BINARY_DIR}/focus-census"
    RESOLUTE_FLASHER="$<TARGET_FILE:resolute_flasher>"
    RESOLUTE_FRAMEWORK_SAMPLE="$<TARGET_FILE:resolute_framework_sample>"
)
target_include_directories(resolute_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

resolute_set_warnings(resolute_tests)

target_link_libraries(resolute_tests PRIVATE
    Catch2::Catch2
    ResoluteFramework_static
    ResoluteUI_static
    Lucide_static
    windowscodecs
    ole32
    shell32
    shcore
)

# In-context focus hook DLL loaded beside resolute_tests.exe by focus_guard.cpp,
# and the helper executable used by the adopted-window headful case.
add_library(resolute_focus_hook SHARED focus_hook/focus_hook.cpp)
target_include_directories(resolute_focus_hook PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(resolute_focus_hook PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN)
target_link_libraries(resolute_focus_hook PRIVATE shcore user32)
target_link_options(resolute_focus_hook PRIVATE -static)
set_target_properties(resolute_focus_hook PROPERTIES PREFIX "")
resolute_set_warnings(resolute_focus_hook)

add_executable(resolute_flasher WIN32 helpers/flasher.cpp)
target_compile_definitions(resolute_flasher PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN)
target_link_options(resolute_flasher PRIVATE -municode -static)
resolute_set_warnings(resolute_flasher)

add_executable(resolute_framework_sample WIN32 helpers/framework_sample.cpp)
target_link_libraries(resolute_framework_sample PRIVATE ResoluteFramework_static)
target_link_options(resolute_framework_sample PRIVATE -municode -static)
resolute_set_warnings(resolute_framework_sample)
add_test(NAME framework_sample_consumer COMMAND $<TARGET_FILE:resolute_framework_sample>)
set_tests_properties(framework_sample_consumer PROPERTIES LABELS "framework")

# Keep the test runner, its hook DLL, and its flasher helper in one directory so
# focus_guard.cpp always locates resolute_focus_hook.dll beside resolute_tests.exe.
foreach(_t IN ITEMS resolute_tests resolute_focus_hook resolute_flasher resolute_framework_sample)
    set_target_properties(${_t} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests"
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests"
    )
endforeach()

add_dependencies(resolute_tests resolute_focus_hook resolute_flasher resolute_framework_sample)

# ResoluteUI_static defines UNICODE/_UNICODE publicly so Catch2 compiles wmain.
target_link_options(resolute_tests PRIVATE -municode)

list(APPEND CMAKE_MODULE_PATH ${catch2_SOURCE_DIR}/extras)
include(Catch)
catch_discover_tests(resolute_tests ADD_TAGS_AS_LABELS PROPERTIES SKIP_RETURN_CODE 4)

# Memory-safety hardening probe (D00 T01 section 10): verifies _LIBCPP_HARDENING_MODE_FAST
# traps out-of-bounds std::vector::operator[] with exit 0xC000001D.
add_executable(resolute_oob_probe hardening/oob_probe.cpp)
resolute_set_warnings(resolute_oob_probe)
set_target_properties(resolute_oob_probe PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests"
)
add_test(
    NAME hardening_oob_probe
    COMMAND "${CMAKE_COMMAND}" "-DPROBE_EXE=$<TARGET_FILE:resolute_oob_probe>" -P "${CMAKE_CURRENT_SOURCE_DIR}/hardening/run_oob_probe.cmake"
)
set_tests_properties(hardening_oob_probe PROPERTIES LABELS "hardening")

# AddressSanitizer heap-use-after-free probe (D00 T01 section 11): built and registered
# only when RESOLUTE_SANITIZE=address is active.
if(RESOLUTE_SANITIZE STREQUAL "address")
    add_executable(resolute_uaf_probe hardening/uaf_probe.cpp)
    resolute_set_warnings(resolute_uaf_probe)
    set_target_properties(resolute_uaf_probe PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests"
    )
    add_test(
        NAME hardening_uaf_probe
        COMMAND "${CMAKE_COMMAND}" "-DPROBE_EXE=$<TARGET_FILE:resolute_uaf_probe>" -P "${CMAKE_CURRENT_SOURCE_DIR}/hardening/run_uaf_probe.cmake"
    )
    set_tests_properties(hardening_uaf_probe PROPERTIES LABELS "hardening;asan")
endif()

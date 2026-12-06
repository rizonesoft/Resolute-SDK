# CMake -P runner for tests/hardening/uaf_probe.cpp (D00 T01 section 11).
# Passes ONLY when the probe exits nonzero AND prints "AddressSanitizer: heap-use-after-free".

if(NOT DEFINED PROBE_EXE OR "${PROBE_EXE}" STREQUAL "")
    message(FATAL_ERROR "run_uaf_probe.cmake: PROBE_EXE not set")
endif()
if(NOT EXISTS "${PROBE_EXE}")
    message(FATAL_ERROR "run_uaf_probe.cmake: probe executable missing: ${PROBE_EXE}")
endif()

execute_process(
    COMMAND "${PROBE_EXE}"
    TIMEOUT 30
    RESULT_VARIABLE probe_rc
    OUTPUT_VARIABLE probe_out
    ERROR_VARIABLE probe_err
)

set(combined "${probe_out}\n${probe_err}")
if(NOT "${probe_rc}" STREQUAL "0" AND combined MATCHES "AddressSanitizer: heap-use-after-free")
    message(STATUS "asan uaf_probe reported heap-use-after-free as expected (result=${probe_rc})")
    return()
endif()

message(FATAL_ERROR
    "asan uaf_probe did NOT fail with 'AddressSanitizer: heap-use-after-free' "
    "(result='${probe_rc}', stdout='${probe_out}', stderr='${probe_err}')"
)

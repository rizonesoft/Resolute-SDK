# CMake -P runner for tests/hardening/oob_probe.cpp (D00 T01 section 10).
# Passes ONLY when the probe terminates with STATUS_ILLEGAL_INSTRUCTION (0xC000001D),
# which Windows reports as unsigned 3221225501 or signed -1073741795 (or "Illegal instruction").

if(NOT DEFINED PROBE_EXE OR "${PROBE_EXE}" STREQUAL "")
    message(FATAL_ERROR "run_oob_probe.cmake: PROBE_EXE not set")
endif()
if(NOT EXISTS "${PROBE_EXE}")
    message(FATAL_ERROR "run_oob_probe.cmake: probe executable missing: ${PROBE_EXE}")
endif()

execute_process(
    COMMAND "${PROBE_EXE}"
    RESULT_VARIABLE probe_rc
    OUTPUT_VARIABLE probe_out
    ERROR_VARIABLE probe_err
)

if("${probe_rc}" STREQUAL "3221225501"
   OR "${probe_rc}" STREQUAL "-1073741795"
   OR "${probe_rc}" STREQUAL "0xC000001D"
   OR "${probe_rc}" STREQUAL "0xc000001d"
   OR "${probe_rc}" MATCHES "Illegal instruction")
    message(STATUS "hardening oob_probe trapped as expected (result=${probe_rc})")
    return()
endif()

message(FATAL_ERROR
    "hardening oob_probe did NOT trap with 0xC000001D (got result='${probe_rc}', stdout='${probe_out}', stderr='${probe_err}')"
)

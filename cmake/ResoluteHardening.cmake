# The suite's memory-safety hardening policy, in one file, included by
# ResoluteSdk.cmake after ResoluteLinkPolicy.cmake.
#
# Applied at directory scope (unlike ResoluteWarnings.cmake) so fetched
# dependencies inherit the same bounds and control-flow-integrity protections,
# while language-scoping compile definitions and options to C/CXX so Windows
# resource compilation (.rc) is never broken.

if(DEFINED RESOLUTE_HARDENING_APPLIED)
    return()
endif()
set(RESOLUTE_HARDENING_APPLIED TRUE)

if(NOT MSVC)
    # libc++ fast hardening mode (C++ only): traps on checked standard-library
    # preconditions such as out-of-bounds std::vector::operator[] (exit 0xC000001D).
    add_compile_definitions(
        $<$<COMPILE_LANGUAGE:CXX>:_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_FAST>
    )

    # _FORTIFY_SOURCE=2 is enabled for Release only (measured at -O2).
    add_compile_definitions(
        $<$<AND:$<COMPILE_LANGUAGE:C,CXX>,$<CONFIG:Release>>:_FORTIFY_SOURCE=2>
    )

    # Stack smashing protection, zero-initialization of automatic variables,
    # and Control Flow Guard instrumentation (C and C++ only, never RC).
    add_compile_options(
        $<$<COMPILE_LANGUAGE:C,CXX>:-fstack-protector-strong>
        $<$<COMPILE_LANGUAGE:C,CXX>:-ftrivial-auto-var-init=zero>
        $<$<COMPILE_LANGUAGE:C,CXX>:-mguard=cf>
    )

    add_link_options(-mguard=cf)

    # Intel CET shadow-stack compatibility (x86_64 only).
    # Note: -Wl,--cetcompat is refused by lld's MinGW driver ("lld: error: unknown argument");
    # -Wl,-Xlink=-cetcompat forwards the COFF flag directly to lld-link and sets
    # IMAGE_DLL_CHARACTERISTICS_EX_CET_COMPAT in the debug directory.
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|x86_64|X86_64)$")
        add_link_options(-Wl,-Xlink=-cetcompat)
    endif()
endif()

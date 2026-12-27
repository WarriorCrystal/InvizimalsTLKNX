# tls_fix.cmake: -DF=<file.s>. clang reads the thread pointer from TPIDR_EL0; on Horizon it sits in the
# thread's own block, where newlib's __aarch64_read_tp fetches it (devkitA64: -mtp=soft). Same two
# instructions here, in place.
file(READ "${F}" _s)
string(REGEX REPLACE "mrs[ \t]+x([0-9]+), TPIDR_EL0" "mrs\tx\\1, TPIDRRO_EL0\n\tldr\tx\\1, [x\\1, #504]" _s "${_s}")
if(_s MATCHES "TPIDR_EL0")
    message(FATAL_ERROR "${F}: a thread pointer read of another form")
endif()
file(WRITE "${F}" "${_s}")

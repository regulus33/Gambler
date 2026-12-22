# The complex oscillator in the built-in synth: Emilie Gillet's Plaits DSP code (MIT), copied into
# third_party/mutable with the parts of stmlib it needs. See third_party/mutable/README.md.
file(GLOB_RECURSE PlaitsSources CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/mutable/plaits/*.cc"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/mutable/stmlib/*.cc")

add_library(plaits STATIC ${PlaitsSources})
target_include_directories(plaits SYSTEM PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/third_party/mutable")
# TEST selects the desktop code paths (no STM32 headers or flash access).
target_compile_definitions(plaits PUBLIC TEST)
target_compile_features(plaits PRIVATE cxx_std_17)
set_target_properties(plaits PROPERTIES POSITION_INDEPENDENT_CODE ON FOLDER "third_party")
# Upstream code: don't drown our warnings in theirs. Keep it optimised in Debug so the synth stays
# playable and the tests stay quick.
target_compile_options(plaits PRIVATE -w $<$<CONFIG:Debug>:-O2>)
# plaits/user_data.h calls printf in TEST mode without including <cstdio>; Apple's libc++ pulls it
# in by accident, GCC's libstdc++ (the Linux CI runner) does not.
target_compile_options(plaits PRIVATE "SHELL:-include cstdio")

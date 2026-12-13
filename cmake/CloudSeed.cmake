# Reverb A in the built-in synth: Ghost Note Audio's CloudSeedCore (MIT), copied into
# third_party/cloudseed. See third_party/cloudseed/README.md for what's changed.
add_library(cloudseed STATIC
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/cloudseed/Parameters.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/cloudseed/DSP/Biquad.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/cloudseed/DSP/RandomBuffer.cpp")
target_include_directories(cloudseed SYSTEM PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/third_party/cloudseed")
# BUFFER_SIZE: the largest block CloudSeed processes at once (the synth feeds it 12 samples).
target_compile_definitions(cloudseed PUBLIC BUFFER_SIZE=64 MAX_STR_SIZE=32)
target_compile_features(cloudseed PRIVATE cxx_std_17)
set_target_properties(cloudseed PROPERTIES POSITION_INDEPENDENT_CODE ON FOLDER "third_party")
target_compile_options(cloudseed PRIVATE -w $<$<CONFIG:Debug>:-O2>)

# PhonoStethos server build configuration.
# Compiles the application .cpp files and links the libraries used by the server.
# The main Makefile invokes CMake with buildroot-aarch64.cmake for the Raspberry Pi.
# CMake documentation: https://cmake.org/cmake/help/latest/

# Minimum supported CMake version.
cmake_minimum_required(VERSION 3.16)
# Project name and supported languages (CXX means C++).
project(phonostethos_server LANGUAGES C CXX)

# Compile the C++ application using the C++17 standard.
set(CMAKE_CXX_STANDARD 17)
# Require the compiler to support C++17.
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# Use the standard C++17 language mode.
set(CMAKE_CXX_EXTENSIONS OFF)

# Find the POSIX threading support needed for pthreads.
find_package(Threads REQUIRED)

# Find pkg-config, which reads library metadata (.pc files).
find_package(PkgConfig REQUIRED)
# ALSA: microphone capture and headphone playback.
pkg_check_modules(ALSA REQUIRED IMPORTED_TARGET alsa)
# FFTW single-precision library: calculate the FFT.
pkg_check_modules(FFTW3F REQUIRED IMPORTED_TARGET fftw3f)
# libsndfile: read and write WAV recordings.
pkg_check_modules(SNDFILE REQUIRED IMPORTED_TARGET sndfile)
# libudev: detect USB devices and storage events.
pkg_check_modules(UDEV REQUIRED IMPORTED_TARGET libudev)

# Compile these source files into the phonostethos-server executable.
# Each .cpp is compiled into an object file before linking.
add_executable(phonostethos-server
    # AudioDSP thread and ALSA audio I/O.
    src/AudioEngine.cpp
    # Audio filters, gain, limiter and FFT.
    src/DspProcessor.cpp
    # FileIO thread, WAV files and USB storage.
    src/FileIoManager.cpp
    # User-space interface to the LED character device.
    src/LedDriver.cpp
    # Network thread and TCP server.
    src/NetworkManager.cpp
    # Application entry point.
    src/main.cpp
    # Main thread and system state coordination.
    src/SystemController.cpp
    # Binary TCP packet encoding and decoding.
    src/protocol.cpp
)
# Search app/include for our project headers. PRIVATE applies to this target.
target_include_directories(phonostethos-server PRIVATE include)
# Link the executable against pthreads and the four external libraries.
target_link_libraries(phonostethos-server PRIVATE
    # Platform threading flags and libraries.
    Threads::Threads
    # libasound: PCM audio APIs.
    PkgConfig::ALSA
    # libfftw3f: FFT APIs.
    PkgConfig::FFTW3F
    # libsndfile: WAV file APIs.
    PkgConfig::SNDFILE
    # libudev: USB device events.
    PkgConfig::UDEV
)
# Enable GNU/Linux API declarations, including pthread CPU affinity.
target_compile_definitions(phonostethos-server PRIVATE _GNU_SOURCE)
# Enable compiler warnings to help detect programming errors.
target_compile_options(phonostethos-server PRIVATE -Wall -Wextra -Wpedantic)
# Define the CMake install rule. The main Makefile uses its own install command.
install(TARGETS phonostethos-server RUNTIME DESTINATION bin)

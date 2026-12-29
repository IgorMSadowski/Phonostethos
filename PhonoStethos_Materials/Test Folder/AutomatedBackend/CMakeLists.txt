# Private automated tests for the PhonoStethos backend.
# Builds tests using the real application headers and selected source files.
# PHONO_BUILD_SERVER controls whether the optional hardware-library integration tests are built.

# Minimum supported CMake version.
cmake_minimum_required(VERSION 3.16)
# Name of this separate test project.
project(phonostethos_tests LANGUAGES C CXX)

# Match the application C++17 standard.
set(CMAKE_CXX_STANDARD 17)
# Require C++17 support.
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# Use standard C++17 language mode.
set(CMAKE_CXX_EXTENSIONS OFF)

# Build the standalone tests against the current server source.
set(APP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../PhonoStethos_Code/app")
# Enable the integration tests that need the server libraries.
option(PHONO_BUILD_SERVER "Also build server integration tests" ON)
# Find pthread support for the synchronization tests.
find_package(Threads REQUIRED)
# Allow CTest to discover and execute the test programs.
enable_testing()
# Test the bandpass filter independently.
add_executable(band-pass-filter-test "band_pass_filter_test.cpp")
target_include_directories(band-pass-filter-test PRIVATE "${APP_DIR}/include")
target_compile_options(band-pass-filter-test PRIVATE -Wall -Wextra -Wpedantic)
add_test(NAME band-pass-filter-test COMMAND band-pass-filter-test)

# Compile the actual protocol implementation into the protocol test.
add_executable(protocol-test protocol_test.cpp "${APP_DIR}/src/protocol.cpp")
target_include_directories(protocol-test PRIVATE "${APP_DIR}/include")
target_compile_options(protocol-test PRIVATE -Wall -Wextra -Wpedantic)
add_test(NAME protocol-test COMMAND protocol-test)

# Test shared runtime types, buffers and queues.
add_executable(architecture-test "architecture_test.cpp")
target_include_directories(architecture-test PRIVATE "${APP_DIR}/include")
target_compile_options(architecture-test PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(architecture-test PRIVATE Threads::Threads)
add_test(NAME architecture-test COMMAND architecture-test)

# Exercise the real pthread synchronization mechanisms.
add_executable(pthread-sync-test "pthread_sync_test.cpp")
target_include_directories(pthread-sync-test PRIVATE "${APP_DIR}/include")
target_link_libraries(pthread-sync-test PRIVATE Threads::Threads)
add_test(NAME pthread-sync-test COMMAND pthread-sync-test)

# Build the optional server and integration tests.
if(PHONO_BUILD_SERVER)
    # Build the server for integration testing using the original application sources.
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(ALSA REQUIRED IMPORTED_TARGET alsa)
    pkg_check_modules(UDEV REQUIRED IMPORTED_TARGET libudev)
    pkg_check_modules(FFTW3F REQUIRED IMPORTED_TARGET fftw3f)
    pkg_check_modules(SNDFILE REQUIRED IMPORTED_TARGET sndfile)

    file(GLOB SERVER_SOURCES CONFIGURE_DEPENDS "${APP_DIR}/src/*.cpp")
    add_executable(phonostethos-server ${SERVER_SOURCES})
    target_include_directories(phonostethos-server PRIVATE "${APP_DIR}/include")
    target_compile_definitions(phonostethos-server PRIVATE _GNU_SOURCE)
    target_compile_options(phonostethos-server PRIVATE -Wall -Wextra -Wpedantic)
    target_link_libraries(phonostethos-server PRIVATE Threads::Threads
        PkgConfig::ALSA PkgConfig::FFTW3F PkgConfig::SNDFILE PkgConfig::UDEV)
    set_target_properties(phonostethos-server PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/server")
    # Test the DSP, WAV handling and LED interface using the server source files.
    add_executable(runtime-test "runtime_test.cpp"
        "${APP_DIR}/src/DspProcessor.cpp"
        "${APP_DIR}/src/FileIoManager.cpp" "${APP_DIR}/src/LedDriver.cpp")
    target_include_directories(runtime-test PRIVATE "${APP_DIR}/include")
    target_link_libraries(runtime-test PRIVATE Threads::Threads
        PkgConfig::FFTW3F PkgConfig::SNDFILE)
    add_test(NAME runtime-test COMMAND runtime-test)
    # Headless end-to-end check using ALSA null and temporary storage/LED files.
    if(NOT CMAKE_CROSSCOMPILING)
        # Locate Python to run the TCP integration test on the laptop.
        find_package(Python3 QUIET COMPONENTS Interpreter)
        if(Python3_Interpreter_FOUND)
            add_test(NAME controller-tcp-test
                COMMAND ${Python3_EXECUTABLE}
                    "${CMAKE_CURRENT_SOURCE_DIR}/controller_tcp_test.py"
                    $<TARGET_FILE:phonostethos-server>)
            # Stop the integration test if it takes longer than 20 seconds.
            set_tests_properties(controller-tcp-test PROPERTIES TIMEOUT 20)
        endif()
    endif()
endif()

# Tests use assert(); keep assertions active even in a Release build.
foreach(test_target band-pass-filter-test protocol-test architecture-test pthread-sync-test)
    target_compile_options(${test_target} PRIVATE -UNDEBUG)
endforeach()
if(TARGET runtime-test)
    target_compile_options(runtime-test PRIVATE -UNDEBUG)
endif()

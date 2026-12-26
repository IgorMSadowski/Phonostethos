# Optional automated tests for the application source.
add_executable(band-pass-filter-test "${PHONO_TEST_DIR}/band_pass_filter_test.cpp")
target_include_directories(band-pass-filter-test PRIVATE include)
target_compile_options(band-pass-filter-test PRIVATE -Wall -Wextra -Wpedantic)
add_test(NAME band-pass-filter-test COMMAND band-pass-filter-test)

add_executable(protocol-test "${PHONO_TEST_DIR}/protocol_test.cpp")
target_link_libraries(protocol-test PRIVATE phonostethos-protocol)
target_compile_options(protocol-test PRIVATE -Wall -Wextra -Wpedantic)
add_test(NAME protocol-test COMMAND protocol-test)

add_executable(architecture-test "${PHONO_TEST_DIR}/architecture_test.cpp")
target_include_directories(architecture-test PRIVATE include)
target_compile_options(architecture-test PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(architecture-test PRIVATE Threads::Threads)
add_test(NAME architecture-test COMMAND architecture-test)

add_executable(pthread-sync-test "${PHONO_TEST_DIR}/pthread_sync_test.cpp")
target_include_directories(pthread-sync-test PRIVATE include)
target_link_libraries(pthread-sync-test PRIVATE Threads::Threads)
add_test(NAME pthread-sync-test COMMAND pthread-sync-test)

if(PHONO_BUILD_SERVER)
    add_executable(runtime-test "${PHONO_TEST_DIR}/runtime_test.cpp"
        src/DspProcessor.cpp src/FileIoManager.cpp src/LedDriver.cpp)
    target_include_directories(runtime-test PRIVATE include)
    target_link_libraries(runtime-test PRIVATE Threads::Threads
        PkgConfig::FFTW3F PkgConfig::SNDFILE)
    add_test(NAME runtime-test COMMAND runtime-test)
    # Headless end-to-end check using ALSA null and temporary storage/LED files.
    if(NOT CMAKE_CROSSCOMPILING)
        find_package(Python3 QUIET COMPONENTS Interpreter)
        if(Python3_Interpreter_FOUND)
            add_test(NAME controller-tcp-test
                COMMAND ${Python3_EXECUTABLE}
                    "${PHONO_TEST_DIR}/controller_tcp_test.py"
                    $<TARGET_FILE:phonostethos-server>)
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

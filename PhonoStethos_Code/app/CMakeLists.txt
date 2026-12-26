cmake_minimum_required(VERSION 3.16)
project(phonostethos_server LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(PHONO_BUILD_SERVER "Build the Raspberry Pi hardware server" ON)

find_package(Threads REQUIRED)

# Share the C++ wire implementation between the server and its protocol test.
add_library(phonostethos-protocol STATIC src/protocol.cpp)
target_include_directories(phonostethos-protocol PUBLIC include)
target_compile_options(phonostethos-protocol PRIVATE -Wall -Wextra -Wpedantic)

if(PHONO_BUILD_SERVER)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(ALSA REQUIRED IMPORTED_TARGET alsa)
    pkg_check_modules(FFTW3F REQUIRED IMPORTED_TARGET fftw3f)
    pkg_check_modules(SNDFILE REQUIRED IMPORTED_TARGET sndfile)
    pkg_check_modules(UDEV REQUIRED IMPORTED_TARGET libudev)

    add_executable(phonostethos-server
        src/AudioEngine.cpp
        src/DspProcessor.cpp
        src/FileIoManager.cpp
        src/LedDriver.cpp
        src/NetworkManager.cpp
        src/main.cpp
        src/SystemController.cpp
    )
    target_include_directories(phonostethos-server PRIVATE include)
    target_link_libraries(phonostethos-server PRIVATE
        Threads::Threads
        phonostethos-protocol
        PkgConfig::ALSA
        PkgConfig::FFTW3F
        PkgConfig::SNDFILE
        PkgConfig::UDEV
    )
    target_compile_definitions(phonostethos-server PRIVATE _GNU_SOURCE)
    target_compile_options(phonostethos-server PRIVATE -Wall -Wextra -Wpedantic)
    install(TARGETS phonostethos-server RUNTIME DESTINATION bin)
endif()

# Tests are kept outside the deliverable. Enable them from the full project checkout.
option(BUILD_TESTING "Build PhonoStethos automated tests" OFF)
if(BUILD_TESTING)
    include(CTest)
    set(PHONO_TEST_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../PhonoStethos_Materials/Test Folder/AutomatedBackend" CACHE PATH "Automated test source directory")
    if(NOT EXISTS "${PHONO_TEST_DIR}/Tests.cmake")
        message(FATAL_ERROR "Automated tests not found. Set PHONO_TEST_DIR to their directory.")
    endif()
    include("${PHONO_TEST_DIR}/Tests.cmake")
endif()

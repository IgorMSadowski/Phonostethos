/**
 * runtime_test.cpp - checks runtime with a small repeatable program.
 *
 * CONNECTIONS: The includes below identify the real project APIs/libraries under test. Its Makefile or app/CMakeLists.txt builds this test separately from the production server. Read the neighboring README before running a hardware test.
 *
 * FUNCTIONS:
 * - await_result(): await result.
 * - main(): run this standalone test and return success only if its checks pass.
 * - leds(): leds.
 * - led_bytes(): led bytes.
 */

// API DOCUMENTATION FOR THIS FILE:
// POSIX descriptor open/flags; related read/write/close system calls:
// https://man7.org/linux/man-pages/man2/open.2.html
// These links document external library/OS APIs; project class methods are
// implemented in the corresponding project headers and source files.


// Include the DspProcessor class/types used here; performs live band-pass filtering, gain/limiting and rolling FFT analysis.
#include "phonostethos/DspProcessor.h"
#include <filesystem>
#include <vector>
// Include the LedDriver class/types used here; wraps the LED character-device descriptor in user space.
#include "phonostethos/LedDriver.h"

// Include fixed-size sample and byte arrays whose capacity is known at compile time.
#include <array>
// Include assertions that stop a test when an expected result is false.
#include <cassert>
// Include trigonometry, square roots, logarithms and finite-value checks.
#include <cmath>
// Include process exit, allocation or numeric conversion functions.
#include <cstdlib>
// Include read mount information through a C++ input stream.
#include <fstream>
// Include file type/identity metadata and permission bits.
#include <sys/stat.h>
// Include POSIX descriptor read/write/close and synchronization calls.
#include <unistd.h>


// Run this standalone test and return success only if its checks pass.
int main() {
    // A known 500 Hz sine should produce a 0.25 peak at FFT bin 64.
    // Declare dsp for this operation.
    DspProcessor dsp;
    // Planning before any worker starts.
    assert(dsp.initialize());
    // Complete this expression or declaration.
    std::array<int16_t, 1024> sine{};
    // Visit the specified items/indexes in order.
    for (size_t i = 0; i < sine.size(); ++i) {
        // Set sine[i] to static_cast<int16_t>(8192 * std::sin(2 * kPi * 500 * i / 8000)).
        sine[i] = static_cast<int16_t>(8192 * std::sin(2 * kPi * 500 * i / 8000));
    }
    // Complete this expression or declaration.
    std::array<float, 512> spectrum{};
    // Call dsp.computeFFT with the arguments shown here.
    dsp.computeFFT(sine.data(), spectrum.data(), 512);
    // Verify this expected result; fail the test if it is not satisfied.
    assert(!dsp.fftReady());
    // Call dsp.computeFFT with the arguments shown here.
    dsp.computeFFT(sine.data() + 512, spectrum.data(), 512);
    // Verify this expected result; fail the test if it is not satisfied.
    assert(dsp.fftReady());
    // Verify this expected result; fail the test if it is not satisfied.
    assert(std::abs(spectrum[64] - 0.25F) < 0.003F);
    // Visit the specified items/indexes in order.
    for (size_t i = 0; i < sine.size(); ++i) {
        // Verify this expected result; fail the test if it is not satisfied.
        assert(dsp.waveform()[i] == static_cast<float>(sine[i]) / 32768);
    }
    // Complete this expression or declaration.
    std::array<float, 4> levels{{-40000, -12.5F, 12.5F, 40000}};
    // Complete this expression or declaration.
    std::array<int16_t, 4> limited{};
    // Call dsp.applyGainWithLimiter with the arguments shown here.
    dsp.applyGainWithLimiter(levels.data(), limited.data(), 4, 2);
    // Verify this expected result; fail the test if it is not satisfied.
    assert((limited == std::array<int16_t, 4>{{-32768, -25, 25, 32767}}));

    // Initialize directory to "/tmp/phonostethos-runtime-XXXXXX".
    char directory[] = "/tmp/phonostethos-runtime-XXXXXX";
    // Verify this expected result; fail the test if it is not satisfied.
    assert(mkdtemp(directory));
    // Test user-space masks without touching GPIO or loading a module.
    // Initialize led path to std::filesystem::path(directory) / "led-bytes".
    const auto led_path = std::filesystem::path(directory) / "led-bytes";
    { std::ofstream create(led_path); }
    // Begin this local scope; scoped locks release when it ends.
    {
        LedDriver leds(led_path.string());
        // Verify this expected result; fail the test if it is not satisfied.
        assert(leds.openDriver());
        // HEART + GENERAL
        assert(leds.writeByte(0x05));
        // All three mode LEDs
        assert(leds.writeByte(0x07));
        // All off
        assert(leds.writeByte(0x00));
    // 00 on close
    }
    std::ifstream led_bytes(led_path, std::ios::binary);
    const std::vector<unsigned char> actual((std::istreambuf_iterator<char>(led_bytes)), {});
    // Verify this expected result; fail the test if it is not satisfied.
    assert((actual == std::vector<unsigned char>{0x05, 0x07, 0x00, 0x00}));
    std::filesystem::remove_all(directory);
}

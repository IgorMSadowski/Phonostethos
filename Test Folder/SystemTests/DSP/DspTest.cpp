/**
 * DspTest.cpp - checks Dsp Test with a small repeatable program.
 *
 * CONNECTIONS: The includes below identify the real project APIs/libraries under test. Its Makefile or app/CMakeLists.txt builds this test separately from the production server. Read the neighboring README before running a hardware test.
 *
 * FUNCTIONS:
 * - measure(): measure.
 * - main(): run this standalone test and return success only if its checks pass.
 */



// Test the actual project's DSP class using known signals instead of a microphone.
// Include the DspProcessor class/types used here; performs live band-pass filtering, gain/limiting and rolling FFT analysis.
#include "phonostethos/DspProcessor.h"
// Include the protocol class/types used here; defines and validates the client/server binary protocol.
#include "phonostethos/protocol.h"
// Include trigonometry, square roots, logarithms and finite-value checks.
#include <cmath>
// Include C-style file/console formatting used by this file.
#include <cstdio>

// Allow the names in this namespace without repeating its prefix.
using namespace phono_app;

// Measure output/input RMS after skipping the first half-second of settling.
static double measure(DspProcessor& dsp, FilterMode mode, double frequency) {
    // Declare input for this operation.
    float input[8000];
    // Declare output for this operation.
    float output[8000];
    // Visit the specified items/indexes in order.
    for (int i = 0; i < 8000; i++) {
        // Set input[i] to std::sin(2.0 * kPi * frequency * i / kSampleRate).
        input[i] = std::sin(2.0 * kPi * frequency * i / kSampleRate);
    }
    // Call dsp.reset with the arguments shown here.
    dsp.reset();
    // Call dsp.applyBandpass with the arguments shown here.
    dsp.applyBandpass(input, output, 8000, mode);
    // Initialize input energy to 0.
    double input_energy = 0;
    // Initialize output energy to 0.
    double output_energy = 0;
    // Visit the specified items/indexes in order.
    for (int i = 4000; i < 8000; i++) {
        // Update input energy using += input[i] * input[i].
        input_energy += input[i] * input[i];
        // Update output energy using += output[i] * output[i].
        output_energy += output[i] * output[i];
    }
    // Return std::sqrt(output_energy / input_energy) to the caller.
    return std::sqrt(output_energy / input_energy);
}

// Run this standalone test and return success only if its checks pass.
int main() {
    // Declare dsp for this operation.
    DspProcessor dsp;
    // Test the condition !dsp.initialize().
    if (!dsp.initialize()) {
        // Print the diagnostic or test result for the operator.
        std::fprintf(stderr, "FAIL: could not initialize the project's FFTW plan\n");
        // Return 1 to the caller.
        return 1;
    }
    // Initialize names to {"GENERAL", "HEART", "LUNG"}.
    const char* names[3] = {"GENERAL", "HEART", "LUNG"};
    // Initialize frequencies to {5, 50, 200, 500, 1500, 3000}.
    double frequencies[6] = {5, 50, 200, 500, 1500, 3000};
    std::puts("Measured filter response (dB relative to input):");
    // Visit the specified items/indexes in order.
    for (int mode = 0; mode < 3; mode++) {
        // Print the diagnostic or test result for the operator.
        std::printf("%s:", names[mode]);
        // Visit the specified items/indexes in order.
        for (double frequency : frequencies) {
            // Initialize ratio to measure(dsp, static_cast<FilterMode>(mode), frequency).
            double ratio = measure(dsp, static_cast<FilterMode>(mode), frequency);
            // Print the diagnostic or test result for the operator.
            std::printf("  %.0fHz=%+.1fdB", frequency, 20.0 * std::log10(ratio));
        }
        std::puts("");
        // Test the condition measure(dsp, static_cast<FilterMode>(mode), 200) < 0.85.
        if (measure(dsp, static_cast<FilterMode>(mode), 200) < 0.85) {
            // Print the diagnostic or test result for the operator.
            std::fprintf(stderr, "FAIL: %s excessively reduced its 200 Hz passband\n", names[mode]);
            // Return 1 to the caller.
            return 1;
        }
    }
    // Test the condition measure(dsp, FilterMode::GENERAL, 5) > 0.1 ||.
    // Call measure with the arguments shown here.
    // Call measure with the arguments shown here.
    // Call measure with the arguments shown here.
    if (measure(dsp, FilterMode::GENERAL, 5) > 0.1 ||
        measure(dsp, FilterMode::GENERAL, 3000) > 0.1 ||
        measure(dsp, FilterMode::HEART, 1500) > 0.1 ||
        measure(dsp, FilterMode::LUNG, 50) > 0.1) {
        // Print the diagnostic or test result for the operator.
        std::fprintf(stderr, "FAIL: an out-of-band tone was not reduced by at least 20 dB\n");
        // Return 1 to the caller.
        return 1;
    }
    std::puts("PASS: all three actual filter profiles pass/reject the expected tones");

    // Test the same gain codes sent by the GUI, including all fractional choices.
    // Initialize codes to {phono::protocol::GAIN_HALF, phono::protocol::GAIN_THREE_QUARTERS.
    unsigned codes[6] = {phono::protocol::GAIN_HALF, phono::protocol::GAIN_THREE_QUARTERS,
                        // Complete this expression or declaration.
                        phono::protocol::GAIN_FOUR_FIFTHS, 1, 2, 20};
    // Initialize expected to {500, 750, 800, 1000, 2000, 20000}.
    int expected[6] = {500, 750, 800, 1000, 2000, 20000};
    // Initialize input to {1000}.
    float input[1] = {1000};
    // Declare output for this operation.
    int16_t output[1];
    // Visit the specified items/indexes in order.
    for (int i = 0; i < 6; i++) {
        // Initialize gain to phono::protocol::gain_multiplier(codes[i]).
        float gain = phono::protocol::gain_multiplier(codes[i]);
        // Call dsp.applyGainWithLimiter with the arguments shown here.
        dsp.applyGainWithLimiter(input, output, 1, gain);
        // Print the diagnostic or test result for the operator.
        std::printf("Gain code %u -> %.2fx: 1000 -> %d\n", codes[i], gain, output[0]);
        // Test the condition output[0] != expected[i]. If true, return 1 to the caller.
        if (output[0] != expected[i]) return 1;
    }
    // Initialize loud to {30000, -30000}.
    float loud[2] = {30000, -30000};
    // Declare limited for this operation.
    int16_t limited[2];
    // Call dsp.applyGainWithLimiter with the arguments shown here.
    dsp.applyGainWithLimiter(loud, limited, 2, 20);
    // Test the condition limited[0] != 32767 || limited[1] != -32768.
    if (limited[0] != 32767 || limited[1] != -32768) {
        // Print the diagnostic or test result for the operator.
        std::fprintf(stderr, "FAIL: limiter did not clamp to PCM16 limits\n");
        // Return 1 to the caller.
        return 1;
    }
    std::puts("PASS: gain codes, attenuation, amplification and limiter");

    // The project uses a Hann window and a rolling 1024-point FFT with 512-sample hops.
    // Declare sine for this operation.
    int16_t sine[1024];
    // Declare magnitudes for this operation.
    float magnitudes[512];
    // Visit the specified items/indexes in order.
    for (int i = 0; i < 1024; i++) {
        // Set sine[i] to static_cast<int16_t>(8192.0 * std::sin(2.0 * kPi * 500 * i / kSampleRate)).
        sine[i] = static_cast<int16_t>(8192.0 * std::sin(2.0 * kPi * 500 * i / kSampleRate));
    }
    // Call dsp.reset with the arguments shown here.
    dsp.reset();
    // Call dsp.computeFFT with the arguments shown here.
    dsp.computeFFT(sine, magnitudes, 512);
    // Only half a window is available.
    if (dsp.fftReady()) return 1;
    // Call dsp.computeFFT with the arguments shown here.
    dsp.computeFFT(sine + 512, magnitudes, 512);
    // Test the condition !dsp.fftReady() || std::fabs(magnitudes[64] - 0.25F) > 0.003F.
    if (!dsp.fftReady() || std::fabs(magnitudes[64] - 0.25F) > 0.003F) {
        // Print the diagnostic or test result for the operator.
        std::fprintf(stderr, "FAIL: expected project FFT bin 64 at amplitude 0.25\n");
        // Return 1 to the caller.
        return 1;
    }
    // Print the diagnostic or test result for the operator.
    std::printf("PASS: project's windowed FFT, 500 Hz bin 64 = %.4f\n", magnitudes[64]);
    // Return 0 to the caller.
    return 0;
}

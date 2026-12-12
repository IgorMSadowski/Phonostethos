/**
 * band_pass_filter_test.cpp - checks band pass filter with a small repeatable program.
 *
 * CONNECTIONS: The includes below identify the real project APIs/libraries under test. Its Makefile or app/CMakeLists.txt builds this test separately from the production server. Read the neighboring README before running a hardware test.
 *
 * FUNCTIONS:
 * - output_rms(): output rms.
 * - main(): run this standalone test and return success only if its checks pass.
 */



// Include the BandPassFilter class/types used here; implements the floating-point high-pass/low-pass biquad cascade.
#include "phonostethos/BandPassFilter.h"

// Include trigonometry, square roots, logarithms and finite-value checks.
#include <cmath>
// Include size_t for sizes and array indexes.
#include <cstddef>
// Include integer types with exact bit widths used by PCM and the binary protocol.
#include <cstdint>
// Include console diagnostics and test results.
#include <iostream>

// Allow the names in this namespace without repeating its prefix.
using namespace std;

// Keep these declarations in the project namespace and avoid global name collisions.
namespace {
double output_rms(phono_app::BandPassFilter& filter, double frequency) {
    // Pi used when converting filter frequency to radians per sample.
    constexpr double kPi = 3.14159265358979323846;
    // Initialize k Rate to 8000.0.
    constexpr double kRate = 8000.0;
    // Initialize k Samples to 8000.
    constexpr size_t kSamples = 8000;
    // Initialize k Skip to 1000.
    constexpr size_t kSkip = 1000;
    // Call filter.reset with the arguments shown here.
    filter.reset();
    // Initialize sum squares to 0.0.
    double sum_squares = 0.0;
    // Visit the specified items/indexes in order.
    for (size_t i = 0; i < kSamples; ++i) {
        // Call sin with the arguments shown here.
        const auto input =
            sin(2.0 * kPi * frequency * i / kRate);
        // Initialize output to filter.process(input).
        const auto output = filter.process(input);
        // Test the condition i >= kSkip. If true, update sum squares using += output * output.
        if (i >= kSkip) sum_squares += output * output;
    }
    // Return sqrt(sum_squares / (kSamples - kSkip)) to the caller.
    return sqrt(sum_squares / (kSamples - kSkip));
}
}

// Run this standalone test and return success only if its checks pass.
int main() {
    // Declare general for this operation.
    phono_app::BandPassFilter general;
    // Declare heart for this operation.
    phono_app::BandPassFilter heart;
    // Declare lung for this operation.
    phono_app::BandPassFilter lung;
    // Call general.configure with the arguments shown here.
    general.configure(20.0, 2000.0, 8000.0);
    // Call heart.configure with the arguments shown here.
    heart.configure(20.0, 600.0, 8000.0);
    // Call lung.configure with the arguments shown here.
    lung.configure(100.0, 1000.0, 8000.0);

    // Initialize general low to output_rms(general, 50.0).
    const auto general_low = output_rms(general, 50.0);
    // Initialize lung low to output_rms(lung, 50.0).
    const auto lung_low = output_rms(lung, 50.0);
    // Test the condition lung_low >= general_low * 0.35.
    if (lung_low >= general_low * 0.35) {
        // Print the diagnostic or test result for the operator.
        cerr << "Lung filter did not attenuate frequencies below 100 Hz\n";
        // Return 1 to the caller.
        return 1;
    }

    // Initialize general high to output_rms(general, 1500.0).
    const auto general_high = output_rms(general, 1500.0);
    // Initialize heart high to output_rms(heart, 1500.0).
    const auto heart_high = output_rms(heart, 1500.0);
    // Test the condition heart_high >= general_high * 0.35.
    if (heart_high >= general_high * 0.35) {
        // Print the diagnostic or test result for the operator.
        cerr << "Heart filter did not attenuate frequencies above 600 Hz\n";
        // Return 1 to the caller.
        return 1;
    }

    // Test the condition output_rms(general, 500.0) <= 0.5 ||.
    // Call output_rms with the arguments shown here.
    // Call output_rms with the arguments shown here.
    if (output_rms(general, 500.0) <= 0.5 ||
        output_rms(heart, 500.0) <= 0.5 ||
        output_rms(lung, 500.0) <= 0.5) {
        // Print the diagnostic or test result for the operator.
        cerr << "A filter attenuated a frequency inside its passband\n";
        // Return 1 to the caller.
        return 1;
    }
    // Return 0 to the caller.
    return 0;
}

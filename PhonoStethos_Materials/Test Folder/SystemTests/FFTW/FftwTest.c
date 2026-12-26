/**
 * FftwTest.c - checks Fftw Test with a small repeatable program.
 *
 * CONNECTIONS: The includes below identify the real project APIs/libraries under test. Its Makefile or app/CMakeLists.txt builds this test separately from the production server. Read the neighboring README before running a hardware test.
 *
 * FUNCTIONS:
 * - main(): run this standalone test and return success only if its checks pass.
 */

// API DOCUMENTATION FOR THIS FILE:
// FFTW: real-to-complex planning/execution and single-precision fftwf APIs:
// https://www.fftw.org/fftw3_doc/
// These links document external library/OS APIs; project class methods are
// implemented in the corresponding project headers and source files.


// Include C bool, true and false.
#include <stdbool.h>
// Test the FFTW3f library directly, independently of the microphone and GUI.
// API reference: https://www.fftw.org/fftw3_doc/One_002dDimensional-DFTs-of-Real-Data.html
// Include single-precision FFTW plans, complex output arrays and FFT execution APIs.
#include <fftw3.h>
// Include trigonometric functions and floating-point magnitude calculations.
#include <math.h>
// Include printf/fprintf/puts console diagnostics.
#include <stdio.h>

// Run this standalone test and return success only if its checks pass.
int main(void) {
    // Give the following named choices distinct typed values.
    enum { count = 1024 };
    // Initialize rate to 8000.
    const int rate = 8000;
    // Initialize pi to 3.14159265358979323846.
    const double pi = 3.14159265358979323846;
    // Declare input for this operation.
    float input[count];
    // Real FFT: 1024 inputs -> 513 complex bins.
    fftwf_complex output[count / 2 + 1];

    // Visit the specified items/indexes in order.
    for (int i = 0; i < count; i++) {
        // Set input[i] to sin(2.0 * pi * 1000.0 * i / rate).
        input[i] = sin(2.0 * pi * 1000.0 * i / rate);
    }
    /* API: fftwf_plan_dft_r2c_1d
     * Documentation: https://www.fftw.org/fftw3_doc/
     * Prepare a real-to-complex single-precision transform. FFTW_ESTIMATE avoids
     * expensive planning. Planning is done once, before processing samples.
     */
    // Initialize plan to fftwf_plan_dft_r2c_1d(count, input, output, FFTW_ESTIMATE).
    fftwf_plan plan = fftwf_plan_dft_r2c_1d(count, input, output, FFTW_ESTIMATE);
    // Test the condition plan == NULL.
    if (plan == NULL) {
        // Print the diagnostic or test result for the operator.
        fprintf(stderr, "FAIL: FFTW could not create a plan\n");
        // Return 1 to the caller.
        return 1;
    }
    // API: fftwf_execute runs the prepared plan on its input/output arrays.
    // Call fftwf_execute with the arguments shown here.
    fftwf_execute(plan);
    // Ignore DC when searching for the sine's frequency.
    int peak_bin = 1;
    // Initialize peak to 0.
    float peak = 0;
    // Visit the specified items/indexes in order.
    for (int bin = 1; bin < count / 2; bin++) {
        // FFTW's raw transform is unnormalized. A real sine needs 2/N scaling.
        // Initialize magnitude to 2.0F * hypot(output[bin][0], output[bin][1]) / count.
        float magnitude = 2.0F * hypot(output[bin][0], output[bin][1]) / count;
        // Test the condition magnitude > peak.
        if (magnitude > peak) {
            // Set peak to magnitude.
            peak = magnitude;
            // Set peak bin to bin.
            peak_bin = bin;
        }
    }
    // Initialize frequency to (float)(peak_bin * rate) / count.
    float frequency = (float)(peak_bin * rate) / count;
    // Print the diagnostic or test result for the operator.
    printf("Peak: bin %d, %.2f Hz, amplitude %.4f\n", peak_bin, frequency, peak);
    // API: fftwf_destroy_plan releases the plan after its last execution.
    // Call fftwf_destroy_plan with the arguments shown here.
    fftwf_destroy_plan(plan);
    // Test the condition peak_bin != 128 || fabs(peak - 1.0F) > 0.001F.
    if (peak_bin != 128 || fabs(peak - 1.0F) > 0.001F) {
        // Print the diagnostic or test result for the operator.
        fprintf(stderr, "FAIL: expected bin 128, 1000 Hz, amplitude 1.0\n");
        // Return 1 to the caller.
        return 1;
    }
    // Call puts with the arguments shown here.
    puts("PASS: FFTW3f plan, execution, frequency and amplitude scaling");
    // Return 0 to the caller.
    return 0;
}

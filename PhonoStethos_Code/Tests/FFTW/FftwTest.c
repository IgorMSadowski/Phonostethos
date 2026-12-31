/**
 * Test FFTW with a generated 1000 Hz sine wave.
 * FFTW documentation: https://www.fftw.org/fftw3_doc/
 */
#include <stdio.h>  // printf
#include <math.h>   // sinf, hypotf, fabsf
#include <fftw3.h>  // FFTW API

#define N 1024
#define RATE 8000
#define PI 3.14159265358979323846

int main(void) {
    float input[N];
    fftwf_complex output[N / 2 + 1];

    // Generate a 1000 Hz sine wave with amplitude 1.
    for (int i = 0; i < N; i++)
        input[i] = sinf(2 * PI * 1000 * i / RATE);

    // Prepare a single-precision real-to-complex FFT.
    // FFTW_ESTIMATE selects a plan without lengthy measurements.
    fftwf_plan plan = fftwf_plan_dft_r2c_1d(N, input, output, FFTW_ESTIMATE);
    if (plan == NULL) {
        printf("FAIL: FFT plan creation\n");
        return 1;
    }

    // Execute the FFT using the input and output arrays in the plan.
    fftwf_execute(plan);

    // Find the positive-frequency bin with the largest amplitude.
    int peak_bin = 1;
    float peak = 0;
    for (int bin = 1; bin < N / 2; bin++) {
        // Combine the real and imaginary parts and normalize the amplitude.
        float amplitude = 2 * hypotf(output[bin][0], output[bin][1]) / N;
        if (amplitude > peak) {
            peak = amplitude;
            peak_bin = bin;
        }
    }

    float frequency = (float)peak_bin * RATE / N;
    printf("Peak: bin %d, %.2f Hz, amplitude %.3f\n", peak_bin, frequency, peak);

    // Release the FFTW plan.
    fftwf_destroy_plan(plan);

    // Expected bin = 1000 * 1024 / 8000 = 128.
    if (peak_bin != 128 || fabsf(peak - 1) > 0.001f) {
        printf("FAIL: unexpected FFT result\n");
        return 1;
    }
    printf("PASS: FFTW\n");
    return 0;
}

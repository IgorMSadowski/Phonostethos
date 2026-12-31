/**
 * Test the project's DspProcessor: band-pass filters, gain, limiter and FFT.
 * Uses generated sine waves so no audio hardware is required.
 */
#include "phonostethos/DspProcessor.h"  // Actual project DSP class
#include <cmath>                       // sin, sqrt, log10, fabs
#include <cstdio>                      // printf

const int RATE = 8000;
const double PI = 3.14159265358979323846;

// Measure the ratio between filtered and original RMS amplitudes.
double measure(DspProcessor& dsp, FilterMode mode, int frequency) {
    float input[RATE], output[RATE];

    // Generate one second of audio.
    for (int i = 0; i < RATE; i++)
        input[i] = sin(2 * PI * frequency * i / RATE);

    dsp.reset();
    dsp.applyBandpass(input, output, RATE, mode);

    // Use the last half-second to allow the filter to settle.
    double input_energy = 0, output_energy = 0;
    for (int i = RATE / 2; i < RATE; i++) {
        input_energy += input[i] * input[i];
        output_energy += output[i] * output[i];
    }

    // The sample counts cancel when dividing the two RMS values.
    return sqrt(output_energy / input_energy);
}

int main() {
    DspProcessor dsp;
    if (!dsp.initialize()) {
        printf("FAIL: DSP initialization\n");
        return 1;
    }

    // 1. Test one in-band and one out-of-band tone for each profile.
    FilterMode modes[] = {FilterMode::GENERAL, FilterMode::HEART, FilterMode::LUNG};
    const char* names[] = {"GENERAL", "HEART", "LUNG"};
    int blocked[] = {3000, 1500, 50};

    for (int i = 0; i < 3; i++) {
        double pass = measure(dsp, modes[i], 200);
        double reject = measure(dsp, modes[i], blocked[i]);
        printf("%s: 200 Hz = %.1f dB; %d Hz = %.1f dB\n",
               names[i], 20 * log10(pass), blocked[i], 20 * log10(reject));

        // Keep at least 85% of the in-band amplitude; reject at least 90%.
        if (!(pass >= 0.85 && reject <= 0.1)) {
            printf("FAIL: filter\n");
            return 1;
        }
    }

    // 2. Test attenuation, amplification and PCM16 clipping.
    float input[] = {1000, 30000, -30000};
    int16_t output[3];

    dsp.applyGainWithLimiter(input, output, 1, 0.5f);
    printf("Gain 0.5: 1000 -> %d\n", output[0]);
    if (output[0] != 500) return 1;

    dsp.applyGainWithLimiter(input, output, 3, 2.0f);
    printf("Gain 2: %d; limits: %d, %d\n", output[0], output[1], output[2]);
    if (output[0] != 2000 || output[1] != 32767 || output[2] != -32768)
        return 1;

    // 3. Test the real DSP FFT with two blocks of 512 samples.
    dsp.reset();
    int16_t samples[1024];
    float magnitudes[512];

    // Generate a 500 Hz PCM16 sine wave at one quarter of full scale.
    for (int i = 0; i < 1024; i++)
        samples[i] = 8192 * sin(2 * PI * 500 * i / RATE);

    dsp.computeFFT(samples, magnitudes, 512);
    if (dsp.fftReady()) return 1;

    dsp.computeFFT(samples + 512, magnitudes, 512);
    if (!dsp.fftReady()) return 1;

    int peak = 1;
    for (int i = 2; i < 512; i++)
        if (magnitudes[i] > magnitudes[peak]) peak = i;

    printf("DSP FFT: bin %d, %.2f Hz, amplitude %.3f\n",
           peak, (float)peak * RATE / 1024, magnitudes[peak]);

    // Expected bin = 500 * 1024 / 8000 = 64.
    if (peak != 64 || !(fabs(magnitudes[peak] - 0.25f) < 0.01f))
        return 1;

    printf("PASS: DSP\n");
    return 0;
}

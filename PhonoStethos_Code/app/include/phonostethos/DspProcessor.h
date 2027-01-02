/**
 * DspProcessor.h - Filters PCM audio and computes waveform and FFT data.
 *
 * Connections:
 * DspProcessor.cpp implements the declared functions.
 * AudioEngine calls these methods from th_AudioDSP.
 * BandPassFilter.h contains the IIR cascade; RuntimeTypes.h defines the audio sizes.
 * SystemController initializes the FFTW plan before starting the audio thread.
 *
 * Functions and data:
 * - applyBandpass(): filter live audio using the selected mode.
 * - applyGainWithLimiter(): apply gain and clamp samples to the PCM16 range.
 * - computeFFT(): analyze a rolling 1024-sample window every 512 new samples.
 * - initialize(), reset(), ~DspProcessor(): create the FFT plan, clear history and release the plan.
 * - fftReady(), waveform(): expose the latest visualization data.
 * - filter_limits(): select the General, Heart or Lung cutoff frequencies.
 */

// API references:
// FFTW: real-to-complex planning/execution and single-precision fftwf APIs:
// https://www.fftw.org/fftw3_doc/

// Prevent repeated inclusion of this header.
#pragma once

// Four-biquad IIR band-pass filter used for each audio sample.
#include "phonostethos/BandPassFilter.h"
// FilterMode, FFT_FRAMES and the shared audio processing constants.
#include "phonostethos/RuntimeTypes.h"

// FFTW single-precision types and functions: fftwf_plan and fftwf_complex.
#include <fftw3.h>

// Fixed-size sample and FFT arrays.
#include <array>
// size_t for sample counts and circular history indexes.
#include <cstddef>
// int16_t for signed 16-bit PCM samples.
#include <cstdint>

using namespace std;

class DspProcessor {
public:
    // The members already have initial values; FFTW is prepared in initialize().
    DspProcessor() {}
    // Destroy the FFTW plan after AudioEngine has stopped using it.
    ~DspProcessor();

    // Select the cutoffs for the requested mode and filter count input samples.
    void applyBandpass(const float* input, float* output, int count, FilterMode mode);
    // Multiply floating-point samples and clamp them before conversion to PCM16.
    void applyGainWithLimiter(const float* input, int16_t* output, int count, float gain);
    // Add processed PCM samples; compute windowed FFT magnitudes when a full window is ready.
    void computeFFT(const int16_t* samples, float* magnitudes, int count);
    // Prepare the Hann window and FFTW plan before AudioEngine starts.
    bool initialize();
    // Clear filter and FFT history and force reconfiguration on the next block.
    void reset();
    // Reports whether the latest computeFFT() call produced a new spectrum.
    bool fftReady() const { return fft_ready_; }
    // Return the normalized waveform associated with the latest FFT by const reference.
    const array<float, FFT_FRAMES>& waveform() const { return waveform_; }

private:

    // 1024 normalized processed PCM samples stored circularly (128 ms).
    array<float, FFT_FRAMES> history_{};
    // Next history write position; when full, it is also the oldest retained sample.
    size_t history_next_ = 0;
    // Valid samples accumulated; FFT output waits until all 1024 are present.
    size_t history_size_ = 0;
    // Hann coefficients computed once in initialize() and reused for every FFT.
    array<float, FFT_FRAMES> hann_window_{};
    // Sum of Hann coefficients used to recover the original tone amplitude.
    float window_sum_ = 0.0F;
    // 1024 real samples multiplied by the Hann window before FFTW execution.
    array<float, FFT_FRAMES> fft_input_{};
    // 1024 chronological, unwindowed samples sent to the GUI with the spectrum.
    array<float, FFT_FRAMES> waveform_{};
    // Real FFTW output: 1024/2 + 1 = 513 complex bins (DC through Nyquist).
    array<fftwf_complex, FFT_FRAMES / 2 + 1> fft_output_{};
    // FFTW plan handle, created in initialize() and destroyed by the destructor.
    fftwf_plan fft_plan_ = nullptr;
    // One persistent BandPassFilter instance containing four independent biquads.
    BandPassFilter filter_;
    // Filter mode currently selected in the DSP.
    FilterMode configured_mode_ = FilterMode::GENERAL;
    // False until the filter coefficients have been configured.
    bool filter_configured_ = false;
    // Count new samples; each FFT after the first advances by 512 samples (50% overlap).
    size_t frames_since_fft_ = 0;
    // True only when this computeFFT call produced a complete new spectrum.
    bool fft_ready_ = false;
    // ==================== PRIVATE HELPERS ====================
    // Set the low and high cutoff frequencies via reference parameters.
    static void filter_limits(FilterMode mode, double& low, double& high);
};

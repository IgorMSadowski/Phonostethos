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
 * - computeFFT(): maintain the 1024-sample Hann-windowed FFT.
 * - initialize(), reset(), ~DspProcessor(): manage the FFT plan and signal history.
 * - fftReady(), waveform(): expose the latest visualization data.
 * - filter_limits(): select the General, Heart or Lung cutoff frequencies.
 */

// API references:
// FFTW: real-to-complex planning/execution and single-precision fftwf APIs:
// https://www.fftw.org/fftw3_doc/

// Prevent repeated inclusion of this header.
#pragma once

// Implements the floating-point high-pass/low-pass biquad cascade.
#include "phonostethos/BandPassFilter.h"
// Defines shared audio constants, runtime options, telemetry and archive identities.
#include "phonostethos/RuntimeTypes.h"

// Single-precision FFTW plans, complex output arrays and FFT execution APIs.
#include <fftw3.h>

// Fixed-size sample and byte arrays.
#include <array>
// Size_t for sizes and array indexes.
#include <cstddef>
// Fixed-width integers for PCM samples and network packets.
#include <cstdint>

using namespace std;

class DspProcessor {
public:
    // Use the compiler-provided default operation.
    DspProcessor() = default;
    // Destroy the FFTW plan after AudioEngine has stopped using it.
    ~DspProcessor();

    // Prevent copying the owned resources.
    DspProcessor(const DspProcessor&) = delete;
    // Prevent copying the owned resources.
    DspProcessor& operator=(const DspProcessor&) = delete;

    // Select the report's mode profile and run the persistent biquad filter cascade.
    void applyBandpass(const float* input, float* output, int count, FilterMode mode);
    // Multiply floating-point samples and clamp them before conversion to PCM16.
    void applyGainWithLimiter(const float* input, int16_t* output, int count, float gain);
    // Update the rolling 1024-sample history and compute Hann-normalized spectrum magnitudes.
    void computeFFT(const int16_t* samples, float* magnitudes, int count);
    // Startup/reset and visualization accessors support the operations above.
    // Prepare resources before the audio worker starts using them.
    bool initialize();
    // Reset filter or FFT history for the next stream.
    void reset();
    // Let AudioEngine publish only after a complete new FFT window is available.
    bool fftReady() const { return fft_ready_; }
    // Return the matching normalized waveform without making another array copy.
    const array<float, kFftFrames>& waveform() const { return waveform_; }

private:

    // Normalized processed samples in the rolling FFT history.
    array<float, kFftFrames> history_{};
    // Next history write position; when full, it is also the oldest retained sample.
    size_t history_next_ = 0;
    // Valid samples accumulated; FFT output waits until all 1024 are present.
    size_t history_size_ = 0;
    // Separate Hann-windowed real input; windowing does not alter the transmitted waveform.
    array<float, kFftFrames> fft_input_{};
    // Chronological, unwindowed normalized history associated with the latest spectrum.
    array<float, kFftFrames> waveform_{};
    // The rolling FFT history contains 1024 samples (128 ms at 8 kHz).
    array<fftwf_complex, kFftFrames / 2 + 1> fft_output_{};
    // Prepared single-precision FFTW plan; nullptr means no plan has been created.
    fftwf_plan fft_plan_ = nullptr;
    // Persistent high-pass/low-pass biquad cascade used by applyBandpass.
    BandPassFilter filter_;
    // 99 means no profile is configured yet; the first block forces coefficient setup.
    unsigned configured_mode_ = 99;
    // Count new samples toward the next 512-sample FFT hop.
    size_t frames_since_fft_ = 0;
    // True only when this computeFFT call produced a complete new spectrum.
    bool fft_ready_ = false;
    // Select GENERAL, HEART or LUNG high-pass and low-pass cutoff frequencies.
    // ==================== PRIVATE HELPERS ====================
    static void filter_limits(unsigned mode, double& low, double& high);
};

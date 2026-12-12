/**
 * DspProcessor.h - performs live band-pass filtering, gain/limiting and rolling FFT analysis.
 *
 * CONNECTIONS: DspProcessor.h declares state and operations; DspProcessor.cpp implements them. AudioEngine calls them from th_AudioDSP. BandPassFilter.h implements the biquad cascade; RuntimeTypes.h supplies 8 kHz/512/1024 constants. FFTW planning occurs before workers start.
 *
 * FUNCTIONS:
 * - applyBandpass(): select the report's mode profile and run the persistent biquad filter cascade.
 * - applyGainWithLimiter(): multiply floating-point samples and clamp them before conversion to PCM16.
 * - computeFFT(): update the rolling 1024-sample history and compute Hann-normalized spectrum magnitudes.
 * - initialize(): prepare resources before the audio worker starts using them.
 * - reset(): clear processing history so a new stream does not inherit old samples.
 * - fftReady(): report whether the latest input produced a complete new FFT window.
 * - waveform(): expose the unwindowed normalized history associated with the latest FFT.
 * - filter_limits(): select GENERAL, HEART or LUNG high-pass and low-pass cutoff frequencies.
 */

// API DOCUMENTATION FOR THIS FILE:
// FFTW: real-to-complex planning/execution and single-precision fftwf APIs:
// https://www.fftw.org/fftw3_doc/
// These links document external library/OS APIs; project class methods are
// implemented in the corresponding project headers and source files.


// Compile these declarations once per translation unit, even if included repeatedly.
#pragma once

// Include the BandPassFilter class/types used here; implements the floating-point high-pass/low-pass biquad cascade.
#include "phonostethos/BandPassFilter.h"
// Include the RuntimeTypes class/types used here; defines shared audio constants, runtime options, telemetry and archive identities.
#include "phonostethos/RuntimeTypes.h"

// Include single-precision FFTW plans, complex output arrays and FFT execution APIs.
#include <fftw3.h>

// Include fixed-size sample and byte arrays whose capacity is known at compile time.
#include <array>
// Include size_t for sizes and array indexes.
#include <cstddef>
// Include integer types with exact bit widths used by PCM and the binary protocol.
#include <cstdint>

// Allow the names in this namespace without repeating its prefix.
using namespace std;

// Keep these declarations in the project namespace and avoid global name collisions.
namespace phono_app {
// Declare DspProcessor and its related operations/state.
class DspProcessor {
// The class operations callable by other code.
public:
    // Use the compiler-provided default operation.
    DspProcessor() = default;
    // Destroy the FFTW plan after AudioEngine has stopped using it.
    ~DspProcessor();

    // Disallow copying this resource-owning object.
    DspProcessor(const DspProcessor&) = delete;
    // Disallow copying this resource-owning object.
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
    // Clear processing history so a new stream does not inherit old samples.
    void reset();
    // Let AudioEngine publish only after a complete new FFT window is available.
    bool fftReady() const { return fft_ready_; }
    // Return the matching normalized waveform without making another array copy.
    const array<float, kFftFrames>& waveform() const { return waveform_; }

// Internal helpers and state used by this class.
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
    // ==================== PRIVATE HELPER METHODS ====================
    static void filter_limits(unsigned mode, double& low, double& high);

};
}

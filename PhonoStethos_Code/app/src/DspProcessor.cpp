/**
 * DspProcessor.cpp - Filters PCM audio and computes waveform and FFT data.
 *
 * Connections:
 * DspProcessor.h declares the interface.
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

// Performs live band-pass filtering, gain/limiting and rolling FFT analysis.
#include "phonostethos/DspProcessor.h"

// Standard algorithms: min, max, copy and sort.
#include <algorithm>
// Trigonometry, square roots, logarithms and finite-value checks.
#include <cmath>

using namespace std;

// ==================== CONSTRUCTOR AND DESTRUCTOR ====================
DspProcessor::~DspProcessor() {
    // Check whether the handle or pointer is available.
    if (fft_plan_ != nullptr) {
        /* API: fftwf_destroy_plan
         * Documentation: https://www.fftw.org/fftw3_doc/
         * Release the FFT plan after the audio worker has stopped using it.
         */

        fftwf_destroy_plan(fft_plan_);
    }
}

// ==================== MAIN METHODS ====================

// The existing tested filter has a high-pass stage followed by a low-pass stage.
void DspProcessor::applyBandpass(const float* input, float* output, int count, FilterMode mode) {
    // Convert the selected filter mode into its numeric code.
    const auto selected_mode = static_cast<unsigned>(mode);
    // Reconfigure the filter only when its mode changes.
    if (selected_mode != configured_mode_) {
        // Lower cutoff frequency in Hz.
        double low;
        // Upper cutoff frequency in Hz.
        double high;
        // Select GENERAL, HEART or LUNG high-pass and low-pass cutoff frequencies.
        filter_limits(selected_mode, low, high);
        // Configure both filter edges using the processing sample rate.
        filter_.configure(low, high, kSampleRate);
        // Track the filter mode configured in the DSP.
        configured_mode_ = selected_mode;
    }
    for (int i = 0; i < count; ++i) output[i] = static_cast<float>(filter_.process(input[i]));
}

// Apply gain and clamp samples to the signed 16-bit range.
void DspProcessor::applyGainWithLimiter(const float* input, int16_t* output, int count, float gain) {
    for (int i = 0; i < count; ++i) {
        // Apply the selected gain multiplier.
        float sample = input[i] * gain;
        // PCM16 cannot store a value outside this range. Limit before conversion.
        // Limit negative PCM16 samples.
        if (sample < -32768.0F) sample = -32768.0F;
        // Limit positive PCM16 samples.
        if (sample > 32767.0F) sample = 32767.0F;
        // Convert the limited sample to PCM16.
        output[i] = static_cast<int16_t>(sample);
    }
}

// Update the rolling 1024-sample history and compute Hann-normalized spectrum magnitudes.
void DspProcessor::computeFFT(const int16_t* samples, float* magnitudes, int count) {
    // Number of input frames to add to the FFT history.
    const auto frames = static_cast<size_t>(count);
    // Clear the ready flag until a new FFT is calculated.
    fft_ready_ = false;
    for (size_t i = 0; i < frames; ++i) {
        // Normalize PCM16 to approximately -1 to +1.
        history_[history_next_] = static_cast<float>(samples[i]) / 32768.0F;
        // Update the FFT history write position.
        history_next_ = (history_next_ + 1) % kFftFrames;
        // Update the number of valid FFT history samples.
        history_size_ = min(history_size_ + 1, kFftFrames);
    }
    // Count new samples since the last FFT.
    frames_since_fft_ += frames;
    // Wait for a full 1024-sample window and 512 new samples.
    if (frames_since_fft_ < kPeriodFrames || history_size_ < kFftFrames) {
        // Return when no new FFT is available.
        return;
    }
    // Keep samples beyond the next FFT interval.
    frames_since_fft_ %= kPeriodFrames;
    for (size_t i = 0; i < kFftFrames; ++i) {
        // Copy the circular history in chronological order.
        waveform_[i] = history_[(history_next_ + i) % kFftFrames];
    }

    // Sum of Hann coefficients for amplitude normalization.
    float window_sum = 0.0F;
    for (size_t i = 0; i < kFftFrames; ++i) {
        const float window =
            0.5F - 0.5F * cos(
                       static_cast<float>(2.0 * 3.14159265358979323846 * i) /
                       static_cast<float>(kFftFrames - 1));
        // Apply the Hann window to reduce spectral leakage.
        fft_input_[i] = waveform_[i] * window;
        // Accumulate the window coefficients.
        window_sum += window;
    }
    /* API: fftwf_execute
     * Documentation: https://www.fftw.org/fftw3_doc/
     * Run the previously prepared FFT plan using the arrays supplied during planning. Window and fill input before calling it.
     */
    // Execute the prepared FFT plan.
    fftwf_execute(fft_plan_);

    for (size_t bin = 0; bin < kFftBins; ++bin) {
        // Real part of this frequency bin.
        float real = fft_output_[bin][0];
        // Imaginary part of this frequency bin.
        float imaginary = fft_output_[bin][1];
        // Calculate the magnitude and compensate for the window.
        float magnitude = hypot(real, imaginary) / window_sum;
        // Positive-frequency bins represent both halves of a real signal's FFT.
        // DC (bin 0) has no negative-frequency partner, so it is not doubled.
        // Convert positive-frequency bins to single-sided amplitude.
        if (bin != 0) magnitude *= 2.0F;
        // Store the amplitude for telemetry.
        magnitudes[bin] = magnitude;
    }
    // A new spectrum is available.
    fft_ready_ = true;
}

// Prepare resources before the audio worker starts using them.
bool DspProcessor::initialize() {
    // Check whether the handle or pointer is available.
    if (fft_plan_ != nullptr) {
        return true;
    }
    /* API: fftwf_plan_dft_r2c_1d
     * Documentation: https://www.fftw.org/fftw3_doc/
     * Create a single-precision real-to-complex FFT plan using a length, input array, output array and planning flags. A 1024-point transform needs 513 complex outputs. Plan before starting workers.
     */
    // Update the FFTW plan handle.
    fft_plan_ = fftwf_plan_dft_r2c_1d(
        static_cast<int>(kFftFrames), fft_input_.data(), fft_output_.data(),
        FFTW_ESTIMATE);
    // Prepared single-precision FFTW plan; nullptr means no plan has been created.
    return fft_plan_ != nullptr;
}

// Reset filter or FFT history for the next stream.
void DspProcessor::reset() {
    // Clear samples saved for the FFT.
    history_.fill(0.0F);
    // Update the FFT history write position.
    history_next_ = 0;
    // Update the number of valid FFT history samples.
    history_size_ = 0;
    // Clear the IIR filter state.
    filter_.reset();
    // Track the filter mode configured in the DSP.
    configured_mode_ = 99;
    // Reset the FFT interval counter.
    frames_since_fft_ = 0;
    // Clear the ready flag until a new FFT is calculated.
    fft_ready_ = false;
}

// ==================== PRIVATE HELPERS ====================

// Each filter edge is fourth-order Butterworth.
// Select GENERAL, HEART or LUNG high-pass and low-pass cutoff frequencies.
void DspProcessor::filter_limits(unsigned mode, double& low, double& high) {
    // Default low cutoff: 20 Hz.
    low = 20.0;
    // Default high cutoff: 2000 Hz.
    high = 2000.0;
    // Select HEART mode.
    if (mode == static_cast<unsigned>(FilterMode::HEART)) {
        // Heart high cutoff: 600 Hz.
        high = 600.0;

    } else if (mode == static_cast<unsigned>(FilterMode::LUNG)) {
        // Lung low cutoff: 100 Hz.
        low = 100.0;
        // Lung high cutoff: 1000 Hz.
        high = 1000.0;
    }
}

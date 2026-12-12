/**
 * DspProcessor.cpp - performs live band-pass filtering, gain/limiting and rolling FFT analysis.
 *
 * CONNECTIONS: DspProcessor.h declares state and operations; DspProcessor.cpp implements them. AudioEngine calls them from th_AudioDSP. BandPassFilter.h implements the biquad cascade; RuntimeTypes.h supplies 8 kHz/512/1024 constants. FFTW planning occurs before workers start.
 *
 * FUNCTIONS:
 * Main methods are listed first; private helpers are implemented at the end.
 * - ~DspProcessor(): release this object's resources after its users have stopped.
 * - applyBandpass(): select the report's mode profile and run the persistent biquad filter cascade.
 * - applyGainWithLimiter(): multiply floating-point samples and clamp them before conversion to PCM16.
 * - computeFFT(): update the rolling 1024-sample history and compute Hann-normalized spectrum magnitudes.
 * - initialize(): prepare resources before the audio worker starts using them.
 * - reset(): clear processing history so a new stream does not inherit old samples.
 * - filter_limits(): select GENERAL, HEART or LUNG high-pass and low-pass cutoff frequencies.
 */

// API DOCUMENTATION FOR THIS FILE:
// FFTW: real-to-complex planning/execution and single-precision fftwf APIs:
// https://www.fftw.org/fftw3_doc/
// These links document external library/OS APIs; project class methods are
// implemented in the corresponding project headers and source files.


// Include the DspProcessor class/types used here; performs live band-pass filtering, gain/limiting and rolling FFT analysis.
#include "phonostethos/DspProcessor.h"

// Include min/max, copying, sorting and other standard algorithms used in this file.
#include <algorithm>
// Include trigonometry, square roots, logarithms and finite-value checks.
#include <cmath>

// Allow the names in this namespace without repeating its prefix.
using namespace std;

// Keep these declarations in the project namespace and avoid global name collisions.
namespace phono_app {

// ==================== OBJECT SETUP ====================

DspProcessor::~DspProcessor() {
    // Test the condition fft_plan_ != nullptr.
    if (fft_plan_ != nullptr) {
        /* API: fftwf_destroy_plan
         * Documentation: https://www.fftw.org/fftw3_doc/
         * Release the FFT plan after the audio worker has stopped using it.
         */
        // Call fftwf_destroy_plan with the arguments shown here.
        fftwf_destroy_plan(fft_plan_);
    }
}

// ==================== MAIN METHODS - REPORT ORDER ====================

// The existing tested filter has a high-pass stage followed by a low-pass stage.
// Declare count for this operation.
void DspProcessor::applyBandpass(const float* input, float* output, int count, FilterMode mode) {
    // Initialize selected mode to static_cast<unsigned>(mode).
    const auto selected_mode = static_cast<unsigned>(mode);
    // Test the condition selected_mode != configured_mode_.
    if (selected_mode != configured_mode_) {
        // Declare low for this operation.
        double low;
        // Declare high for this operation.
        double high;
        // Select GENERAL, HEART or LUNG high-pass and low-pass cutoff frequencies.
        filter_limits(selected_mode, low, high);
        // Call filter_.configure with the arguments shown here.
        filter_.configure(low, high, kSampleRate);
        // Set configured mode to selected_mode.
        configured_mode_ = selected_mode;
    }
    // Visit the specified items/indexes in order.
    for (int i = 0; i < count; ++i) output[i] = static_cast<float>(filter_.process(input[i]));
}

// Declare count for this operation.
void DspProcessor::applyGainWithLimiter(const float* input, int16_t* output, int count, float gain) {
    // Visit the specified items/indexes in order.
    for (int i = 0; i < count; ++i) {
        // Initialize sample to input[i] * gain.
        float sample = input[i] * gain;
        // PCM16 cannot store a value outside this range. Limit before conversion.
        // Test the condition sample < -32768.0F. If true, set sample to -32768.0f.
        if (sample < -32768.0F) sample = -32768.0F;
        // Test the condition sample > 32767.0F. If true, set sample to 32767.0f.
        if (sample > 32767.0F) sample = 32767.0F;
        // Set output[i] to static_cast<int16_t>(sample).
        output[i] = static_cast<int16_t>(sample);
    }
}

// Update the rolling 1024-sample history and compute Hann-normalized spectrum magnitudes.
void DspProcessor::computeFFT(const int16_t* samples, float* magnitudes, int count) {
    // Initialize count to static_cast<size_t>(sample_count).
    const auto frames = static_cast<size_t>(count);
    // Set fft ready to false.
    fft_ready_ = false;
    // Visit the specified items/indexes in order.
    for (size_t i = 0; i < frames; ++i) {
        // Set history [history next ] to static_cast<float>(samples[i]) / 32768.0F.
        history_[history_next_] = static_cast<float>(samples[i]) / 32768.0F;
        // Set history next to (history_next_ + 1) % kFftFrames.
        history_next_ = (history_next_ + 1) % kFftFrames;
        // Set history size to min(history_size_ + 1, kFftFrames).
        history_size_ = min(history_size_ + 1, kFftFrames);
    }
    // Update frames since fft using += count.
    frames_since_fft_ += frames;
    // Test the condition frames_since_fft_ < kPeriodFrames || history_size_ < kFftFrames.
    if (frames_since_fft_ < kPeriodFrames || history_size_ < kFftFrames) {
        // Leave this function; any local scoped locks are released.
        return;
    }
    // Complete this expression or declaration.
    frames_since_fft_ %= kPeriodFrames;
    // Visit the specified items/indexes in order.
    for (size_t i = 0; i < kFftFrames; ++i) {
        // Set waveform [i] to history_[(history_next_ + i) % kFftFrames].
        waveform_[i] = history_[(history_next_ + i) % kFftFrames];
    }

    // Initialize window sum to 0.0F.
    float window_sum = 0.0F;
    // Visit the specified items/indexes in order.
    for (size_t i = 0; i < kFftFrames; ++i) {
        const float window =
            0.5F - 0.5F * cos(
                       static_cast<float>(2.0 * 3.14159265358979323846 * i) /
                       static_cast<float>(kFftFrames - 1));
        // Set fft input [i] to waveform_[i] * window.
        fft_input_[i] = waveform_[i] * window;
        // Update window sum using += window.
        window_sum += window;
    }
    /* API: fftwf_execute
     * Documentation: https://www.fftw.org/fftw3_doc/
     * Run the previously prepared FFT plan using the arrays supplied during planning. Window and fill input before calling it.
     */
    // Call fftwf_execute with the arguments shown here.
    fftwf_execute(fft_plan_);

    // Visit the specified items/indexes in order.
    for (size_t bin = 0; bin < kFftBins; ++bin) {
        // Initialize real to fft_output_[bin][0].
        float real = fft_output_[bin][0];
        // Initialize imaginary to fft_output_[bin][1].
        float imaginary = fft_output_[bin][1];
        // Initialize magnitude to hypot(real, imaginary) / window_sum.
        float magnitude = hypot(real, imaginary) / window_sum;
        // Positive-frequency bins represent both halves of a real signal's FFT.
        // DC (bin 0) has no negative-frequency partner, so it is not doubled.
        // Test the condition bin != 0. If true, update magnitude using *= 2.0f.
        if (bin != 0) magnitude *= 2.0F;
        // Set magnitudes[bin] to magnitude.
        magnitudes[bin] = magnitude;
    }
    // Set fft ready to true.
    fft_ready_ = true;
}

// Prepare resources before the audio worker starts using them.
bool DspProcessor::initialize() {
    // Test the condition fft_plan_ != nullptr.
    if (fft_plan_ != nullptr) {
        // Report success, readiness or an available result to the caller.
        return true;
    }
    /* API: fftwf_plan_dft_r2c_1d
     * Documentation: https://www.fftw.org/fftw3_doc/
     * Create a single-precision real-to-complex FFT plan using a length, input array, output array and planning flags. A 1024-point transform needs 513 complex outputs. Plan before starting workers.
     */
    // Set fft plan to fftwf_plan_dft_r2c_1d(.
    fft_plan_ = fftwf_plan_dft_r2c_1d(
        static_cast<int>(kFftFrames), fft_input_.data(), fft_output_.data(),
        FFTW_ESTIMATE);
    // Prepared single-precision FFTW plan; nullptr means no plan has been created.
    return fft_plan_ != nullptr;
}

// Clear processing history so a new stream does not inherit old samples.
void DspProcessor::reset() {
    // Call history_.fill with the arguments shown here.
    history_.fill(0.0F);
    // Set history next to 0.
    history_next_ = 0;
    // Set history size to 0.
    history_size_ = 0;
    // Call filter_.reset with the arguments shown here.
    filter_.reset();
    // Set configured mode to 99.
    configured_mode_ = 99;
    // Set frames since fft to 0.
    frames_since_fft_ = 0;
    // Set fft ready to false.
    fft_ready_ = false;
}

// ==================== PRIVATE HELPERS ====================

// These are the three report profiles. Each edge is fourth-order Butterworth.
// Select GENERAL, HEART or LUNG high-pass and low-pass cutoff frequencies.
void DspProcessor::filter_limits(unsigned mode, double& low, double& high) {
    // Set low to 20.0.
    low = 20.0;
    // Set high to 2000.0.
    high = 2000.0;
    // Test the condition mode == static_cast<unsigned>(FilterMode::HEART).
    if (mode == static_cast<unsigned>(FilterMode::HEART)) {
        // Set high to 600.0.
        high = 600.0;
    // Follow the alternative path when the previous condition is false.
    } else if (mode == static_cast<unsigned>(FilterMode::LUNG)) {
        // Set low to 100.0.
        low = 100.0;
        // Set high to 1000.0.
        high = 1000.0;
    }
}


}

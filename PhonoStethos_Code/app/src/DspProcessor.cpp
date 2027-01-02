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
 * - computeFFT(): analyze a rolling 1024-sample window every 512 new samples.
 * - initialize(), reset(), ~DspProcessor(): prepare the fixed window and plan, reset history and release the plan.
 * - fftReady(), waveform(): expose the latest visualization data.
 * - filter_limits(): select the General, Heart or Lung cutoff frequencies.
 */

// API references:
// FFTW: real-to-complex planning/execution and single-precision fftwf APIs:
// https://www.fftw.org/fftw3_doc/

// Declares DspProcessor, its filter instance and FFTW buffers.
#include "phonostethos/DspProcessor.h"

// min() caps the number of valid samples in the FFT history.
#include <algorithm>
// cos() calculates the Hann window; hypot() calculates complex magnitudes.
#include <cmath>

using namespace std;

DspProcessor::~DspProcessor() {
    // Release the FFTW plan only if initialize() created it.
    if (fft_plan_ != nullptr) {
        /* API: fftwf_destroy_plan
         * Documentation: https://www.fftw.org/fftw3_doc/Using-Plans.html
         * fftwf_destroy_plan(plan): free the single-precision FFT plan and its resources.
         * The audio worker must have stopped before this call.
         */

        fftwf_destroy_plan(fft_plan_);
    }
}


// Apply the selected four-biquad band-pass filter to the input block.
void DspProcessor::applyBandpass(const float* input, float* output, int count, FilterMode mode) {
    // Configure the filter on the first block or when its mode changes.
    if (!filter_configured_ || mode != configured_mode_) {
        // Lower cutoff frequency in Hz.
        double low;
        // Upper cutoff frequency in Hz.
        double high;
        // Select GENERAL, HEART or LUNG high-pass and low-pass cutoff frequencies.
        filter_limits(mode, low, high);
        // Configure both filter edges using the processing sample rate.
        filter_.configure(low, high, SAMPLE_RATE);
        // Track the filter mode configured in the DSP.
        configured_mode_ = mode;
        // The filter coefficients are now ready for processing.
        filter_configured_ = true;
    }
    // Filter each input sample and store the result as a float.
    for (int i = 0; i < count; ++i) output[i] = static_cast<float>(filter_.process(input[i]));
}

// Apply gain and clamp samples to the signed 16-bit range.
void DspProcessor::applyGainWithLimiter(const float* input, int16_t* output, int count, float gain) {
    for (int i = 0; i < count; ++i) {
        // Apply the selected gain multiplier.
        float sample = input[i] * gain;
        // Clamp to the minimum signed PCM16 value before converting.
        if (sample < -32768.0F) sample = -32768.0F;
        // Limit positive PCM16 samples.
        if (sample > 32767.0F) sample = 32767.0F;
        // Convert the limited sample to PCM16.
        output[i] = static_cast<int16_t>(sample);
    }
}

// Add processed audio to the rolling FFT history and calculate a new spectrum when ready.
void DspProcessor::computeFFT(const int16_t* samples, float* magnitudes, int count) {
    // Number of input frames to add to the FFT history.
    const size_t frames = static_cast<size_t>(count);
    // Clear the ready flag until a new FFT is calculated.
    fft_ready_ = false;
    for (size_t i = 0; i < frames; ++i) {
        // Normalize PCM16 to [-1, 1): magnitude 1 means full-scale amplitude
        // (0 dBFS), 0.5 is half scale (-6 dBFS), and 0 is silence.
        history_[history_next_] = static_cast<float>(samples[i]) / 32768.0F;
        // Circular buffer: modulo wraps the index to 0 at FFT_FRAMES.
        // New samples overwrite the oldest ones when the buffer is full.
        history_next_ = (history_next_ + 1) % FFT_FRAMES;
        // Cap the valid sample count at the history capacity.
        history_size_ = min(history_size_ + 1, FFT_FRAMES);
    }
    // Count new samples since the last FFT.
    frames_since_fft_ += frames;
    // Return if history is not full OR fewer than 512 new samples exist.
    // FFT runs only when both requirements are met.
    if (frames_since_fft_ < PERIOD_FRAMES || history_size_ < FFT_FRAMES) {
        // Keep collecting samples until the first full window or next hop is ready.
        return;
    }
    // Retain any sample count beyond the 512-sample FFT hop.
    frames_since_fft_ %= PERIOD_FRAMES;
    for (size_t i = 0; i < FFT_FRAMES; ++i) {
        // Copy the circular history in chronological order.
        waveform_[i] = history_[(history_next_ + i) % FFT_FRAMES];
    }

    // Apply the stored Hann coefficients before running the FFT.
    for (size_t i = 0; i < FFT_FRAMES; ++i) {
        fft_input_[i] = waveform_[i] * hann_window_[i];
    }
    /* API: fftwf_execute
     * Documentation: https://www.fftw.org/fftw3_doc/Using-Plans.html
     * fftwf_execute(plan): calculate the FFT using the planned input and output arrays.
     * The plan can be reused for each new window of input samples.
     */
    // Execute the prepared FFT plan.
    fftwf_execute(fft_plan_);

    for (size_t bin = 0; bin < FFT_BINS; ++bin) {
        // Real part of this frequency bin.
        float real = fft_output_[bin][0];
        // Imaginary part of this frequency bin.
        float imaginary = fft_output_[bin][1];
        // hypot(real, imaginary) = sqrt(real*real + imaginary*imaginary).
        // Divide by the Hann weight sum to recover the tone amplitude after windowing.
        float magnitude = hypot(real, imaginary) / window_sum_;
        
        // A real tone has equal-magnitude positive and negative frequency bins,
        // each carrying half its amplitude. Double the positive bins to display
        // the original peak amplitude. DC is not doubled; Nyquist is not sent.
        if (bin != 0) magnitude *= 2.0F;
        // Store the amplitude for telemetry.
        magnitudes[bin] = magnitude;
    }
    // A new spectrum is available.
    fft_ready_ = true;
}

// Prepare resources before the audio worker starts using them.
bool DspProcessor::initialize() {
    // Reuse the plan if it was already created.
    if (fft_plan_ != nullptr) {
        return true;
    }
    /* Hann window:
     * C implementation: https://dsp.systems/implementation/hann-window
     * Formula: https://docs.scipy.org/doc/scipy/reference/generated/scipy.signal.windows.hann.html
     * Window comparison: https://docs.scipy.org/doc/scipy/tutorial/signal.html#spectral-analysis
     * Chosen to reduce leakage from the ends of the sampled block while maintaining
     * reasonable frequency resolution and low computational cost. It widens peaks
     * compared to a rectangular window but reduces sidelobes.
     * Amplitude normalization: c_amp = abs(sum(w[n])), see Spectral Analysis
     * in the SciPy tutorial above, immediately after equation (7).
     * The sum depends on the window, not on the input signal amplitude.
     */
    // Calculate the fixed window once at startup (also reset the sum if initialization is retried).
    window_sum_ = 0.0F;
    for (size_t i = 0; i < FFT_FRAMES; ++i) {
        // Hann window coefficient for sample i: 0.5 - 0.5*cos(2*pi*i/(N-1)).
        hann_window_[i] = 0.5F - 0.5F * cos(static_cast<float>(2.0 * 3.141592654 * i) / static_cast<float>(FFT_FRAMES - 1));
        // Sum the window coefficients to compensate for the amplitude reduction later.
        window_sum_ += hann_window_[i];
    }
    /* API: fftwf_plan_dft_r2c_1d
     * Documentation: https://www.fftw.org/fftw3_doc/
     * fftwf_plan_dft_r2c_1d(N, input, output, flags): prepare a real-to-complex FFT.
     * N real samples produce N/2 + 1 complex bins. FFTW_ESTIMATE selects a plan
     * without timing candidate transforms. A null result means planning failed.
     */
    // Create the FFTW plan using the persistent input/output arrays.
    fft_plan_ = fftwf_plan_dft_r2c_1d(static_cast<int>(FFT_FRAMES), &fft_input_[0], &fft_output_[0], FFTW_ESTIMATE);
    // Report whether planning succeeded.
    return fft_plan_ != nullptr;
}

// Clear the filter and FFT history for a new stream.
void DspProcessor::reset() {
    // Clear samples saved for the FFT.
    history_.fill(0.0F);
    // Start writing the history at its first position.
    history_next_ = 0;
    // No valid samples have been received after reset.
    history_size_ = 0;
    // Clear the IIR filter state.
    filter_.reset();
    // Mark the filter as unconfigured so the next block recalculates coefficients.
    filter_configured_ = false;
    // Reset the FFT interval counter.
    frames_since_fft_ = 0;
    // Clear the ready flag until a new FFT is calculated.
    fft_ready_ = false;
}


// Each filter edge is fourth-order Butterworth.
// Select GENERAL, HEART or LUNG high-pass and low-pass cutoff frequencies.
void DspProcessor::filter_limits(FilterMode mode, double& low, double& high) {
    // Default low cutoff: 20 Hz.
    low = 20.0;
    // Default high cutoff: 2000 Hz.
    high = 2000.0;
    // Select HEART mode.
    if (mode == FilterMode::HEART) {
        // Heart high cutoff: 600 Hz.
        high = 600.0;

    } else if (mode == FilterMode::LUNG) {
        // Lung low cutoff: 100 Hz.
        low = 100.0;
        // Lung high cutoff: 1000 Hz.
        high = 1000.0;
    }
}

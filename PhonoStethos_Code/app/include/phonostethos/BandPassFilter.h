#pragma once
/**
 * BandPassFilter.h - Header-only biquad filter and fourth-order Butterworth bandpass cascade.
 *
 * Connections:
 * DspProcessor configures the filter from the selected mode and processes live samples.
 * Each high-pass and low-pass edge uses two second-order sections.
 * The W3C Audio EQ Cookbook and EarLevel references explain the coefficients and Q values.
 *
 * Functions and data:
 * - BiquadFilter::configure_high_pass(), configure_low_pass(): calculate normalized IIR coefficients.
 * - BiquadFilter::process(), reset(): process one sample and clear the previous sample history.
 * - BandPassFilter::configure(): configure the four sections for the selected cutoffs.
 * - BandPassFilter::process(), reset(): run the cascade and clear its filter state.
 */

// Trigonometry, square roots, logarithms and finite-value checks.
#include <cmath>

// Filter design references and their role in this implementation:
//
// Robert Bristow-Johnson's Audio EQ Cookbook (W3C):
// https://www.w3.org/TR/audio-eq-cookbook/
// The equations in configure_high_pass/configure_low_pass come from its HPF/LPF
// formulas, normalized by a0. C++ calculates the coefficients locally; it does
// not download coefficients from either website.
//
// EarLevel - Cascading filters / Butterworth Q calculator:
// https://www.earlevel.com/main/2016/09/29/cascading-filters/
// Selecting order 4 gives the Q pair used by BUTTERWORTH_Q1 and BUTTERWORTH_Q2.
// Its derivation gives Q1 = 1/(2*cos(pi/8)) and Q2 = 1/(2*cos(3*pi/8)).
// We use this pair for the two high-pass sections and again for the two low-pass
// sections, giving each complete edge a fourth-order Butterworth response.
//
// EarLevel - Biquad calculator:
// https://www.earlevel.com/main/2021/09/02/biquad-calculator-v3/
// This reference tool can inspect one section's coefficients and response.
// To reproduce a section, select highpass or lowpass, enter sample rate 8000 Hz,
// its cutoff in Hz, and its Q1 or Q2 value. Our signal passes through four sections.
// EarLevel names numerator coefficients a and denominator coefficients b;
// this code uses the Cookbook convention: numerator b, denominator a.

// Q quality factor controls the damping/resonance of
// one second-order section around its cutoff. The cutoff itself is specified
// separately in Hz. A larger Q gives less damping and more peaking in that section.
// A fourth-order Butterworth edge needs TWO sections with these different Qs.
// Their combined response is maximally flat in the passband; using Q2 alone
// would not give the complete Butterworth response. Both HPF and LPF use the pair.

// First section: 1 / (2 * cos(pi / 8)).
#define BUTTERWORTH_Q1 0.541196100146197
// Second section: 1 / (2 * cos(3 * pi / 8)).
#define BUTTERWORTH_Q2 1.306562964876377

using namespace std;

// One biquad is a second-order IIR filter. It remembers two previous inputs
// and two previous outputs, so each new sample can be processed immediately.
class BiquadFilter {
public:
    // Reject low frequencies below cutoff. All frequencies are specified in Hz.
    void configure_high_pass(double cutoff, double sample_rate, double q) {
        // Convert the cutoff from Hz into radians per sample: omega = 2*pi*fc/Fs.
        // Angular cutoff frequency in radians per sample.
        const double omega = 2.0 * 3.14159265358979323846 * cutoff / sample_rate;
        // Cosine term used by the biquad equations.
        const double cosine = cos(omega);
        // Damping term determined by the Q factor.
        const double alpha = sin(omega) / (2.0 * q);
        // Leading denominator coefficient used for normalization.
        const double a0 = 1.0 + alpha;
        // Cookbook HPF: b0 = (1+cos)/2; b1 = -(1+cos), before normalization.
        // Normalized b0 filter coefficient.
        b0_ = (1.0 + cosine) / (2.0 * a0);
        // Normalized b1 filter coefficient.
        b1_ = -(1.0 + cosine) / a0;
        // Normalize the remaining coefficients by a0 so process() needs no division.
        // Normalized b2 filter coefficient.
        b2_ = b0_;
        // Normalized a1 filter coefficient.
        a1_ = -2.0 * cosine / a0;
        // Normalized a2 filter coefficient.
        a2_ = (1.0 - alpha) / a0;
    }

    // Reject high frequencies above cutoff.
    void configure_low_pass(double cutoff, double sample_rate, double q) {
        // Convert the cutoff from Hz into radians per sample: omega = 2*pi*fc/Fs.
        // Angular cutoff frequency in radians per sample.
        const double omega = 2.0 * 3.14159265358979323846 * cutoff / sample_rate;
        // Cosine term used by the biquad equations.
        const double cosine = cos(omega);
        // Damping term determined by the Q factor.
        const double alpha = sin(omega) / (2.0 * q);
        // Leading denominator coefficient used for normalization.
        const double a0 = 1.0 + alpha;
        // Cookbook LPF: b0 = (1-cos)/2; b1 = 1-cos, before normalization.
        // Normalized b0 filter coefficient.
        b0_ = (1.0 - cosine) / (2.0 * a0);
        // Normalized b1 filter coefficient.
        b1_ = (1.0 - cosine) / a0;
        // Normalize the remaining coefficients by a0 so process() needs no division.
        // Normalized b2 filter coefficient.
        b2_ = b0_;
        // Normalized a1 filter coefficient.
        a1_ = -2.0 * cosine / a0;
        // Normalized a2 filter coefficient.
        a2_ = (1.0 - alpha) / a0;
    }

    // Reset filter or FFT history for the next stream.
    void reset() {
        // Forget the previous signal, for example after changing filter mode.
        // Clear the previous input.
        x1_ = 0.0;
        // Clear the input from two samples ago.
        x2_ = 0.0;
        // Clear the previous output.
        y1_ = 0.0;
        // Clear the output from two samples ago.
        y2_ = 0.0;
    }

    // Apply the normalized biquad recurrence to one sample.
    double process(double input) {
        // Cookbook Direct Form I difference equation:
        // y[n] = b0*x[n] + b1*x[n-1] + b2*x[n-2]
        // - a1*y[n-1] - a2*y[n-2].
        // The coefficients already include division by a0 during configuration.
        // Calculate the output with the normalized difference equation.
        const double output = b0_ * input + b1_ * x1_ + b2_ * x2_ -

                              a1_ * y1_ - a2_ * y2_;
        // Shift the saved samples: the current sample becomes the previous one.
        // Shift the previous input back one sample.
        x2_ = x1_;
        // Remember the current input.
        x1_ = input;
        // Shift the previous output back one sample.
        y2_ = y1_;
        // Remember the current output.
        y1_ = output;
        return output;
    }

private:
    // Feedforward coefficients multiply the current and previous input samples.
    double b0_ = 1.0;

    double b1_ = 0.0;

    double b2_ = 0.0;
    // Feedback coefficients multiply previous outputs (subtracted in process()).
    double a1_ = 0.0;

    double a2_ = 0.0;
    // x1/x2: inputs from one/two samples ago; y1/y2: corresponding past outputs.
    double x1_ = 0.0;

    double x2_ = 0.0;

    double y1_ = 0.0;

    double y2_ = 0.0;
};

// Signal path: HPF section 1 -> HPF section 2 -> LPF section 1 -> LPF section 2.
// Each edge is fourth order; the complete cascade contains four biquads.
class BandPassFilter {
public:
    // Configure both fourth-order filter edges using the two Butterworth Q values.
    void configure(double low, double high, double sample_rate) {
        // low is the lower cutoff; high is the upper cutoff, both in Hz.
        // Use the Butterworth Q pair defined above for both filter edges.
        // The Cookbook supplies each biquad's equations; these Qs set its damping.
        high_pass_.configure_high_pass(low, sample_rate, BUTTERWORTH_Q1);

        high_pass_second_.configure_high_pass(low, sample_rate, BUTTERWORTH_Q2);

        low_pass_.configure_low_pass(high, sample_rate, BUTTERWORTH_Q1);

        low_pass_second_.configure_low_pass(high, sample_rate, BUTTERWORTH_Q2);
        // Start all four sections with an empty history after reconfiguration.
        // Reset filter or FFT history for the next stream.
        reset();
    }

    // Reset filter or FFT history for the next stream.
    void reset() {
        high_pass_.reset();

        low_pass_.reset();

        high_pass_second_.reset();

        low_pass_second_.reset();
    }

    // Pass one sample through the four filter sections.
    double process(double input) {
        // Process one sample through all four sections, using the same order
        // as the signal path above. Each section maintains its own history.
        double sample = high_pass_.process(input);

        sample = high_pass_second_.process(sample);

        sample = low_pass_.process(sample);

        sample = low_pass_second_.process(sample);
        return sample;
    }

private:
    BiquadFilter high_pass_;
    BiquadFilter low_pass_;
    BiquadFilter high_pass_second_;
    BiquadFilter low_pass_second_;
};

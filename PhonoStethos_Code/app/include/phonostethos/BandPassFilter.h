#pragma once
/**
 * BandPassFilter.h - IIR band-pass cascade with fourth-order Butterworth HPF and LPF edges.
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

// sin() and cos() for the digital filter coefficients.
#include <cmath>

// Filter design references and their role in this implementation:
//
// Robert Bristow-Johnson's Audio EQ Cookbook (W3C):
// https://www.w3.org/TR/audio-eq-cookbook/
// The equations in configure_high_pass/configure_low_pass come from its HPF/LPF
// formulas, normalized by a0. C++ calculates the coefficients locally.
//
// EarLevel - Cascading filters / Butterworth Q calculator:
// https://www.earlevel.com/main/2016/09/29/cascading-filters/
// Selecting order 4 gives the Q pair used by BUTTERWORTH_Q1 and BUTTERWORTH_Q2.
// We use this pair for the two high-pass sections and again for the two low-pass
// sections, giving each complete edge a fourth-order Butterworth response.
//

// First section.
#define BUTTERWORTH_Q1 0.541196100146197
// Second section.
#define BUTTERWORTH_Q2 1.306562964876377

using namespace std;

// One biquad is a second-order IIR (Infinite Impulse Response) filter.
// IIR uses feedback from previous outputs; FIR (Finite Impulse Response)
// normally uses only current and previous inputs. IIR achieves a steep
// response with few coefficients and a small sample history.
class BiquadFilter {
public:
    // HPF: attenuate frequencies below cutoff (Hz). Configure one biquad.
    void configure_high_pass(double cutoff, double sample_rate, double q) {
        // Cookbook: omega = 2*pi*cutoff/sample_rate, in radians per sample.
        // Pi is rounded to nine decimal places.
        const double omega = 2.0 * 3.141592654 * cutoff / sample_rate;
        // Calculate cos(omega) once and reuse it in the coefficients.
        const double cosine = cos(omega);
        // Cookbook: alpha = sin(omega)/(2*Q); Q controls damping.
        const double alpha = sin(omega) / (2.0 * q);
        // Cookbook: a0 = 1 + alpha. Divide all coefficients by a0 so a0 becomes 1.
        const double a0 = 1.0 + alpha;
        // HPF: b0 = (1 + cos(omega))/2; store b0/a0.
        b0_ = (1.0 + cosine) / (2.0 * a0);
        // HPF: b1 = -(1 + cos(omega)); store b1/a0.
        b1_ = -(1.0 + cosine) / a0;
        // b2 equals b0, including normalization.
        b2_ = b0_;
        // Cookbook: a1 = -2*cos(omega); store a1/a0.
        a1_ = -2.0 * cosine / a0;
        // Cookbook: a2 = 1 - alpha; store a2/a0.
        a2_ = (1.0 - alpha) / a0;
    }

    // Reject high frequencies above cutoff.
    void configure_low_pass(double cutoff, double sample_rate, double q) {
        // Cookbook: omega = 2*pi*cutoff/sample_rate, in radians per sample.
        // Pi is rounded to nine decimal places.
        const double omega = 2.0 * 3.141592654 * cutoff / sample_rate;
        // Calculate cos(omega) once and reuse it in the coefficients.
        const double cosine = cos(omega);
        // Cookbook: alpha = sin(omega)/(2*Q); Q controls damping.
        const double alpha = sin(omega) / (2.0 * q);
        // Cookbook: a0 = 1 + alpha. Divide all coefficients by a0 so a0 becomes 1.
        const double a0 = 1.0 + alpha;
        // Cookbook LPF: b0 = (1-cos)/2; b1 = 1-cos, before normalization.
        // Normalized b0 filter coefficient.
        b0_ = (1.0 - cosine) / (2.0 * a0);
        // Normalized b1 filter coefficient.
        b1_ = (1.0 - cosine) / a0;
        // b2 equals b0, including normalization.
        b2_ = b0_;
        // Cookbook: a1 = -2*cos(omega); store a1/a0.
        a1_ = -2.0 * cosine / a0;
        // Cookbook: a2 = 1 - alpha; store a2/a0.
        a2_ = (1.0 - alpha) / a0;
    }

    // Clear the filter sample history.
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

    // x is the current input x[n]; y is the filtered output y[n].
    double process(double x) {
        // Cookbook: y[n] = b0*x[n] + b1*x[n-1] + b2*x[n-2] - a1*y[n-1] - a2*y[n-2]. All coefficients are already normalized.
        const double y = b0_ * x + b1_ * x1_ + b2_ * x2_ - a1_ * y1_ - a2_ * y2_;
        // Shift the input history (the old x1 becomes x2).
        x2_ = x1_;
        x1_ = x;
        // Shift the output history (the old y1 becomes y2).
        y2_ = y1_;
        y1_ = y;
        // Return y[n] to the next filter section.
        return y;
    }

private:
    // Feedforward coefficients multiply the current and previous input samples.
    // b0 initially equals 1.0 so that if process() is called before configure(), the filter passes the input unchanged. y = 1 * x = x.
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
    // Configure four independent BiquadFilter instances (each has its own history).
    void configure(double low, double high, double sample_rate) {
        // low is the lower cutoff; high is the upper cutoff, both in Hz.
        // Use the Butterworth Q pair defined above for both filter edges.
        // The Cookbook supplies each biquad's equations; these Qs set its damping.
        high_pass_.configure_high_pass(low, sample_rate, BUTTERWORTH_Q1);

        high_pass_second_.configure_high_pass(low, sample_rate, BUTTERWORTH_Q2);

        low_pass_.configure_low_pass(high, sample_rate, BUTTERWORTH_Q1);

        low_pass_second_.configure_low_pass(high, sample_rate, BUTTERWORTH_Q2);
        // Start all four sections with an empty history after reconfiguration.
        // Clear the filter sample history.
        reset();
    }

    // Clear the filter sample history.
    void reset() {
        high_pass_.reset();

        low_pass_.reset();

        high_pass_second_.reset();

        low_pass_second_.reset();
    }

    // Pass one sample through the four filter sections, one output into the next input.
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
    // First high-pass biquad: lower cutoff, BUTTERWORTH_Q1.
    BiquadFilter high_pass_;
    // First low-pass biquad: upper cutoff, BUTTERWORTH_Q1.
    BiquadFilter low_pass_;
    // Second high-pass biquad: same lower cutoff, BUTTERWORTH_Q2.
    BiquadFilter high_pass_second_;
    // Second low-pass biquad: same upper cutoff, BUTTERWORTH_Q2.
    BiquadFilter low_pass_second_;
};

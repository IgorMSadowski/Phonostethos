#pragma once
/**
 * BandPassFilter.h - implements the floating-point high-pass/low-pass biquad cascade.
 *
 * DspProcessor owns this header-only filter. 
 * It uses the linked W3C Audio EQ Cookbook formulas, normalized by a0, with two biquads per fourth-order Butterworth edge. 
 * Filter state persists between samples and is reset at stream/profile transitions.
 *
 * - configure_high_pass(): select the Cookbook high-pass coefficients for one second-order section.
 * - configure_low_pass(): select the Cookbook low-pass coefficients for one second-order section.
 * - reset(): clear processing history so a new stream does not inherit old samples.
 * - process(): advance the persistent IIR state and return one filtered sample.
 */



// Include trigonometry, square roots, logarithms and finite-value checks.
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

namespace phono_app { 
// One biquad is a second-order IIR filter. It remembers two previous inputs
// and two previous outputs, so each new sample can be processed immediately.
// Declare BiquadFilter and its related operations/state.
class BiquadFilter {
// The class operations callable by other code.
public:
    // Reject low frequencies below cutoff. All frequencies are specified in Hz.
    void configure_high_pass(double cutoff, double sample_rate, double q) {
        // Convert the cutoff from Hz into radians per sample: omega = 2*pi*fc/Fs.
        // Initialize omega to 2.0 * 3.14159265358979323846 * cutoff / sample_rate.
        const double omega = 2.0 * 3.14159265358979323846 * cutoff / sample_rate;
        // Initialize cosine to cos(omega).
        const double cosine = cos(omega);
        // Initialize alpha to sin(omega) / (2.0 * q).
        const double alpha = sin(omega) / (2.0 * q);
        // Initialize a0 to 1.0 + alpha.
        const double a0 = 1.0 + alpha;
        // Cookbook HPF: b0 = (1+cos)/2; b1 = -(1+cos), before normalization.
        // Set b0 to (1.0 + cosine) / (2.0 * a0).
        b0_ = (1.0 + cosine) / (2.0 * a0);
        // Set b1 to -(1.0 + cosine) / a0.
        b1_ = -(1.0 + cosine) / a0;
        // Normalize the remaining coefficients by a0 so process() needs no division.
        // Set b2 to b0_.
        b2_ = b0_;
        // Set a1 to -2.0 * cosine / a0.
        a1_ = -2.0 * cosine / a0;
        // Set a2 to (1.0 - alpha) / a0.
        a2_ = (1.0 - alpha) / a0;
    }

    // Reject high frequencies above cutoff.
    void configure_low_pass(double cutoff, double sample_rate, double q) {
        // Convert the cutoff from Hz into radians per sample: omega = 2*pi*fc/Fs.
        // Initialize omega to 2.0 * 3.14159265358979323846 * cutoff / sample_rate.
        const double omega = 2.0 * 3.14159265358979323846 * cutoff / sample_rate;
        // Initialize cosine to cos(omega).
        const double cosine = cos(omega);
        // Initialize alpha to sin(omega) / (2.0 * q).
        const double alpha = sin(omega) / (2.0 * q);
        // Initialize a0 to 1.0 + alpha.
        const double a0 = 1.0 + alpha;
        // Cookbook LPF: b0 = (1-cos)/2; b1 = 1-cos, before normalization.
        // Set b0 to (1.0 - cosine) / (2.0 * a0).
        b0_ = (1.0 - cosine) / (2.0 * a0);
        // Set b1 to (1.0 - cosine) / a0.
        b1_ = (1.0 - cosine) / a0;
        // Normalize the remaining coefficients by a0 so process() needs no division.
        // Set b2 to b0_.
        b2_ = b0_;
        // Set a1 to -2.0 * cosine / a0.
        a1_ = -2.0 * cosine / a0;
        // Set a2 to (1.0 - alpha) / a0.
        a2_ = (1.0 - alpha) / a0;
    }

    // Clear processing history so a new stream does not inherit old samples.
    void reset() {
        // Forget the previous signal, for example after changing filter mode.
        // Set x1 to 0.0.
        x1_ = 0.0;
        // Set x2 to 0.0.
        x2_ = 0.0;
        // Set y1 to 0.0.
        y1_ = 0.0;
        // Set y2 to 0.0.
        y2_ = 0.0;
    }

    double process(double input) {
        // Cookbook Direct Form I difference equation:
        // y[n] = b0*x[n] + b1*x[n-1] + b2*x[n-2]
        //                  - a1*y[n-1] - a2*y[n-2].
        // The coefficients already include division by a0 during configuration.
        // Initialize output to b0_ * input + b1_ * x1_ + b2_ * x2_ -.
        const double output = b0_ * input + b1_ * x1_ + b2_ * x2_ -
                              // Complete this expression or declaration.
                              a1_ * y1_ - a2_ * y2_;
        // Shift the saved samples: the current sample becomes the previous one.
        // Set x2 to x1_.
        x2_ = x1_;
        // Set x1 to input.
        x1_ = input;
        // Set y2 to y1_.
        y2_ = y1_;
        // Set y1 to output.
        y1_ = output;
        // Return output to the caller.
        return output;
    }

// Internal state used by this class.
private:
    // Feedforward coefficients multiply the current and previous input samples.
    // Initialize b0 to 1.0.
    double b0_ = 1.0;
    // Initialize b1 to 0.0.
    double b1_ = 0.0;
    // Initialize b2 to 0.0.
    double b2_ = 0.0;
    // Feedback coefficients multiply previous outputs (subtracted in process()).
    // Initialize a1 to 0.0.
    double a1_ = 0.0;
    // Initialize a2 to 0.0.
    double a2_ = 0.0;
    // x1/x2: inputs from one/two samples ago; y1/y2: corresponding past outputs.
    // Initialize x1 to 0.0.
    double x1_ = 0.0;
    // Initialize x2 to 0.0.
    double x2_ = 0.0;
    // Initialize y1 to 0.0.
    double y1_ = 0.0;
    // Initialize y2 to 0.0.
    double y2_ = 0.0;
};











// Signal path: HPF section 1 -> HPF section 2 -> LPF section 1 -> LPF section 2.
// Each edge is fourth order; the complete cascade contains four biquads.
// Declare BandPassFilter and its related operations/state.
class BandPassFilter {
// The class operations callable by other code.
public:
    void configure(double low, double high, double sample_rate) {
        // low is the lower cutoff; high is the upper cutoff, both in Hz.
        // Use the Butterworth Q pair defined above for both filter edges.
        // The Cookbook supplies each biquad's equations; these Qs set its damping.
        // Call high_pass_.configure_high_pass with the arguments shown here.
        high_pass_.configure_high_pass(low, sample_rate, BUTTERWORTH_Q1);
        // Call high_pass_second_.configure_high_pass with the arguments shown here.
        high_pass_second_.configure_high_pass(low, sample_rate, BUTTERWORTH_Q2);
        // Call low_pass_.configure_low_pass with the arguments shown here.
        low_pass_.configure_low_pass(high, sample_rate, BUTTERWORTH_Q1);
        // Call low_pass_second_.configure_low_pass with the arguments shown here.
        low_pass_second_.configure_low_pass(high, sample_rate, BUTTERWORTH_Q2);
        // Start all four sections with an empty history after reconfiguration.
        // Clear processing history so a new stream does not inherit old samples.
        reset();
    }

    // Clear processing history so a new stream does not inherit old samples.
    void reset() {
        // Call high_pass_.reset with the arguments shown here.
        high_pass_.reset();
        // Call low_pass_.reset with the arguments shown here.
        low_pass_.reset();
        // Call high_pass_second_.reset with the arguments shown here.
        high_pass_second_.reset();
        // Call low_pass_second_.reset with the arguments shown here.
        low_pass_second_.reset();
    }

    double process(double input) {
        // Process one sample through all four sections, using the same order
        // as the signal path above. Each section maintains its own history.
        // Initialize sample to high_pass_.process(input).
        double sample = high_pass_.process(input);
        // Set sample to high_pass_second_.process(sample).
        sample = high_pass_second_.process(sample);
        // Set sample to low_pass_.process(sample).
        sample = low_pass_.process(sample);
        // Set sample to low_pass_second_.process(sample).
        sample = low_pass_second_.process(sample);
        // Return sample to the caller.
        return sample;
    }

// Internal helpers and state used by this class.
private:
    // Declare high pass for this class instance.
    BiquadFilter high_pass_;
    // Declare low pass for this class instance.
    BiquadFilter low_pass_;
    // Declare high pass second for this class instance.
    BiquadFilter high_pass_second_;
    // Declare low pass second for this class instance.
    BiquadFilter low_pass_second_;
};
}

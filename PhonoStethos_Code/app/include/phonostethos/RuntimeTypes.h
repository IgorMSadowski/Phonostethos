/**
 * RuntimeTypes.h - Shared constants and data structures used by the server.
 *
 * Connections:
 * main.cpp defines the shared running flag and constructs Options.
 *
 * Functions and data:
 * - FilterMode: General, Heart and Lung filter profiles.
 * - DataPacket: normalized waveform and FFT magnitudes.
 */

// Prevent repeated inclusion of this header.
#pragma once

// Fixed-size sample and byte arrays.
#include <array>
// Atomic flags and counters shared between threads.
#include <atomic>
// Size_t for sizes and array indexes.
#include <cstddef>
// Fixed-width integers for PCM samples and network packets.
#include <cstdint>
// Filesystem paths and directory operations.

// Strings for filenames, device paths and messages.
#include <string>

using namespace std;

// Processing rate in samples per second: all live and stored audio uses 8000 Hz.
const unsigned kSampleRate = 8000;
// One processing block is 512 mono frames, 512 / 8000 Hz = 64 ms.
const size_t kPeriodFrames = 512;
// The rolling FFT history contains 1024 samples (128 ms at 8 kHz).
const size_t kFftFrames = 1024;
// Transmit bins 0..511; the separate Nyquist output at 512 is omitted as its not needed.
// deltaf = 8000 / 1024 = 7.8125 Hz per bin; bin 511 = 3992.1875 Hz.
const size_t kFftBins = 512;
// Pi used by the DSP tests.
const double kPi = 3.14159265358979323846;
// Shared flag controlling the server and worker loops.
extern atomic<bool> running;

// Filter profile selected by the GUI.
enum class FilterMode : unsigned {
    // General auscultation mode.
    GENERAL = 0,
    // Heart auscultation mode.
    HEART = 1,
    // Lung auscultation mode.
    LUNG = 2,
};

// Startup options for the server.
struct Options {
    // Static TCP server address.
    string bind_address = "10.42.0.3";
    // TCP server port.
    uint16_t port = 8080;
    // Default ALSA input device.
    string capture_pcm = "plughw:CARD=HiFiAudio,DEV=0";
    // Default ALSA output device.
    string playback_pcm = "plughw:CARD=Headphones,DEV=0";
    // Default path exposed by the custom LED character driver.
    string led_device = "/dev/phonostethos_leds";
};

// Waveform and FFT data sent through DataQueue.
struct DataPacket {
    // The 1024 normalized, unwindowed processed samples sent to the GUI.
    array<float, kFftFrames> waveform{};
    // 512 linear peak amplitudes for bins 0..511; framing is added only during serialization.
    array<float, kFftBins> fft_magnitudes{};
};

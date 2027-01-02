/**
 * RuntimeTypes.h - Shared constants and data structures used by the server.
 *
 * Connections:
 * main.cpp defines the shared running flag and constructs Options.
 * AudioEngine and DspProcessor use the audio constants. AudioEngine publishes
 * DataPacket to DataQueue; NetworkManager receives and transmits it.
 *
 * Functions and data:
 * - Options: startup configuration for TCP, ALSA and the LED driver.
 * - FilterMode: General, Heart and Lung filter profiles.
 * - DataPacket: normalized waveform and FFT magnitudes.
 */

// Prevent repeated inclusion of this header.
#pragma once

// Fixed-size arrays for the waveform and FFT magnitudes.
#include <array>
// Atomic access to the shared running flag.
#include <atomic>
// Size_t for sizes and array indexes.
#include <cstddef>
// Fixed-width integer types, including uint16_t for the TCP port.
#include <cstdint>
// Strings for the TCP address, ALSA device names and LED device path.
#include <string>

using namespace std;

// Live audio processing sample rate in Hz.
const unsigned SAMPLE_RATE = 8000;
// One processing block is 512 mono frames, 512 / 8000 Hz = 64 ms.
const size_t PERIOD_FRAMES = 512;
// The rolling FFT history contains 1024 samples (128 ms at 8 kHz).
const size_t FFT_FRAMES = 1024;
// Transmit bins 0..511; the 4000 Hz Nyquist bin (512) is omitted.
// deltaf = 8000 / 1024 = 7.8125 Hz per bin; bin 511 = 3992.1875 Hz.
const size_t FFT_BINS = 512;
// Shared shutdown flag defined in main.cpp. Each thread reads it with load().
// store(false) requests shutdown; the atomic type protects individual reads and writes.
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
    // Default ALSA input device; S90phonostethos selects phono_capture_48k at startup.
    string capture_pcm = "plughw:CARD=HiFiAudio,DEV=0";
    // Default ALSA output device for live headphone audio.
    string playback_pcm = "plughw:CARD=Headphones,DEV=0";
    // Default path exposed by the custom LED character driver.
    string led_device = "/dev/phonostethos_leds";
};

// Waveform and FFT data sent through DataQueue.
struct DataPacket {
    // The 1024 normalized, unwindowed processed samples sent to the GUI.
    array<float, FFT_FRAMES> waveform{};
    // Linear FFT peak amplitudes for bins 0..511. The network protocol adds framing.
    array<float, FFT_BINS> fft_magnitudes{};
};

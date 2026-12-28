/**
 * RuntimeTypes.h - Shared constants and data structures used by the server.
 *
 * Connections:
 * AudioEngine, DspProcessor, FileIoManager, NetworkManager and Queues.h use these types.
 * main.cpp defines the shared running flag and constructs Options.
 * ArchiveIdentity is shared by SystemController and FileIO to validate selected recordings.
 *
 * Functions and data:
 * - FilterMode: General, Heart and Lung filter profiles.
 * - Options: server address, audio devices and storage path.
 * - DataPacket: normalized waveform and FFT magnitudes.
 * - ArchiveIdentity: file metadata used to detect a changed or replaced recording.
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
#include <filesystem>
// Strings for filenames, device paths and messages.
#include <string>
// The device, inode and size types used by ArchiveIdentity.
#include <sys/types.h>

using namespace std;

// Processing rate in samples per second: all live and stored audio uses 8000 Hz.
constexpr unsigned kSampleRate = 8000;
// One processing block is 512 mono frames, or 64 ms at 8 kHz.
constexpr size_t kPeriodFrames = 512;
// The rolling FFT history contains 1024 samples (128 ms at 8 kHz).
constexpr size_t kFftFrames = 1024;
// Transmit bins 0..511; the separate Nyquist output at 512 is omitted.
constexpr size_t kFftBins = 512;
// Pi used when converting filter frequency to radians per sample.
constexpr double kPi = 3.14159265358979323846;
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
    // USB storage mount point.
    filesystem::path storage = "/media/usb_storage";
    // Default path exposed by the custom LED character driver.
    string led_device = "/dev/phonostethos_leds";
    // Require storage to be a mounted filesystem.
    bool require_mounted_storage = true;
};

// Waveform and FFT data sent through DataQueue.
struct DataPacket {
    // The 1024 normalized, unwindowed processed samples sent to the GUI.
    array<float, kFftFrames> waveform{};
    // 512 linear peak amplitudes for bins 0..511; framing is added only during serialization.
    array<float, kFftBins> fft_magnitudes{};
};

// A file ID resolves to this snapshot. Before play/delete, FileIO checks that
// the file still matches (USB removal/replacement must not select a different file).
// File identity snapshot used when playing or deleting a recording.
struct ArchiveIdentity {
    // File name without the directory path.
    string basename;
    // Device identifier from file metadata.
    dev_t device = 0;
    // Inode identifier used to detect file replacement.
    ino_t inode = 0;
    // File size in bytes.
    off_t size = 0;
    // Whole seconds of the file modification timestamp.
    std::int64_t modified_seconds = 0;
    // Keep full precision when checking for a replaced file.
    long modified_nanoseconds = 0;
};

/**
 * RuntimeTypes.h - defines shared audio constants, runtime options, telemetry and archive identities.
 *
 * CONNECTIONS: This header is included by managers, queues and DSP classes. It declares running, which main.cpp defines. ArchiveIdentity lets FileIO reject a changed file instead of silently playing/deleting a different file with an old GUI ID.
 */



// Compile these declarations once per translation unit, even if included repeatedly.
#pragma once

// Include fixed-size sample and byte arrays whose capacity is known at compile time.
#include <array>
// Include shared flags and counters that must be read/written atomically.
#include <atomic>
// Include size_t for sizes and array indexes.
#include <cstddef>
// Include integer types with exact bit widths used by PCM and the binary protocol.
#include <cstdint>
// Include storage paths, directory scans and file metadata operations.
#include <filesystem>
// Include owned filenames, device paths and diagnostic text.
#include <string>
// Include the device, inode and size types used by ArchiveIdentity.
#include <sys/types.h>

// Allow the names in this namespace without repeating its prefix.
using namespace std;

// Keep these declarations in the project namespace and avoid global name collisions.
namespace phono_app {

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
// Declare running for this operation.
extern atomic<bool> running;

// Give the following named choices distinct typed values.
enum class FilterMode : unsigned {
    // Set GENERAL to 0,.
    GENERAL = 0,
    // Set HEART to 1,.
    HEART = 1,
    // Set LUNG to 2,.
    LUNG = 2,
};

// Group the related fields in one plain data record.
struct Options {
    // Initialize bind address to "10.42.0.3".
    string bind_address = "10.42.0.3";
    // Initialize port to 8080.
    uint16_t port = 8080;
    // Initialize capture pcm to "plughw:CARD=HiFiAudio,DEV=0".
    string capture_pcm = "plughw:CARD=HiFiAudio,DEV=0";
    // Initialize playback pcm to "plughw:CARD=Headphones,DEV=0".
    string playback_pcm = "plughw:CARD=Headphones,DEV=0";
    // Initialize storage to "/media/usb_storage".
    filesystem::path storage = "/media/usb_storage";
    // Default path exposed by the custom LED character driver.
    string led_device = "/dev/phonostethos_leds";
    // Initialize require mounted storage to true.
    bool require_mounted_storage = true;
};

// Group the related fields in one plain data record.
struct DataPacket {
    // The 1024 normalized, unwindowed processed samples sent to the GUI.
    array<float, kFftFrames> waveform{};
    // 512 linear peak amplitudes for bins 0..511; framing is added only during serialization.
    array<float, kFftBins> fft_magnitudes{};
};

// A file ID resolves to this snapshot. Before play/delete, FileIO checks that
// the file still matches (USB removal/replacement must not select a different file).
// Group the related fields in one plain data record.
struct ArchiveIdentity {
    // Declare basename for this operation.
    string basename;
    // Initialize device to 0.
    dev_t device = 0;
    // Initialize inode to 0.
    ino_t inode = 0;
    // Initialize size to 0.
    off_t size = 0;
    // Whole seconds of the file modification timestamp.
    std::int64_t modified_seconds = 0;
    // Keep full precision when checking for a replaced file.
    long modified_nanoseconds = 0;
};

}

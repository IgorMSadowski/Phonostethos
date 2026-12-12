/**
 * runtime_test.cpp - checks runtime with a small repeatable program.
 *
 * CONNECTIONS: The includes below identify the real project APIs/libraries under test. Its Makefile or app/CMakeLists.txt builds this test separately from the production server. Read the neighboring README before running a hardware test.
 *
 * FUNCTIONS:
 * - await_result(): await result.
 * - identity(): identity.
 * - main(): run this standalone test and return success only if its checks pass.
 * - fileio(): fileio.
 * - leds(): leds.
 * - led_bytes(): led bytes.
 */

// API DOCUMENTATION FOR THIS FILE:
// libsndfile: SNDFILE/SF_INFO, WAV open, sample I/O, errors and checked close:
// https://libsndfile.github.io/libsndfile/api.html
// POSIX descriptor open/flags; related read/write/close system calls:
// https://man7.org/linux/man-pages/man2/open.2.html
// These links document external library/OS APIs; project class methods are
// implemented in the corresponding project headers and source files.


// Include the DspProcessor class/types used here; performs live band-pass filtering, gain/limiting and rolling FFT analysis.
#include "phonostethos/DspProcessor.h"
// Include the FileIoManager class/types used here; implements th_FileIO: WAV recording/playback, archive management and FAT32 USB storage operations.
#include "phonostethos/FileIoManager.h"
// Include the LedDriver class/types used here; wraps the LED character-device descriptor in user space.
#include "phonostethos/LedDriver.h"

// Include fixed-size sample and byte arrays whose capacity is known at compile time.
#include <array>
// Include assertions that stop a test when an expected result is false.
#include <cassert>
// Include trigonometry, square roots, logarithms and finite-value checks.
#include <cmath>
// Include process exit, allocation or numeric conversion functions.
#include <cstdlib>
// Include read mount information through a C++ input stream.
#include <fstream>
// Include file type/identity metadata and permission bits.
#include <sys/stat.h>
// Include POSIX descriptor read/write/close and synchronization calls.
#include <unistd.h>

// Allow the names in this namespace without repeating its prefix.
using namespace phono_app;

// Keep these declarations in the project namespace and avoid global name collisions.
namespace {
MainMessage await_result(CommandQueue& queue, WorkerResultCode result, uint32_t operation) {
    // Initialize deadline to std::chrono::steady_clock::now() + std::chrono::seconds(5).
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    // Repeat this block while its condition remains true; recheck shared state on each pass.
    while (std::chrono::steady_clock::now() < deadline) {
        // Declare message for this operation.
        MainMessage message;
        // Test the condition queue.dequeue(message) && message.result_code == result &&.
        if (queue.dequeue(message) && message.result_code == result &&
            message.operation_id == operation) return message;
    }
    // Verify this expected result; fail the test if it is not satisfied.
    assert(false && "Worker result did not arrive");
    // Return {} to the caller.
    return {};
}

ArchiveIdentity identity(const std::filesystem::path& path) {
    // Allocate file metadata storage for the checked stat/fstat call.
    struct stat metadata {};
    /* API: lstat
     * Documentation: https://man7.org/linux/man-pages/man2/lstat.2.html
     * Read path metadata without following its final symbolic link. Check the return and expected regular-file identity before file operations.
     */
    // Verify this expected result; fail the test if it is not satisfied.
    assert(lstat(path.c_str(), &metadata) == 0);
    // Return {path.filename().string(), metadata.st_dev, metadata.st_ino, to the caller.
    return {path.filename().string(), metadata.st_dev, metadata.st_ino,
            // Keep both parts of the file timestamp.
            metadata.st_size, metadata.st_mtim.tv_sec, metadata.st_mtim.tv_nsec};
}
}

// Run this standalone test and return success only if its checks pass.
int main() {
    // A known 500 Hz sine should produce a 0.25 peak at FFT bin 64.
    // Declare dsp for this operation.
    DspProcessor dsp;
    // Planning before any worker starts.
    assert(dsp.initialize());
    // Complete this expression or declaration.
    std::array<int16_t, 1024> sine{};
    // Visit the specified items/indexes in order.
    for (size_t i = 0; i < sine.size(); ++i) {
        // Set sine[i] to static_cast<int16_t>(8192 * std::sin(2 * kPi * 500 * i / 8000)).
        sine[i] = static_cast<int16_t>(8192 * std::sin(2 * kPi * 500 * i / 8000));
    }
    // Complete this expression or declaration.
    std::array<float, 512> spectrum{};
    // Call dsp.computeFFT with the arguments shown here.
    dsp.computeFFT(sine.data(), spectrum.data(), 512);
    // Verify this expected result; fail the test if it is not satisfied.
    assert(!dsp.fftReady());
    // Call dsp.computeFFT with the arguments shown here.
    dsp.computeFFT(sine.data() + 512, spectrum.data(), 512);
    // Verify this expected result; fail the test if it is not satisfied.
    assert(dsp.fftReady());
    // Verify this expected result; fail the test if it is not satisfied.
    assert(std::abs(spectrum[64] - 0.25F) < 0.003F);
    // Visit the specified items/indexes in order.
    for (size_t i = 0; i < sine.size(); ++i) {
        // Verify this expected result; fail the test if it is not satisfied.
        assert(dsp.waveform()[i] == static_cast<float>(sine[i]) / 32768);
    }
    // Complete this expression or declaration.
    std::array<float, 4> levels{{-40000, -12.5F, 12.5F, 40000}};
    // Complete this expression or declaration.
    std::array<int16_t, 4> limited{};
    // Call dsp.applyGainWithLimiter with the arguments shown here.
    dsp.applyGainWithLimiter(levels.data(), limited.data(), 4, 2);
    // Verify this expected result; fail the test if it is not satisfied.
    assert((limited == std::array<int16_t, 4>{{-32768, -25, 25, 32767}}));

    // Initialize directory to "/tmp/phonostethos-runtime-XXXXXX".
    char directory[] = "/tmp/phonostethos-runtime-XXXXXX";
    // Verify this expected result; fail the test if it is not satisfied.
    assert(mkdtemp(directory));
    // Declare options for this operation.
    Options options;
    // Set options.storage to directory.
    options.storage = directory;
    // Set options.require mounted storage to false.
    options.require_mounted_storage = false;
    // Initialize path to options.storage / "GENERAL_20261104_120000_000001.wav".
    const auto path = options.storage / "GENERAL_20261104_120000_000001.wav";
    // Declare messages for this operation.
    CommandQueue messages;
    // Declare recording for this operation.
    CircularBuffer recording, playback;
    FileIoManager fileio(options, messages, recording, playback);
    // Verify this expected result; fail the test if it is not satisfied.
    assert(fileio.start());
    // Call await_result with the arguments shown here.
    await_result(messages, WorkerResultCode::FILEIO_READY, 0);
    // Declare request for this operation.
    FileIoManager::Request request;
    // Set request.kind to FileIoManager::RequestKind::OPEN_RECORD.
    request.kind = FileIoManager::RequestKind::OPEN_RECORD;
    // Set request.operation id to 1.
    request.operation_id = 1;
    // Set request.path to path.
    request.path = path;
    // Verify this expected result; fail the test if it is not satisfied.
    assert(fileio.request(request));
    // Verify this expected result; fail the test if it is not satisfied.
    assert(await_result(messages, WorkerResultCode::OPEN_READY, 1).error_code == 0);

    // Two full periods and a final partial chunk.
    std::array<int16_t, 1041> original{};
    // Visit the specified items/indexes in order.
    for (size_t i = 0; i < original.size(); ++i) original[i] = static_cast<int16_t>(i - 500);
    // Verify this expected result; fail the test if it is not satisfied.
    assert(recording.begin_session());
    // Verify this expected result; fail the test if it is not satisfied.
    assert(recording.push(original.data(), original.size()));
    // Close this sample buffer's production gate while preserving accepted samples for draining.
    recording.stop_producing();
    // Set request.kind to FileIoManager::RequestKind::CLOSE_RECORD.
    request.kind = FileIoManager::RequestKind::CLOSE_RECORD;
    // Set request.operation id to 2.
    request.operation_id = 2;
    // Verify this expected result; fail the test if it is not satisfied.
    assert(fileio.request(request));
    // Verify this expected result; fail the test if it is not satisfied.
    assert(await_result(messages, WorkerResultCode::RECORD_CLOSED, 2).error_code == 0);
    // Verify this expected result; fail the test if it is not satisfied.
    assert(recording.isEmpty());

    // Declare info for this operation.
    SF_INFO info{};
    // Initialize check to sf_open(path.c_str(), SFM_READ, &info).
    SNDFILE* check = sf_open(path.c_str(), SFM_READ, &info);
    // Verify this expected result; fail the test if it is not satisfied.
    assert(check && info.frames == 1041 && info.channels == 1 && info.samplerate == 8000);
    // Complete this expression or declaration.
    std::array<int16_t, 1041> saved{};
    /* API: sf_read_short
     * Documentation: https://libsndfile.github.io/libsndfile/api.html
     * Read at most the requested count of PCM16 samples into the supplied array. Returns the actual count; a short read needs EOF/error classification. Mono samples equal frames.
     */
    // Verify this expected result; fail the test if it is not satisfied.
    assert(sf_read_short(check, saved.data(), saved.size()) == 1041);
    // Verify this expected result; fail the test if it is not satisfied.
    assert(saved == original);
    /* API: sf_close
     * Documentation: https://libsndfile.github.io/libsndfile/api.html
     * Finalize/release a libsndfile handle. A nonzero result indicates a close/finalization error. This project closes retained POSIX descriptors separately.
     */
    // Verify this expected result; fail the test if it is not satisfied.
    assert(sf_close(check) == 0);

    // Set request.kind to FileIoManager::RequestKind::PREPARE_PLAYBACK.
    request.kind = FileIoManager::RequestKind::PREPARE_PLAYBACK;
    // Set request.operation id to 3.
    request.operation_id = 3;
    // Set request.identity to identity(path).
    request.identity = identity(path);
    // Verify this expected result; fail the test if it is not satisfied.
    assert(fileio.request(request));
    // Verify this expected result; fail the test if it is not satisfied.
    assert(await_result(messages, WorkerResultCode::PLAYBACK_READY, 3).error_code == 0);
    // Declare played for this operation.
    std::vector<int16_t> played;
    // Initialize deadline to std::chrono::steady_clock::now() + std::chrono::seconds(5).
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    // Repeat this block while its condition remains true; recheck shared state on each pass.
    while (std::chrono::steady_clock::now() < deadline) {
        // Complete this expression or declaration.
        std::array<int16_t, 512> block{};
        // Initialize count to playback.pop(block.data(), block.size()).
        const auto count = playback.pop(block.data(), block.size());
        // Call played.insert with the arguments shown here.
        played.insert(played.end(), block.begin(), block.begin() + count);
        // Test the condition playback.stopped() && playback.isEmpty(). If true, leave the current loop or switch branch.
        if (playback.stopped() && playback.isEmpty()) break;
    }
    // Verify this expected result; fail the test if it is not satisfied.
    assert(played == std::vector<int16_t>(original.begin(), original.end()));
    // Set request.kind to FileIoManager::RequestKind::STOP_PLAYBACK.
    request.kind = FileIoManager::RequestKind::STOP_PLAYBACK;
    // Set request.operation id to 4.
    request.operation_id = 4;
    // Verify this expected result; fail the test if it is not satisfied.
    assert(fileio.request(request));
    // Verify this expected result; fail the test if it is not satisfied.
    assert(await_result(messages, WorkerResultCode::PLAYBACK_CLOSED, 4).error_code == 0);
    // Set request.kind to FileIoManager::RequestKind::DELETE.
    request.kind = FileIoManager::RequestKind::DELETE;
    // Set request.operation id to 5.
    request.operation_id = 5;
    // Verify this expected result; fail the test if it is not satisfied.
    assert(fileio.request(request));
    // Verify this expected result; fail the test if it is not satisfied.
    assert(await_result(messages, WorkerResultCode::RECORDING_DELETED, 5).error_code == 0);
    // Verify this expected result; fail the test if it is not satisfied.
    assert(!std::filesystem::exists(path));
    // Call fileio.stop with the arguments shown here.
    fileio.stop();

    // Test user-space masks without touching GPIO or loading a module.
    // Initialize led path to options.storage / "led-bytes".
    const auto led_path = options.storage / "led-bytes";
    { std::ofstream create(led_path); }
    // Begin this local scope; scoped locks release when it ends.
    {
        LedDriver leds(led_path.string());
        // Verify this expected result; fail the test if it is not satisfied.
        assert(leds.openDriver());
        // HEART + GENERAL
        assert(leds.writeByte(0x05));
        // RECORDING
        assert(leds.writeByte(0x08));
        // All off
        assert(leds.writeByte(0x00));
    // 00 on close
    }
    std::ifstream led_bytes(led_path, std::ios::binary);
    const std::vector<unsigned char> actual((std::istreambuf_iterator<char>(led_bytes)), {});
    // Verify this expected result; fail the test if it is not satisfied.
    assert((actual == std::vector<unsigned char>{0x05, 0x08, 0x00, 0x00}));
    std::filesystem::remove_all(options.storage);
}

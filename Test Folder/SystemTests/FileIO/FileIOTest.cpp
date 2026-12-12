/**
 * FileIOTest.cpp - checks File IOTest with a small repeatable program.
 *
 * CONNECTIONS: The includes below identify the real project APIs/libraries under test. Its Makefile or app/CMakeLists.txt builds this test separately from the production server. Read the neighboring README before running a hardware test.
 *
 * FUNCTIONS:
 * - wait_result(): wait result.
 * - main(): run this standalone test and return success only if its checks pass.
 * - worker(): worker.
 */

// API DOCUMENTATION FOR THIS FILE:
// libsndfile: SNDFILE/SF_INFO, WAV open, sample I/O, errors and checked close:
// https://libsndfile.github.io/libsndfile/api.html
// POSIX descriptor open/flags; related read/write/close system calls:
// https://man7.org/linux/man-pages/man2/open.2.html
// These links document external library/OS APIs; project class methods are
// implemented in the corresponding project headers and source files.


// Exercise the real FileIO worker, its mailbox and both real circular buffers.
// Include the FileIoManager class/types used here; implements th_FileIO: WAV recording/playback, archive management and FAT32 USB storage operations.
#include "phonostethos/FileIoManager.h"
// Include libsndfile WAV handles, format descriptors and PCM read/write APIs.
#include <sndfile.h>
// Include file type/identity metadata and permission bits.
#include <sys/stat.h>
// Include POSIX descriptor read/write/close and synchronization calls.
#include <unistd.h>
// Include typed durations and monotonic deadlines.
#include <chrono>
// Include C-style file/console formatting used by this file.
#include <cstdio>
// Include process exit, allocation or numeric conversion functions.
#include <cstdlib>
// Include owned filenames, device paths and diagnostic text.
#include <string>
// Include variable-size byte frames and archive entry lists.
#include <vector>

// Allow the names in this namespace without repeating its prefix.
using namespace phono_app;

static bool wait_result(CommandQueue& queue, WorkerResultCode code, uint32_t operation) {
    // Initialize deadline to std::chrono::steady_clock::now() + std::chrono::seconds(5).
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    // Repeat this block while its condition remains true; recheck shared state on each pass.
    while (std::chrono::steady_clock::now() < deadline) {
        // Declare message for this operation.
        MainMessage message;
        // Test the condition !queue.dequeue(message) || message.result_code != code || message.operation_id != operation. If true, skip the rest of this pass and check the next loop iteration.
        if (!queue.dequeue(message) || message.result_code != code || message.operation_id != operation) continue;
        // Test the condition message.error_code != 0.
        if (message.error_code != 0) {
            // Print the diagnostic or test result for the operator.
            std::fprintf(stderr, "FAIL: worker returned error code %u\n", message.error_code);
            // Report failure or no available item to the caller.
            return false;
        }
        // Report success, readiness or an available result to the caller.
        return true;
    }
    // Print the diagnostic or test result for the operator.
    std::fprintf(stderr, "FAIL: worker did not report its result within five seconds\n");
    // Report failure or no available item to the caller.
    return false;
}

// Run this standalone test and return success only if its checks pass.
int main() {
    // Initialize directory to "/tmp/phono-fileio-test-XXXXXX".
    char directory[] = "/tmp/phono-fileio-test-XXXXXX";
    // Test the condition mkdtemp(directory) == nullptr.
    if (mkdtemp(directory) == nullptr) { std::perror("mkdtemp"); return 1; }
    // Declare options for this operation.
    Options options;
    // Set options.storage to directory.
    options.storage = directory;
    // This system test uses an isolated temporary directory.
    options.require_mounted_storage = false;
    // Initialize path to std::string(directory) + "/GENERAL_20261123_120000_000001.wav".
    std::string path = std::string(directory) + "/GENERAL_20261123_120000_000001.wav";
    // Print the diagnostic or test result for the operator.
    std::printf("Temporary test directory: %s\n", directory);
    // Declare messages for this operation.
    CommandQueue messages;
    // Declare recording buffer for this operation.
    CircularBuffer recording_buffer;
    // Declare playback buffer for this operation.
    CircularBuffer playback_buffer;
    FileIoManager worker(options, messages, recording_buffer, playback_buffer);
    // Test the condition !worker.start() || !wait_result(messages, WorkerResultCode::FILEIO_READY, 0). If true, return 1 to the caller.
    if (!worker.start() || !wait_result(messages, WorkerResultCode::FILEIO_READY, 0)) return 1;

    // Main -> FileIO mailbox: ask the worker to open a recording file.
    // Declare request for this operation.
    FileIoManager::Request request;
    // Set request.kind to FileIoManager::RequestKind::OPEN_RECORD.
    request.kind = FileIoManager::RequestKind::OPEN_RECORD;
    // Set request.operation id to 1.
    request.operation_id = 1;
    // Set request.path to path.
    request.path = path;
    // Test the condition !worker.request(request) || !wait_result(messages, WorkerResultCode::OPEN_READY, 1). If true, return 1 to the caller.
    if (!worker.request(request) || !wait_result(messages, WorkerResultCode::OPEN_READY, 1)) return 1;
    // Two full 512-sample blocks plus a final 17-sample tail.
    short original[1041];
    // Visit the specified items/indexes in order.
    for (int i = 0; i < 1041; i++) original[i] = static_cast<short>(i - 500);
    // Test the condition !recording_buffer.begin_session() || !recording_buffer.push(original, 1041). If true, return 1 to the caller.
    if (!recording_buffer.begin_session() || !recording_buffer.push(original, 1041)) return 1;
    // No samples can enter after STOP.
    recording_buffer.stop_producing();
    // Set request.kind to FileIoManager::RequestKind::CLOSE_RECORD.
    request.kind = FileIoManager::RequestKind::CLOSE_RECORD;
    // Set request.operation id to 2.
    request.operation_id = 2;
    // Test the condition !worker.request(request) || !wait_result(messages, WorkerResultCode::RECORD_CLOSED, 2). If true, return 1 to the caller.
    if (!worker.request(request) || !wait_result(messages, WorkerResultCode::RECORD_CLOSED, 2)) return 1;

    // Read the saved file independently to check the worker's complete output.
    // Declare info for this operation.
    SF_INFO info{};
    // Initialize file to sf_open(path.c_str(), SFM_READ, &info).
    SNDFILE* file = sf_open(path.c_str(), SFM_READ, &info);
    // Test the condition file == nullptr. If true, return 1 to the caller.
    if (file == nullptr) return 1;
    // Declare saved for this operation.
    short saved[1041];
    // Initialize exact to info.frames == 1041 && info.samplerate == 8000 && info.channels == 1 &&.
    bool exact = info.frames == 1041 && info.samplerate == 8000 && info.channels == 1 &&
                 /* API: sf_read_short
                  * Documentation: https://libsndfile.github.io/libsndfile/api.html
                  * Read at most the requested count of PCM16 samples into the supplied array. Returns the actual count; a short read needs EOF/error classification. Mono samples equal frames.
                  */
                 // Call sf_read_short with the arguments shown here.
                 sf_read_short(file, saved, 1041) == 1041;
    /* API: sf_close
     * Documentation: https://libsndfile.github.io/libsndfile/api.html
     * Finalize/release a libsndfile handle. A nonzero result indicates a close/finalization error. This project closes retained POSIX descriptors separately.
     */
    // Test the condition sf_close(file) != 0. If true, set exact to false.
    if (sf_close(file) != 0) exact = false;
    // Test the condition exact.
    if (exact) {
        // Visit the specified items/indexes in order.
        for (int i = 0; i < 1041; i++) {
            // Test the condition saved[i] != original[i]. If true, set exact to false.
            if (saved[i] != original[i]) exact = false;
        }
    }
    // Test the condition !exact || !recording_buffer.isEmpty().
    if (!exact || !recording_buffer.isEmpty()) {
        // Print the diagnostic or test result for the operator.
        std::fprintf(stderr, "FAIL: recording file or final partial block differed\n");
        // Return 1 to the caller.
        return 1;
    }
    std::puts("PASS: recording mailbox -> buffer pop -> WAV write -> STOP drain/close, all 1041 samples saved");

    // Allocate file metadata storage for the checked stat/fstat call.
    struct stat metadata{};
    /* API: lstat
     * Documentation: https://man7.org/linux/man-pages/man2/lstat.2.html
     * Read path metadata without following its final symbolic link. Check the return and expected regular-file identity before file operations.
     */
    // Test the condition lstat(path.c_str(), &metadata) != 0. If true, return 1 to the caller.
    if (lstat(path.c_str(), &metadata) != 0) return 1;
    // Set request.kind to FileIoManager::RequestKind::PREPARE_PLAYBACK.
    request.kind = FileIoManager::RequestKind::PREPARE_PLAYBACK;
    // Set request.operation id to 3.
    request.operation_id = 3;
    // Set request.identity.basename to "GENERAL_20261123_120000_000001.wav".
    request.identity.basename = "GENERAL_20261123_120000_000001.wav";
    // Set request.identity.device to metadata.st_dev.
    request.identity.device = metadata.st_dev;
    // Set request.identity.inode to metadata.st_ino.
    request.identity.inode = metadata.st_ino;
    // Set request.identity.size to metadata.st_size.
    request.identity.size = metadata.st_size;
    // Match the whole seconds of the WAV timestamp.
    request.identity.modified_seconds = metadata.st_mtim.tv_sec;
    // Match the fractional part too.
    request.identity.modified_nanoseconds = metadata.st_mtim.tv_nsec;
    // Test the condition !worker.request(request) || !wait_result(messages, WorkerResultCode::PLAYBACK_READY, 3). If true, return 1 to the caller.
    if (!worker.request(request) || !wait_result(messages, WorkerResultCode::PLAYBACK_READY, 3)) return 1;
    // FileIO pushes playback; this test consumes as AudioDSP would.
    // Declare played for this operation.
    std::vector<short> played;
    // Initialize deadline to std::chrono::steady_clock::now() + std::chrono::seconds(5).
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    // Repeat this block while its condition remains true; recheck shared state on each pass.
    while (std::chrono::steady_clock::now() < deadline) {
        // Declare block for this operation.
        short block[512];
        // Initialize count to playback_buffer.pop(block, 512).
        size_t count = playback_buffer.pop(block, 512);
        // Visit the specified items/indexes in order.
        for (size_t i = 0; i < count; i++) played.push_back(block[i]);
        // Test the condition playback_buffer.stopped() && playback_buffer.isEmpty(). If true, leave the current loop or switch branch.
        if (playback_buffer.stopped() && playback_buffer.isEmpty()) break;
    }
    // Test the condition played.size() != 1041. If true, return 1 to the caller.
    if (played.size() != 1041) return 1;
    // Visit the specified items/indexes in order.
    for (int i = 0; i < 1041; i++) {
        // Test the condition played[i] != original[i]. If true, return 1 to the caller.
        if (played[i] != original[i]) return 1;
    }
    // Set request.kind to FileIoManager::RequestKind::STOP_PLAYBACK.
    request.kind = FileIoManager::RequestKind::STOP_PLAYBACK;
    // Set request.operation id to 4.
    request.operation_id = 4;
    // Test the condition !worker.request(request) || !wait_result(messages, WorkerResultCode::PLAYBACK_CLOSED, 4). If true, return 1 to the caller.
    if (!worker.request(request) || !wait_result(messages, WorkerResultCode::PLAYBACK_CLOSED, 4)) return 1;
    std::puts("PASS: playback mailbox -> WAV read -> playback buffer push -> exact samples and EOF");
    // Set request.kind to FileIoManager::RequestKind::DELETE.
    request.kind = FileIoManager::RequestKind::DELETE;
    // Set request.operation id to 5.
    request.operation_id = 5;
    // Test the condition !worker.request(request) || !wait_result(messages, WorkerResultCode::RECORDING_DELETED, 5). If true, return 1 to the caller.
    if (!worker.request(request) || !wait_result(messages, WorkerResultCode::RECORDING_DELETED, 5)) return 1;
    // Call worker.stop with the arguments shown here.
    worker.stop();
    // Test the condition access(path.c_str(), F_OK) == 0 || rmdir(directory) != 0. If true, return 1 to the caller.
    if (access(path.c_str(), F_OK) == 0 || rmdir(directory) != 0) return 1;
    std::puts("PASS: validated delete, worker stop and temporary-file cleanup");
    // Return 0 to the caller.
    return 0;
}

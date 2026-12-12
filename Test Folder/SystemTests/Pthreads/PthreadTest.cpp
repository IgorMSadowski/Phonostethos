/**
 * PthreadTest.cpp - checks Pthread Test with a small repeatable program.
 *
 * CONNECTIONS: The includes below identify the real project APIs/libraries under test. Its Makefile or app/CMakeLists.txt builds this test separately from the production server. Read the neighboring README before running a hardware test.
 *
 * FUNCTIONS:
 * - produce(): produce.
 * - main(): run this standalone test and return success only if its checks pass.
 */

// API DOCUMENTATION FOR THIS FILE:
// POSIX threads: creation, joining, mutexes and condition variables:
// https://man7.org/linux/man-pages/man7/pthreads.7.html
// These links document external library/OS APIs; project class methods are
// implemented in the corresponding project headers and source files.


// Exercise the actual project's CircularBuffer, CommandQueue and DataQueue.
// Include the CircularBuffer class/types used here; implements the shared PCM16 circular sample buffer.
#include "phonostethos/CircularBuffer.h"
// Include the shared message queues and their payload types.
#include "phonostethos/Queues.h"
// Include shared flags and counters that must be read/written atomically.
#include <atomic>
// Include C-style file/console formatting used by this file.
#include <cstdio>
// Include byte copying/comparison and readable system-error strings.
#include <cstring>
// Include POSIX thread creation, mutexes and condition-variable APIs.
#include <pthread.h>
// Include nanosleep() for a short pause when the buffer is full.
#include <time.h>

// Allow the names in this namespace without repeating its prefix.
using namespace phono_app;

// Group the related fields in one plain data record.
struct Transfer {
    // Declare buffer for this operation.
    CircularBuffer buffer;
    // Declare results for this operation.
    CommandQueue results;
    // Declare failed for this operation.
    std::atomic<bool> failed{false};
};

static void* produce(void* context) {
    // Initialize transfer to static_cast<Transfer*>(context).
    Transfer* transfer = static_cast<Transfer*>(context);
    // Declare block for this operation.
    short block[512];
    // Visit the specified items/indexes in order.
    for (int number = 0; number < 16; number++) {
        // Visit the specified items/indexes in order.
        for (int i = 0; i < 512; i++) block[i] = number * 512 + i;
        // Repeat this block while its condition remains true; recheck shared state on each pass.
        while (!transfer->buffer.push(block, 512)) {
            // Test the condition transfer->failed.load(). If true, return nullptr to the caller.
            if (transfer->failed.load()) return nullptr;
            // Let the consumer free buffer space.
            const timespec pause{0, 1'000'000};
            nanosleep(&pause, nullptr);
        }
    }
    // EOF: consumer drains already accepted samples.
    transfer->buffer.stop_producing();
    // Declare result for this operation.
    MainMessage result;
    // Set result.kind to MessageKind::WORKER_RESULT.
    result.kind = MessageKind::WORKER_RESULT;
    // Set result.result code to WorkerResultCode::RECORD_CLOSED.
    result.result_code = WorkerResultCode::RECORD_CLOSED;
    // Set result.operation id to 42.
    result.operation_id = 42;
    // Send this record through the named protected queue; the receiver handles it later.
    transfer->results.enqueue(result);
    // Return nullptr to the caller.
    return nullptr;
}

// Run this standalone test and return success only if its checks pass.
int main() {
    // Declare transfer for this operation.
    Transfer transfer;
    // Test the condition !transfer.buffer.begin_session(). If true, return 1 to the caller.
    if (!transfer.buffer.begin_session()) return 1;
    // Declare worker for this operation.
    pthread_t worker;
    /* API: pthread_create
     * Documentation: https://man7.org/linux/man-pages/man7/pthreads.7.html
     * Start produce() on a second thread and pass it the address of shared data.
     * The buffer's own pthread mutex/condition protect its push/pop operations.
     */
    // Initialize error to pthread_create(&worker, nullptr, produce, &transfer).
    int error = pthread_create(&worker, nullptr, produce, &transfer);
    // Test the condition error != 0.
    if (error != 0) {
        // Print the diagnostic or test result for the operator.
        std::fprintf(stderr, "FAIL: pthread_create: %s\n", std::strerror(error));
        // Return 1 to the caller.
        return 1;
    }
    // Initialize received to 0.
    size_t received = 0;
    // A different block size forces partial pops and wrap-around.
    short block[200];
    // Repeat this block while its condition remains true; recheck shared state on each pass.
    while (received < 8192 && !transfer.failed.load()) {
        // Initialize count to transfer.buffer.pop(block, 200, std::chrono::milliseconds(1000)).
        size_t count = transfer.buffer.pop(block, 200, std::chrono::milliseconds(1000));
        // Test the condition count == 0.
        if (count == 0) {
            // Publish the new shared transfer.failed value atomically.
            transfer.failed.store(true);
            // Leave the current loop or switch branch.
            break;
        }
        // Visit the specified items/indexes in order.
        for (size_t i = 0; i < count; i++) {
            // Test the condition block[i] != static_cast<short>(received + i). If true, publish the new shared transfer.failed value atomically.
            if (block[i] != static_cast<short>(received + i)) transfer.failed.store(true);
        }
        // Update received using += count.
        received += count;
    }
    // API: pthread_join waits until the worker returns before shared data is destroyed.
    // Set error to pthread_join(worker, nullptr).
    error = pthread_join(worker, nullptr);
    // Test the condition error != 0 || transfer.failed.load() || received != 8192.
    if (error != 0 || transfer.failed.load() || received != 8192) {
        // Print the diagnostic or test result for the operator.
        std::fprintf(stderr, "FAIL: transfer lost/reordered samples, timed out or failed to join\n");
        // Return 1 to the caller.
        return 1;
    }
    // Declare result for this operation.
    MainMessage result;
    // Test the condition !transfer.results.dequeue(result) || result.operation_id != 42 ||.
    if (!transfer.results.dequeue(result) || result.operation_id != 42 ||
        result.kind != MessageKind::WORKER_RESULT) {
        // Print the diagnostic or test result for the operator.
        std::fprintf(stderr, "FAIL: worker result did not reach Main through CommandQueue\n");
        // Return 1 to the caller.
        return 1;
    }
    // Test the condition !transfer.buffer.isEmpty() || !transfer.buffer.stopped(). If true, return 1 to the caller.
    if (!transfer.buffer.isEmpty() || !transfer.buffer.stopped()) return 1;
    // Initialize later sample to 1.
    short later_sample = 1;
    // A closed gate rejects new samples.
    if (transfer.buffer.push(&later_sample, 1)) return 1;
    // Test the condition !transfer.buffer.begin_session(). If true, return 1 to the caller.
    if (!transfer.buffer.begin_session()) return 1;
    std::puts("PASS: 8192 ordered samples, buffer wrap-around, partial pops, EOF and reuse");
    std::puts("PASS: worker result through CommandQueue, pthread creation and join");

    // Declare telemetry for this operation.
    DataQueue telemetry;
    // Call telemetry.set_connected with the arguments shown here.
    telemetry.set_connected(true);
    // Declare first for this operation.
    DataPacket first, latest, received_packet;
    // Set first.waveform[0] to 0.1F.
    first.waveform[0] = 0.1F;
    // Set latest.waveform[0] to 0.2F.
    latest.waveform[0] = 0.2F;
    // Test the condition !telemetry.enqueue(first) || !telemetry.enqueue(latest) ||.
    // Take an available record through the named queue receive operation.
    // Take an available record through the named queue receive operation.
    if (!telemetry.enqueue(first) || !telemetry.enqueue(latest) ||
        !telemetry.dequeue(received_packet) || received_packet.waveform[0] != 0.2F ||
        telemetry.dequeue(received_packet)) {
        // Print the diagnostic or test result for the operator.
        std::fprintf(stderr, "FAIL: DataQueue did not retain exactly the latest snapshot\n");
        // Return 1 to the caller.
        return 1;
    }
    std::puts("PASS: DataQueue replaces an old visualization snapshot");
    // Return 0 to the caller.
    return 0;
}

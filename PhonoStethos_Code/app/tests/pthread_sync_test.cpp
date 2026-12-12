/**
 * pthread_sync_test.cpp - checks pthread sync with a small repeatable program.
 *
 * CONNECTIONS: The includes below identify the real project APIs/libraries under test. Its Makefile or app/CMakeLists.txt builds this test separately from the production server. Read the neighboring README before running a hardware test.
 *
 * FUNCTIONS:
 * - produce(): produce.
 * - consume(): consume.
 * - enqueue_results(): enqueue results.
 * - wait_for_close(): wait for close.
 * - main(): run this standalone test and return success only if its checks pass.
 */

// API DOCUMENTATION FOR THIS FILE:
// POSIX threads: creation, joining, mutexes and condition variables:
// https://man7.org/linux/man-pages/man7/pthreads.7.html
// These links document external library/OS APIs; project class methods are
// implemented in the corresponding project headers and source files.


// Include the CircularBuffer class/types used here; implements the shared PCM16 circular sample buffer.
#include "phonostethos/CircularBuffer.h"
// Include the shared message queues and their payload types.
#include "phonostethos/Queues.h"

// Include fixed-size sample and byte arrays whose capacity is known at compile time.
#include <array>
// Include assertions that stop a test when an expected result is false.
#include <cassert>
// Include POSIX thread creation, mutexes and condition-variable APIs.
#include <pthread.h>
// Include nanosleep() for a short pause when the buffer is full.
#include <time.h>

// Allow the names in this namespace without repeating its prefix.
using namespace phono_app;

// Keep these declarations in the project namespace and avoid global name collisions.
namespace {
// Group the related fields in one plain data record.
struct Transfer {
    // Declare buffer for this operation.
    CircularBuffer buffer{31};
    // Initialize received to 0.
    size_t received = 0;
};

// Force wrap-around and full-buffer retries while the other thread consumes.
void* produce(void* context) {
    // Initialize transfer to *static_cast<Transfer*>(context).
    auto& transfer = *static_cast<Transfer*>(context);
    // Visit the specified items/indexes in order.
    for (int block = 0; block < 1000; ++block) {
        // Complete this expression or declaration.
        std::array<int16_t, 15> samples{};
        // Visit the specified items/indexes in order.
        for (int i = 0; i < 15; ++i) samples[i] = block * 15 + i;
        // Repeat this block while its condition remains true; recheck shared state on each pass.
        while (!transfer.buffer.push(samples.data(), samples.size())) {
            // Let the consumer free buffer space.
            const timespec pause{0, 100'000};
            nanosleep(&pause, nullptr);
        }
    }
    // Close this sample buffer's production gate while preserving accepted samples for draining.
    transfer.buffer.stop_producing();
    // Return nullptr to the caller.
    return nullptr;
}

void* consume(void* context) {
    // Initialize transfer to *static_cast<Transfer*>(context).
    auto& transfer = *static_cast<Transfer*>(context);
    // Complete this expression or declaration.
    std::array<int16_t, 7> samples{};
    // Repeat this block while its condition remains true; recheck shared state on each pass.
    while (true) {
        // Initialize count to transfer.buffer.pop(samples.data(), samples.size()).
        const auto count = transfer.buffer.pop(samples.data(), samples.size());
        // Visit the specified items/indexes in order.
        for (size_t i = 0; i < count; ++i) {
            // Verify this expected result; fail the test if it is not satisfied.
            assert(samples[i] == static_cast<int>(transfer.received));
            // Advance this index/counter for the next item.
            ++transfer.received;
        }
        // Test the condition transfer.buffer.stopped() && transfer.buffer.isEmpty(). If true, leave the current loop or switch branch.
        if (transfer.buffer.stopped() && transfer.buffer.isEmpty()) break;
    }
    // Return nullptr to the caller.
    return nullptr;
}

void* enqueue_results(void* context) {
    // Initialize queue to *static_cast<CommandQueue*>(context).
    auto& queue = *static_cast<CommandQueue*>(context);
    // Visit the specified items/indexes in order.
    for (uint32_t i = 0; i < 1000; ++i) {
        // Declare message for this operation.
        MainMessage message;
        // Set message.kind to MessageKind::WORKER_RESULT.
        message.kind = MessageKind::WORKER_RESULT;
        // Set message.operation id to i.
        message.operation_id = i;
        // Verify this expected result; fail the test if it is not satisfied.
        assert(queue.enqueue(message));
    }
    // Return nullptr to the caller.
    return nullptr;
}

void* wait_for_close(void* context) {
    // Initialize queue to *static_cast<CommandQueue*>(context).
    auto& queue = *static_cast<CommandQueue*>(context);
    // Declare message for this operation.
    MainMessage message;
    // Verify this expected result; fail the test if it is not satisfied.
    assert(!queue.dequeue(message, std::chrono::seconds(10)));
    // Return nullptr to the caller.
    return nullptr;
}
}

// Run this standalone test and return success only if its checks pass.
int main() {
    // Declare transfer for this operation.
    Transfer transfer;
    // Verify this expected result; fail the test if it is not satisfied.
    assert(transfer.buffer.begin_session());
    // Declare producer for this operation.
    pthread_t producer, consumer;
    // Verify this expected result; fail the test if it is not satisfied.
    assert(pthread_create(&consumer, nullptr, consume, &transfer) == 0);
    // Verify this expected result; fail the test if it is not satisfied.
    assert(pthread_create(&producer, nullptr, produce, &transfer) == 0);
    // Verify this expected result; fail the test if it is not satisfied.
    assert(pthread_join(producer, nullptr) == 0);
    // Verify this expected result; fail the test if it is not satisfied.
    assert(pthread_join(consumer, nullptr) == 0);
    // Verify this expected result; fail the test if it is not satisfied.
    assert(transfer.received == 15000);
    // Initialize sample to 42.
    int16_t sample = 42;
    // STOP forbids later pushes.
    assert(!transfer.buffer.push(&sample, 1));
    // Verify this expected result; fail the test if it is not satisfied.
    assert(transfer.buffer.begin_session());
    // The next session inherits no samples.
    assert(transfer.buffer.isEmpty());

    // Declare queue for this operation.
    CommandQueue queue;
    // Declare first for this operation.
    pthread_t first, second;
    // Verify this expected result; fail the test if it is not satisfied.
    assert(pthread_create(&first, nullptr, enqueue_results, &queue) == 0);
    // Verify this expected result; fail the test if it is not satisfied.
    assert(pthread_create(&second, nullptr, enqueue_results, &queue) == 0);
    // Complete this expression or declaration.
    std::array<unsigned, 1000> seen{};
    // Visit the specified items/indexes in order.
    for (unsigned i = 0; i < 2000; ++i) {
        // Declare message for this operation.
        MainMessage message;
        // Verify this expected result; fail the test if it is not satisfied.
        assert(queue.dequeue(message, std::chrono::seconds(5)));
        // Verify this expected result; fail the test if it is not satisfied.
        assert(message.operation_id < seen.size());
        // Advance this index/counter for the next item.
        ++seen[message.operation_id];
    }
    // Call pthread_join with the arguments shown here.
    pthread_join(first, nullptr);
    // Call pthread_join with the arguments shown here.
    pthread_join(second, nullptr);
    // Visit the specified items/indexes in order.
    for (const auto count : seen) assert(count == 2);
    // Declare waiter for this operation.
    pthread_t waiter;
    // Verify this expected result; fail the test if it is not satisfied.
    assert(pthread_create(&waiter, nullptr, wait_for_close, &queue) == 0);
    // Call queue.close with the arguments shown here.
    queue.close();
    // Call pthread_join with the arguments shown here.
    pthread_join(waiter, nullptr);
}

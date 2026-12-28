/**
 * CircularBuffer.h - Thread-safe PCM16 circular buffer shared by AudioDSP and FileIO.
 *
 * Connections:
 * SystemController creates two independent instances.
 * Recording: AudioDSP pushes samples; FileIO pops and writes them.
 * Playback: FileIO pushes samples; AudioDSP pops and plays them.
 * Each buffer owns its own pthread mutex, condition variable and read/write indexes.
 *
 * Functions and data:
 * - CircularBuffer(), ~CircularBuffer(): initialize and release buffer synchronization.
 * - begin_session(), stop_producing(), clear(): start, drain or reset a sample stream.
 * - push(): insert a block if sufficient free space is available and signal the consumer.
 * - pop(): wait for available samples or a timeout, then remove the requested amount.
 * - isFull(), isEmpty(), size(), available_capacity(), stopped(): read protected buffer state.
 */

// API references:
// POSIX threads: creation, joining, mutexes and condition variables:
// https://man7.org/linux/man-pages/man7/pthreads.7.html
// pthread mutex lock, try-lock and unlock:
// https://man7.org/linux/man-pages/man3/pthread_mutex_lock.3p.html
// Condition waits: mutex release/reacquisition and absolute timeouts:
// https://man7.org/linux/man-pages/man3/pthread_cond_timedwait.3p.html

// Prevent repeated inclusion of this header.
#pragma once

// Standard algorithms: min, max, copy and sort.
#include <algorithm>
// Int16_t for PCM16 audio samples.
#include <cstdint>
// Durations and monotonic deadlines.
#include <chrono>

// Size_t for sizes and array indexes.
#include <cstddef>
// ETIMEDOUT, returned when a condition wait reaches its deadline.
#include <cerrno>
// Diagnostics for synchronization errors.
#include <cstdio>
// exit() and EXIT_FAILURE for unrecoverable thread errors.
#include <cstdlib>
// strerror() to describe pthread error codes.
#include <cstring>
// POSIX mutex and condition-variable APIs.
#include <pthread.h>
// clock_gettime() and timespec for the monotonic deadline.
#include <time.h>

using namespace std;

// ================= SHARED AUDIO SAMPLE BUFFERS ================
// SystemController owns TWO separate instances of this same class:
// recording_buffer_: AudioDSP PUSHES processed PCM16 -> FileIO POPS for the WAV.
// playback_buffer_:  FileIO PUSHES WAV PCM16 -> AudioDSP POPS for headphones.
// Each instance has its OWN sample array, mutex, condition, indexes and flags.
// Control requests travel through mailboxes; this buffer carries audio samples.
class CircularBuffer {
    // Each recording or playback buffer has storage for 4096 samples.
    static constexpr size_t kCircularBufferSamples = 4096;

public:
    // Normal buffers use 4096 samples. Tests can select a smaller working capacity.
    // Connect the owned resources/references used by this class.
    explicit CircularBuffer(size_t capacity = kCircularBufferSamples) : capacity_(capacity) {
        if (capacity == 0 || capacity > kCircularBufferSamples) {
            std::fprintf(stderr, "Invalid circular buffer capacity\n");
            std::exit(EXIT_FAILURE);
        }
        // Initialize the queue mutex before starting workers.
        if (pthread_mutex_init(&mutex_, nullptr) != 0) {
            std::fputs("CircularBuffer: could not initialize mutex\n", stderr);
            std::exit(EXIT_FAILURE);
        }

        // Configure the condition to use the same monotonic clock as its deadline.
        pthread_condattr_t attributes;
        if (pthread_condattr_init(&attributes) != 0 ||
            pthread_condattr_setclock(&attributes, CLOCK_MONOTONIC) != 0 ||
            pthread_cond_init(&data_available_, &attributes) != 0) {
            std::fputs("CircularBuffer: could not initialize condition variable\n", stderr);
            std::exit(EXIT_FAILURE);
        }
        pthread_condattr_destroy(&attributes);
    }
    // Destroy this buffer's condition variable and mutex.
    ~CircularBuffer() {
        // Release this condition variable after its waiters have stopped.
        pthread_cond_destroy(&data_available_);
        // Destroy the mutex after its users have stopped.
        pthread_mutex_destroy(&mutex_);
    }
    // Prevent copying the owned resources.
    CircularBuffer(const CircularBuffer&) = delete;
    // Prevent copying the owned resources.
    CircularBuffer& operator=(const CircularBuffer&) = delete;

    // The gate and capacity check share the same mutex as the sample copy.
    // Copy a whole produced block under the buffer mutex, then signal sample availability.
    bool push(const int16_t* data, size_t length) {
        // Lock the sample buffer.
        if (pthread_mutex_lock(&mutex_) != 0) std::exit(EXIT_FAILURE);
        // Accept the whole block or none.
        if (!accepting_ || length > capacity_ - count_) {
            pthread_mutex_unlock(&mutex_);
            return false;
        }
        for (size_t i = 0; i < length; ++i) {
            // Copy the next produced sample into the circular array.
            data_[head_] = data[i];
            // Wrap back to array index 0 at the end.
            head_ = (head_ + 1) % capacity_;
        }
        // These newly stored samples are now available to the consumer.
        count_ += length;
        /* API: pthread_cond_signal
         * Documentation: https://man7.org/linux/man-pages/man7/pthreads.7.html
         * Wake one thread waiting on this condition variable. Change the protected condition under its mutex first. The signal itself does not store data.
         */
        // Wake one waiting thread.
        pthread_cond_signal(&data_available_);
        pthread_mutex_unlock(&mutex_);
        return true;
    }

    // Return the actual sample count, which may be smaller than a full block.
    size_t pop(int16_t* destination, size_t maximum_length,
               chrono::milliseconds timeout = chrono::milliseconds(10)) {
        // Lock the sample buffer.
        if (pthread_mutex_lock(&mutex_) != 0) std::exit(EXIT_FAILURE);
        // Compute one absolute deadline on the condition variable's clock.
        timespec deadline{};
        if (clock_gettime(CLOCK_MONOTONIC, &deadline) != 0) {
            std::perror("clock_gettime");
            std::exit(EXIT_FAILURE);
        }

        // A nonpositive timeout expires immediately.
        const auto milliseconds = timeout.count() > 0 ? timeout.count() : 0;
        deadline.tv_sec += milliseconds / 1000;
        deadline.tv_nsec += (milliseconds % 1000) * 1'000'000;
        if (deadline.tv_nsec >= 1'000'000'000) {
            ++deadline.tv_sec;
            deadline.tv_nsec -= 1'000'000'000;
        }
        // Waiting releases mutex_; it is locked again before the call returns.
        // Always recheck: a wake-up alone does not mean samples are available.
        while (count_ == 0 && !stopped_) {
            // The wait unlocks the mutex and takes it back before returning.
            const int wait_result = pthread_cond_timedwait(&data_available_, &mutex_, &deadline);
            if (wait_result == ETIMEDOUT) {
                break;
            }
            if (wait_result != 0) {
                std::fprintf(stderr, "pthread_cond_timedwait: %s\n", std::strerror(wait_result));
                std::exit(EXIT_FAILURE);
            }
        }
        // Take only what is present and fits the destination.
        const auto length = min(maximum_length, count_);
        for (size_t i = 0; i < length; ++i) {
            // Copy the oldest stored sample to the consumer.
            destination[i] = data_[tail_];
            // Advance/wrap the oldest-sample index.
            tail_ = (tail_ + 1) % capacity_;
        }
        // Those samples have been consumed; their array space is free.
        count_ -= length;
        // Unlock before the caller does disk or audio work.
        pthread_mutex_unlock(&mutex_);
        return length;
    }

    // STATUS QUERIES: take the lock to read a consistent buffer state.
    // Read whether every sample slot is occupied while holding the buffer mutex.
    bool isFull() const {
        // Lock the sample buffer.
        if (pthread_mutex_lock(&mutex_) != 0) std::exit(EXIT_FAILURE);
        const bool full = count_ == capacity_;
        pthread_mutex_unlock(&mutex_);
        return full;
    }

    // Read whether no unread samples remain while holding the buffer mutex.
    bool isEmpty() const {
        // Lock the sample buffer.
        if (pthread_mutex_lock(&mutex_) != 0) std::exit(EXIT_FAILURE);
        const bool empty = count_ == 0;
        pthread_mutex_unlock(&mutex_);
        return empty;
    }

    // SESSION START: reopen an empty buffer for a new recording/playback stream.
    // Open an empty audio buffer for the next recording or playback stream.
    bool begin_session() {
        // Lock the sample buffer.
        if (pthread_mutex_lock(&mutex_) != 0) std::exit(EXIT_FAILURE);
        // Finish/discard the old session before opening a new one.
        if (count_ != 0) {
            pthread_mutex_unlock(&mutex_);
            return false;
        }

        head_ = 0;

        tail_ = 0;

        accepting_ = true;

        stopped_ = false;
        pthread_mutex_unlock(&mutex_);
        return true;
    }

    // STOP/EOF: close the producer gate but keep already accepted samples.
    // The consumer can still pop those samples until the buffer becomes empty.
    // Close the producer gate under the buffer mutex while retaining queued samples.
    void stop_producing() {
        // Lock the sample buffer.
        if (pthread_mutex_lock(&mutex_) != 0) std::exit(EXIT_FAILURE);

        accepting_ = false;

        stopped_ = true;
        /* API: pthread_cond_broadcast
         * Documentation: https://man7.org/linux/man-pages/man7/pthreads.7.html
         * Wake all waiters so each can recheck the protected stop/data condition.
         */
        // Wake all threads waiting on the condition.
        pthread_cond_broadcast(&data_available_);
        pthread_mutex_unlock(&mutex_);
    }

    // Discard remaining samples and close the gate (unlike draining after STOP).
    // Discard waiting channel data and reset its state under its owner's rules.
    void clear() {
        // Lock the sample buffer.
        if (pthread_mutex_lock(&mutex_) != 0) std::exit(EXIT_FAILURE);

        head_ = 0;

        tail_ = 0;

        count_ = 0;

        accepting_ = false;

        stopped_ = true;
        // Wake all threads waiting on the condition.
        pthread_cond_broadcast(&data_available_);
        pthread_mutex_unlock(&mutex_);
    }

    // Read the current item/sample count.
    size_t size() const {
        // Lock the sample buffer.
        if (pthread_mutex_lock(&mutex_) != 0) std::exit(EXIT_FAILURE);
        const size_t count = count_;
        pthread_mutex_unlock(&mutex_);
        return count;
    }

    // Read the number of unused sample slots under the buffer mutex.
    size_t available_capacity() const {
        // Lock the sample buffer.
        if (pthread_mutex_lock(&mutex_) != 0) std::exit(EXIT_FAILURE);
        const size_t space = capacity_ - count_;
        pthread_mutex_unlock(&mutex_);
        return space;
    }

    // Read the closed producer gate under the buffer mutex.
    bool stopped() const {
        // Lock the sample buffer.
        if (pthread_mutex_lock(&mutex_) != 0) std::exit(EXIT_FAILURE);
        const bool stopped = stopped_;
        pthread_mutex_unlock(&mutex_);
        return stopped;
    }

private:
    // BUFFER STORAGE / INDEXES / GATE: every instance has an independent set.
    // Mutex protecting this object's shared state.
    mutable pthread_mutex_t mutex_;
    // Consumer sleeps here when this buffer is empty.
    pthread_cond_t data_available_{};
    // ACTUAL PCM16 SAMPLE STORAGE.
    int16_t data_[kCircularBufferSamples]{};
    // Application capacity: 4096 samples per instance.
    const size_t capacity_;
    // Producer writes the next sample at this index.
    size_t head_ = 0;
    // Consumer takes the oldest sample from this index.
    size_t tail_ = 0;
    // Accepted samples currently waiting in this buffer.
    size_t count_ = 0;
    // Producer gate; checked with count_ under mutex_.
    bool accepting_ = false;
    // Consumer may finish after remaining samples drain.
    bool stopped_ = true;
};

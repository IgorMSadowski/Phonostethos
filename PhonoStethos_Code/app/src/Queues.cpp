/**
 * Queues.cpp - Implements the three thread-safe queues declared in Queues.h.
 * CommandQueue wakes Main when a command or worker event arrives.
 * ControlReplyQueue preserves the order of control replies sent by Network.
 * DataQueue keeps only the latest waveform and FFT for the GUI.
 */
#include "phonostethos/Queues.h"
#include <cerrno> // ETIMEDOUT from pthread_cond_timedwait().
#include <iostream> // cerr for synchronization error messages.
#include <cstring> // strerror() for clock_gettime error details.
#include <cstdlib> // exit() and EXIT_FAILURE.
#include <time.h> // clock_gettime() and timespec.

// Pthreads APIs:
// https://man7.org/linux/man-pages/man3/pthread_mutex_lock.3p.html
// https://man7.org/linux/man-pages/man3/pthread_cond_timedwait.3p.html

// ==================== CommandQueue ====================

CommandQueue::CommandQueue() {
    // Prepare the mutex before starting any thread.
    if (pthread_mutex_init(&mutex_, nullptr) != 0) exit(EXIT_FAILURE);

    // Use CLOCK_MONOTONIC for the condition and its absolute timeout.
    pthread_condattr_t attributes;
    if (pthread_condattr_init(&attributes) != 0 ||
        pthread_condattr_setclock(&attributes, CLOCK_MONOTONIC) != 0 ||
        pthread_cond_init(&available_, &attributes) != 0) exit(EXIT_FAILURE);
    pthread_condattr_destroy(&attributes);
}

CommandQueue::~CommandQueue() {
    // All workers have stopped before these resources are destroyed.
    pthread_cond_destroy(&available_);
    pthread_mutex_destroy(&mutex_);
}

void CommandQueue::enqueue(CommandPacket command) {
    // Wrap a decoded GUI command in the internal MainMessage format.
    MainMessage message;
    message.kind = GUI_COMMAND;
    message.command = command;
    enqueue(message);
}

void CommandQueue::enqueue(MainMessage message) {
    // Multiple producers share this FIFO.
    if (pthread_mutex_lock(&mutex_) != 0) exit(EXIT_FAILURE);
    // Insert the new message at the back of the FIFO.
    queue_.push(message);
    pthread_mutex_unlock(&mutex_);
    // The data is already in the queue; wake Main if it is waiting.
    pthread_cond_signal(&available_);
}

bool CommandQueue::dequeue(MainMessage& message) {
    if (pthread_mutex_lock(&mutex_) != 0) exit(EXIT_FAILURE);

    // pthread_cond_timedwait needs an absolute deadline, not a duration.
    timespec deadline{};
    if (clock_gettime(CLOCK_MONOTONIC, &deadline) != 0) {
        pthread_mutex_unlock(&mutex_);
        cerr << "clock_gettime: " << strerror(errno) << '\n';
        exit(EXIT_FAILURE);
    }
    
    // 10 ms = 10 million nanoseconds.
    deadline.tv_nsec += 10000000L;
    // Normalize nanoseconds to the range 0..999999999.
    if (deadline.tv_nsec >= 1000000000L) {
        deadline.tv_sec++;
        deadline.tv_nsec -= 1000000000L;
    }

    // Waiting releases the mutex and takes it back before returning.
    // Recheck the queue after every wake-up, including a spurious wake-up.
    while (queue_.empty()) {
        int result = pthread_cond_timedwait(&available_, &mutex_, &deadline);
        if (result == ETIMEDOUT) {
            // A producer can insert a message just as the timeout expires.
            if (!queue_.empty()) break;
            pthread_mutex_unlock(&mutex_);
            return false;
        }
        if (result != 0) {
            pthread_mutex_unlock(&mutex_);
            cerr << "CommandQueue: condition wait failed\n";
            exit(EXIT_FAILURE);
        }
    }

    // Copy and remove the oldest message before releasing the mutex.
    message = queue_.front();
    queue_.pop();
    pthread_mutex_unlock(&mutex_);
    return true;
}

// ==================== ControlReplyQueue ====================

// Prepare the mutex before starting any thread.
ControlReplyQueue::ControlReplyQueue() {
    if (pthread_mutex_init(&mutex_, nullptr) != 0) exit(EXIT_FAILURE);
}

ControlReplyQueue::~ControlReplyQueue() {
    pthread_mutex_destroy(&mutex_);
}

void ControlReplyQueue::enqueue(vector<uint8_t> frame) {
    if (pthread_mutex_lock(&mutex_) != 0) exit(EXIT_FAILURE);
    // Copy the serialized reply into the FIFO.
    queue_.push(frame);
    pthread_mutex_unlock(&mutex_);
}

bool ControlReplyQueue::dequeue(vector<uint8_t>& frame) {
    if (pthread_mutex_lock(&mutex_) != 0) exit(EXIT_FAILURE);
    if (queue_.empty()) {
        pthread_mutex_unlock(&mutex_);
        return false;
    }
    // Copy the oldest reply and remove its queue entry.
    frame = queue_.front();
    queue_.pop();
    pthread_mutex_unlock(&mutex_);
    return true;
}

void ControlReplyQueue::clear() {
    if (pthread_mutex_lock(&mutex_) != 0) exit(EXIT_FAILURE);
    // A standard queue is cleared by removing each waiting item.
    while (!queue_.empty()) queue_.pop();
    pthread_mutex_unlock(&mutex_);
}

// ==================== DataQueue ====================

// Prepare the mutex before starting any thread.
DataQueue::DataQueue() {
    if (pthread_mutex_init(&mutex_, nullptr) != 0) exit(EXIT_FAILURE);
}

DataQueue::~DataQueue() {
    pthread_mutex_destroy(&mutex_);
}

bool DataQueue::enqueue(const DataPacket& packet) {
    // AudioDSP skips this update if Network currently owns the mutex.
    if (pthread_mutex_trylock(&mutex_) != 0) return false;
    if (!connected_) {
        pthread_mutex_unlock(&mutex_);
        return false;
    }
    // Replace any older waiting snapshot with the new one.
    packet_ = packet;
    has_packet_ = true;
    pthread_mutex_unlock(&mutex_);
    return true;
}

bool DataQueue::dequeue(DataPacket& packet) {
    if (pthread_mutex_trylock(&mutex_) != 0) return false;
    if (!has_packet_) {
        pthread_mutex_unlock(&mutex_);
        return false;
    }
    // Network receives its own copy and can send it after releasing the mutex.
    packet = packet_;
    has_packet_ = false;
    pthread_mutex_unlock(&mutex_);
    return true;
}

void DataQueue::set_connected(bool connected) {
    if (pthread_mutex_lock(&mutex_) != 0) exit(EXIT_FAILURE);
    connected_ = connected;
    // Remove old data when the GUI disconnects.
    if (!connected_) has_packet_ = false;
    pthread_mutex_unlock(&mutex_);
}

void DataQueue::clear() {
    if (pthread_mutex_lock(&mutex_) != 0) exit(EXIT_FAILURE);
    has_packet_ = false;
    pthread_mutex_unlock(&mutex_);
}

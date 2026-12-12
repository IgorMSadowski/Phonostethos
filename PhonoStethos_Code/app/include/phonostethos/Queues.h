/**
 * Queues.h defines the three communication channels shared by the workers.
 *
 * CommandQueue carries GUI commands and worker results to th_Main.
 * ControlReplyQueue carries serialized replies from Main to th_Network in FIFO order.
 * DataQueue carries the latest waveform and FFT snapshot from AudioDSP to Network.
 *
 * Each class protects its own storage with a pthread mutex. Main can wait on
 * CommandQueue's condition variable. Network checks the reply queue before
 * taking the latest visualization snapshot.
 */

// API DOCUMENTATION FOR THIS FILE:
// POSIX threads: creation, joining, mutexes and condition variables:
// https://man7.org/linux/man-pages/man7/pthreads.7.html
// pthread mutex lock, try-lock and unlock:
// https://man7.org/linux/man-pages/man3/pthread_mutex_lock.3p.html
// Condition waits: mutex release/reacquisition and absolute timeouts:
// https://man7.org/linux/man-pages/man3/pthread_cond_timedwait.3p.html
// These links document external library/OS APIs; project class methods are
// implemented in the corresponding project headers and source files.


// Compile these declarations once per translation unit, even if included repeatedly.
#pragma once

// Include the RuntimeTypes class/types used here; defines shared audio constants, runtime options, telemetry and archive identities.
#include "phonostethos/RuntimeTypes.h"
// Include the protocol class/types used here; defines and validates the client/server binary protocol.
#include "phonostethos/protocol.h"

// Include typed durations and monotonic deadlines.
#include <chrono>

// Include FIFO containers used for queued messages or replies.
#include <deque>
// Include ETIMEDOUT, returned when a condition wait reaches its deadline.
#include <cerrno>
// Include diagnostics for synchronization errors.
#include <cstdio>
// Include exit() and EXIT_FAILURE for unrecoverable thread errors.
#include <cstdlib>
// Include strerror() to describe pthread error codes.
#include <cstring>
// Include POSIX mutex and condition-variable types and operations.
#include <pthread.h>
// Include clock_gettime() and timespec for the monotonic deadline.
#include <time.h>
// Include variable-size byte frames and archive entry lists.
#include <vector>
// Include std::move to transfer a message or frame into a queue.
#include <utility>

// Allow the names in this namespace without repeating its prefix.
using namespace std;

// Keep these declarations in the project namespace and avoid global name collisions.
namespace phono_app {
// ================= QUEUE: Network and workers -> Main ====================
// Message types and payloads stored in CommandQueue.
// Give the following named choices distinct typed values.
enum class MessageKind : uint8_t {
    // Name this field, choice or argument: GUI COMMAND.
    GUI_COMMAND,
    // Name this field, choice or argument: WORKER RESULT.
    WORKER_RESULT,
    // Name this field, choice or argument: WORKER ERROR.
    WORKER_ERROR,
};

// Give the following named choices distinct typed values.
enum class WorkerResultCode : uint8_t {
    // Name this field, choice or argument: Network Started.
    NETWORK_STARTED,
    // Name this field, choice or argument: Network Failed.
    NETWORK_FAILED,
    // Name this field, choice or argument: Client Connected.
    CLIENT_CONNECTED,
    // Name this field, choice or argument: Client Disconnected.
    CLIENT_DISCONNECTED,
    // Name this field, choice or argument: Audio Ready.
    AUDIO_READY,
    // Name this field, choice or argument: File IOReady.
    FILEIO_READY,
    // Name this field, choice or argument: Storage Changed.
    STORAGE_CHANGED,
    // Name this field, choice or argument: Capture Suspended.
    CAPTURE_SUSPENDED,
    // Name this field, choice or argument: Capture Resumed.
    CAPTURE_RESUMED,
    // Name this field, choice or argument: Playback Started.
    PLAYBACK_STARTED,
    // Name this field, choice or argument: Playback Stopped.
    PLAYBACK_STOPPED,
    // Name this field, choice or argument: Recording Opened.
    OPEN_READY,
    // Name this field, choice or argument: Recording Closed.
    RECORD_CLOSED,
    // Name this field, choice or argument: Playback Ready.
    PLAYBACK_READY,
    // Name this field, choice or argument: Playback Finished.
    PLAYBACK_FINISHED,
    // Name this field, choice or argument: Playback Closed.
    PLAYBACK_CLOSED,
    // Name this field, choice or argument: Archive Ready.
    ARCHIVE_READY,
    // Name this field, choice or argument: Recording Deleted.
    RECORDING_DELETED,
    // Name this field, choice or argument: Storage Ejected.
    STORAGE_EJECTED,
};

// One queue item. kind says which fields Main should read:
// GUI_COMMAND -> command; WORKER_RESULT/WORKER_ERROR -> result/error/operation_id.
// operation_id lets Main match a delayed worker result to its pending request.
// Group the related fields in one plain data record.
struct MainMessage {
    // Selects command/result/error interpretation.
    MessageKind kind = MessageKind::GUI_COMMAND;
    // GUI command number and argument.
    phono::protocol::CommandPacket command{};
    // Matches a worker reply to Main's pending operation.
    uint32_t operation_id = 0;
    // Which worker event occurred.
    WorkerResultCode result_code = WorkerResultCode::AUDIO_READY;
    // Zero means no error; nonzero identifies the failure.
    uint8_t error_code = 0;
    // Worker-reported storage capabilities.
    uint8_t storage_flags = 0;
    // File identities returned by an archive request.
    vector<ArchiveIdentity> archive;
};

// ================= QUEUE: workers/Network -> Main =============
// Actual mechanism: std::deque<MainMessage> + pthread mutex + condition variable.
// Multiple producers enqueue at the BACK; Main alone dequeues from the FRONT.
// Network adds GUI commands and connection events; FileIO/AudioDSP add results.
// available_ wakes Main when an item arrives; queue_ stores the actual message.
// Main later calls processMessage() to decide whether it is a command or result.
// Declare CommandQueue and its related operations/state.
class CommandQueue {
// The class operations callable by other code.
public:
    // LIFETIME: initialize synchronization once, then release it after all users stop.
    // Connect the owned resources/references used by this class.
    CommandQueue() {
        // Initialize the mutex before sharing it with the other thread.
        if (pthread_mutex_init(&mutex_, nullptr) != 0) {
            std::fputs("CommandQueue: could not initialize mutex\n", stderr);
            std::exit(EXIT_FAILURE);
        }

        // Configure the condition to use the same monotonic clock as its deadline.
        pthread_condattr_t attributes;
        if (pthread_condattr_init(&attributes) != 0 ||
            pthread_condattr_setclock(&attributes, CLOCK_MONOTONIC) != 0 ||
            pthread_cond_init(&available_, &attributes) != 0) {
            std::fputs("CommandQueue: could not initialize condition variable\n", stderr);
            std::exit(EXIT_FAILURE);
        }
        pthread_condattr_destroy(&attributes);
    }
    ~CommandQueue() {
        // Release the condition after its users have stopped.
        pthread_cond_destroy(&available_);
        // Release the now-unused queue lock.
        pthread_mutex_destroy(&mutex_);
    }
    // Disallow copying this resource-owning object.
    CommandQueue(const CommandQueue&) = delete;
    // Disallow copying this resource-owning object.
    CommandQueue& operator=(const CommandQueue&) = delete;

    // SEND GUI COMMAND: wrap the decoded TCP command as a MainMessage first.
    // Store an item using this channel's locking and delivery policy.
    bool enqueue(phono::protocol::CommandPacket command) {
        // Create an internal queue item around the TCP command.
        MainMessage message;
        // Main must interpret the command fields.
        message.kind = MessageKind::GUI_COMMAND;
        // Copy the command number and its argument.
        message.command = command;
        // Use the common locked send path below.
        return enqueue(move(message));
    }

    // SEND RESULT/COMMAND: keep the locked part short; Main handles it later.
    // Store an item using this channel's locking and delivery policy.
    bool enqueue(MainMessage message) {
        // Protect the closed flag and the FIFO during insertion.
        if (pthread_mutex_lock(&mutex_) != 0) std::exit(EXIT_FAILURE);
        if (closed_) {
            pthread_mutex_unlock(&mutex_);
            return false;
        }

        // Release the lock even if the deque cannot allocate space.
        try {
            queue_.push_back(move(message));
        } catch (...) {
            pthread_mutex_unlock(&mutex_);
            throw;
        }
        pthread_mutex_unlock(&mutex_);
        /* API: pthread_cond_signal
         * Documentation: https://man7.org/linux/man-pages/man7/pthreads.7.html
         * Wake one thread waiting on this condition variable. Change the protected condition under its mutex first. The signal itself does not store data.
         */
        // Wake one waiter; the protected record or sample buffer stores the actual data.
        pthread_cond_signal(&available_);
        // Report success, readiness or an available result to the caller.
        return true;
    }

    // RECEIVE IN MAIN: wait up to timeout if empty, then take the oldest item.
    // Release the queue mutex before Main executes the message handler.
    bool dequeue(MainMessage& message, chrono::milliseconds timeout = chrono::milliseconds(10)) {
        // Lock the queue before accessing its shared state.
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
        // Sleep only while there is no item and no close request.
        while (!closed_ && queue_.empty()) {
            // The wait unlocks the mutex and takes it back before returning.
            const int wait_result = pthread_cond_timedwait(&available_, &mutex_, &deadline);
            if (wait_result == ETIMEDOUT) {
                pthread_mutex_unlock(&mutex_);
                return false;
            }
            if (wait_result != 0) {
                std::fprintf(stderr, "pthread_cond_timedwait: %s\n", std::strerror(wait_result));
                std::exit(EXIT_FAILURE);
            }
        }
        // Closed and empty: there is no message to give Main.
        if (queue_.empty()) {
            pthread_mutex_unlock(&mutex_);
            return false;
        }
        // Give the oldest message to the caller.
        message = move(queue_.front());
        // Remove that queue item, exactly once.
        queue_.pop_front();
        pthread_mutex_unlock(&mutex_);
        // Report success, readiness or an available result to the caller.
        return true;
    }

    // SHUTDOWN / STATUS: wake Main so it can finish when this channel closes.
    void close() {
        // Publish shutdown while holding the same queue mutex.
        if (pthread_mutex_lock(&mutex_) != 0) std::exit(EXIT_FAILURE);
        closed_ = true;
        pthread_mutex_unlock(&mutex_);
        /* API: pthread_cond_broadcast
         * Documentation: https://man7.org/linux/man-pages/man7/pthreads.7.html
         * Wake all waiters so each can recheck the protected stop/data condition.
         */
        // Wake all waiters so each can recheck its protected data/stop predicate.
        pthread_cond_broadcast(&available_);
    }

    // Wake all waiters so each can recheck its protected data/stop predicate.
    void notify_all() { pthread_cond_broadcast(&available_); }

    bool closed() const {
        // Lock the queue before accessing its shared state.
        if (pthread_mutex_lock(&mutex_) != 0) std::exit(EXIT_FAILURE);
        // Return closed_ to the caller.
        const bool closed = closed_;
        pthread_mutex_unlock(&mutex_);
        return closed;
    }

// Internal helpers and state used by this class.
private:
    // FIFO STORAGE AND SYNCHRONIZATION (all access goes through the methods above).
    // Guards queue_ and closed_.
    mutable pthread_mutex_t mutex_;
    // Lets Main sleep until work/close/deadline.
    pthread_cond_t available_{};
    // ACTUAL MESSAGE STORAGE, in FIFO order.
    deque<MainMessage> queue_;
    // Reject new messages and let waiting receivers finish.
    bool closed_ = false;
};

// ================= QUEUE: Main -> Network ====================
// ControlReplyQueue stores already serialized StatusPacket, State, CommandResult and
// archive frames in a std::deque. Each enqueue adds at the BACK; Network takes
// from the FRONT, preserving FIFO order. The mutex protects that container.
// Network polls it in send_next_frame(); this queue has no condition variable.
// The queue stores bytes; only Network sends those bytes through the TCP socket.
// Declare ControlReplyQueue and its related operations/state.
class ControlReplyQueue {
// The class operations callable by other code.
public:
    // Call ControlReplyQueue with the arguments shown here.
    ControlReplyQueue() = default;
    // Release this initialized mutex after its users have stopped.
    ~ControlReplyQueue() { pthread_mutex_destroy(&mutex_); }
    // Disallow copying this resource-owning object.
    ControlReplyQueue(const ControlReplyQueue&) = delete;
    // Disallow copying this resource-owning object.
    ControlReplyQueue& operator=(const ControlReplyQueue&) = delete;

    // Main adds at the back under mutex_.
    void enqueue(vector<uint8_t> frame) {
        // Lock the reply FIFO against simultaneous Network reads.
        if (pthread_mutex_lock(&mutex_) != 0) std::exit(EXIT_FAILURE);
        // QUEUE SEND (Main): add this serialized reply at the BACK of the FIFO.
        // Release the lock even if the deque cannot allocate space.
        try {
            queue_.push_back(move(frame));
        } catch (...) {
            pthread_mutex_unlock(&mutex_);
            throw;
        }
        pthread_mutex_unlock(&mutex_);
    }
    // Network takes the front; false if empty.
    bool dequeue(vector<uint8_t>& frame) {
        // Protect the empty check, front item and removal together.
        if (pthread_mutex_lock(&mutex_) != 0) std::exit(EXIT_FAILURE);
        // Test the condition queue_.empty().
        if (queue_.empty()) {
            pthread_mutex_unlock(&mutex_);
            // No waiting reply; Network may check DataQueue instead.
            return false;
        }
        // QUEUE TAKE (Network): take the oldest reply from the FRONT.
        // dequeue returns false when empty; its mutex uses an ordinary short lock.
        // Network now owns the oldest frame's byte vector.
        frame = move(queue_.front());
        // Remove that one queue entry so it cannot be sent twice.
        queue_.pop_front();
        // Release the mutex before Network performs the TCP send.
        pthread_mutex_unlock(&mutex_);
        return true;
    }
    // Remove waiting frames when the GUI connection changes.
    void clear() {
        // Clear atomically relative to senders/receivers.
        if (pthread_mutex_lock(&mutex_) != 0) std::exit(EXIT_FAILURE);
        // Drop waiting replies during a GUI connection change.
        queue_.clear();
        pthread_mutex_unlock(&mutex_);
    }

// Internal helpers and state used by this class.
private:
    // Main and Network must lock before access.
    pthread_mutex_t mutex_ = PTHREAD_MUTEX_INITIALIZER;
    // Actual FIFO storage: one byte vector per frame.
    deque<vector<uint8_t>> queue_;
};

// ================= QUEUE: AudioDSP -> Network =================
// DataQueue is the report's visualization channel, implemented as ONE latest slot.
// Storage: DataPacket packet_ + has_packet_ flag, protected by mutex_.
// AudioDSP may replace a waiting old snapshot so the GUI gets recent data.
// Both sides use trylock: if busy, they skip this attempt instead of waiting.
// This channel carries waveform/FFT display data, not recording/playback samples.
// Declare DataQueue and its related operations/state.
class DataQueue {
// The class operations callable by other code.
public:
    // Prepare protection for the one snapshot slot.
    DataQueue() = default;
    // Workers have stopped before destruction.
    ~DataQueue() { pthread_mutex_destroy(&mutex_); }
    // Disallow copying this resource-owning object.
    DataQueue(const DataQueue&) = delete;
    // Disallow copying this resource-owning object.
    DataQueue& operator=(const DataQueue&) = delete;

    // SEND FROM AudioDSP: copy the new snapshot; an older waiting one is replaced.
    // false means it was not stored (mutex busy or no connected GUI).
    // Store an item using this channel's locking and delivery policy.
    bool enqueue(const DataPacket& packet) {
        /* API: pthread_mutex_trylock
         * Documentation: https://man7.org/linux/man-pages/man3/pthread_mutex_lock.3p.html
         * Try once to take the mutex. A nonzero result means it was not acquired. Audio telemetry can be skipped instead of blocking audio.
         */
        // Busy: skip this attempt without waiting.
        if (pthread_mutex_trylock(&mutex_) != 0) return false;
        // Test the condition !connected_.
        if (!connected_) {
            /* API: pthread_mutex_unlock
             * Documentation: https://man7.org/linux/man-pages/man3/pthread_mutex_lock.3p.html
             * Release the mutex so another thread can use the shared object. The caller must own the mutex.
             */
            // Release the slot before returning to audio/network work.
            pthread_mutex_unlock(&mutex_);
            // Report failure or no available item to the caller.
            return false;
        }
        // Copy the new waveform/FFT, replacing an older waiting snapshot.
        packet_ = packet;
        // Mark packet as available.
        has_packet_ = true;
        // Release the slot before returning to audio/network work.
        pthread_mutex_unlock(&mutex_);
        // Report success, readiness or an available result to the caller.
        return true;
    }

    // TAKE IN Network: copy the waiting snapshot and mark the slot empty.
    // No condition wait: Network checks this channel during its normal loop.
    // Take an available item using this channel's receive policy.
    bool dequeue(DataPacket& packet) {
        // Busy: skip this attempt without waiting.
        if (pthread_mutex_trylock(&mutex_) != 0) return false;
        // Save whether Network found a waiting snapshot.
        bool available = has_packet_;
        // Test the condition available.
        if (available) {
            // Give Network its own copy to serialize/send after unlock.
            packet = packet_;
            // Mark packet as empty.
            has_packet_ = false;
        }
        // Release the slot before returning to audio/network work.
        pthread_mutex_unlock(&mutex_);
        // true = a copy was taken; false = the slot was empty.
        return available;
    }

    // CONNECTION STATE: Network enables/disables publication for its current client.
    // Enable visualization only for the current client and discard stale disconnected data.
    void set_connected(bool connected) {
        // Lock the snapshot slot before updating it.
        if (pthread_mutex_lock(&mutex_) != 0) std::exit(EXIT_FAILURE);
        // Network tells this channel whether it has a GUI client.
        connected_ = connected;
        // Discard the previous client's waiting display data.
        if (!connected_) has_packet_ = false;
        pthread_mutex_unlock(&mutex_);
    }

    // RESET: remove a pending display snapshot without touching audio samples.
    // Discard waiting channel data and reset its state under its owner's rules.
    void clear() {
        // Lock the snapshot slot before updating it.
        if (pthread_mutex_lock(&mutex_) != 0) std::exit(EXIT_FAILURE);
        // Mark packet as empty.
        has_packet_ = false;
        pthread_mutex_unlock(&mutex_);
    }


// Internal helpers and state used by this class.
private:
    // SINGLE-SLOT STORAGE AND ITS STATE (protected by the same mutex).
    // Protect the waiting packet, occupied flag and connection state.
    pthread_mutex_t mutex_ = PTHREAD_MUTEX_INITIALIZER;
    // ACTUAL SNAPSHOT STORAGE: waveform + spectrum.
    DataPacket packet_{};
    // true = Network has a waiting snapshot to take.
    bool has_packet_ = false;
    // Publish visualization only while Network has a GUI client.
    bool connected_ = false;
};
}

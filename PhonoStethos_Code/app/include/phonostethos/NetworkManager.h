/**
 * NetworkManager.h - TCP server worker: receives GUI commands and sends responses and telemetry.
 *
 * Connections:
 * NetworkManager.cpp implements the declared functions.
 * Network receives commands from Flutter and sends them to Main through CommandQueue.
 * Main queues serialized control replies in ControlReplyQueue.
 * AudioDSP publishes its latest waveform and FFT through DataQueue.
 * protocol.h and protocol.cpp define and encode the bytes transmitted over TCP.
 *
 * Functions and data:
 * - startListening(), connected(): open the listener and report the client state.
 * - receiveCommand(): collect and decode a complete five-byte command.
 * - sendData(), sendStatus(), sendFileList(): encode data, status and archive messages.
 * - queue_control(): queue serialized replies for the Network thread.
 * - start(), stop(), run(): manage the Network worker and client connections.
 * - threadEntry(), set_network_thread_policy(): enter the worker and set CPU 3 / SCHED_OTHER.
 * - post_network_event(): notify Main of connection changes or errors.
 * - serve_client(), send_next_frame(): alternate outgoing frames and incoming commands.
 * - send_all(): send a complete frame while tracking partial writes.
 */

// API references:
// POSIX threads: creation, joining, mutexes and condition variables:
// https://man7.org/linux/man-pages/man7/pthreads.7.html
// pthread mutex lock, try-lock and unlock:
// https://man7.org/linux/man-pages/man3/pthread_mutex_lock.3p.html
// Linux scheduling policies and real-time priorities:
// https://man7.org/linux/man-pages/man7/sched.7.html

// Prevent repeated inclusion of this header.
#pragma once

// The shared message queues and their payload types.
#include "phonostethos/Queues.h"
// Defines shared audio constants, runtime options, telemetry and archive identities.
#include "phonostethos/RuntimeTypes.h"

// Atomic flags and counters shared between threads.
#include <atomic>
// POSIX mutex and condition-variable APIs.
#include <pthread.h>

// Variable-size byte frames and archive entry lists.
#include <vector>

using namespace std;

class NetworkManager {
public:
    // Connect the owned resources/references used by this class.
    NetworkManager(const Options& options, CommandQueue& messages, DataQueue& telemetry);
    // Stop the network worker.
    ~NetworkManager();

    // Create, bind and listen on the Raspberry Pi TCP server socket.
    bool startListening();
    // Retain partial TCP input until all five command bytes can be decoded.
    bool receiveCommand(phono::protocol::CommandPacket& command);
    // Serialize a waveform/FFT snapshot and send its complete frame.
    bool sendData(const DataPacket& packet);
    // Serialize capability flags and enqueue a control reply for Network.
    bool sendStatus(const phono::protocol::StatusPacket& status);
    // Serialize one archive page and enqueue it for Network.
    bool sendFileList(uint32_t cursor, const vector<phono::protocol::FileEntry>& entries);

    // Main queues control frames; only th_Network writes the socket.
    // Queue the serialized reply for Network.
    void queue_control(vector<uint8_t> frame);
    // Create the worker and keep its pthread handle.
    void start();
    // Stop the worker and join it before releasing resources.
    void stop();
    // Read whether Network currently has a GUI client.
    bool connected() const;

private:
    // Execute the worker loop.
    // Run the worker thread.
    void run();

    // Server configuration.
    const Options& options_;
    // SAME SHARED OBJECTS as SystemController::command_queue_ and data_queue_.
    // Network sends GUI commands/connection events -> Main.
    CommandQueue& messages_;
    // Network takes the latest AudioDSP visualization.
    DataQueue& telemetry_;
    // ACTUAL OUTGOING QUEUE OBJECT: Main calls queue_control() to fill it;
    // Network calls send_next_frame() to consume it before ordinary telemetry.
    // Serialized replies pending transmission to the GUI.
    ControlReplyQueue control_replies_;

    int server_fd_ = -1;

    int client_fd_ = -1;

    array<uint8_t, phono::protocol::kCommandBytes> command_bytes_{};
    // Track the transfer progress.
    size_t bytes_received_ = 0;

    bool client_alive_ = false;
    // Atomic flag used to stop the worker loop.
    atomic<bool> stop_requested_{false};
    // Whether a GUI client is connected.
    atomic<bool> connected_{false};
    // POSIX pthread handle created by start and later passed to pthread_join.
    pthread_t worker_{};
    // Track whether a pthread was actually created and must be joined.
    bool worker_started_ = false;
    // Alternate one outgoing frame with command reception for one connected GUI.
    // ==================== PRIVATE HELPERS ====================
    void serve_client(int socket_fd);
    // Request CPU 3 affinity and SCHED_OTHER priority 0 with nice 0.
    void set_network_thread_policy();
    // Retry partial TCP sends using an offset and a cumulative deadline.
    bool send_all(int socket_fd, const vector<uint8_t>& frame);
    // Send a MainMessage.
    void post_network_event(WorkerResultCode code, uint8_t error = 0);
    // Take a reply first, otherwise the latest telemetry.
    bool send_next_frame(int socket_fd);
    // Recover the worker object passed to pthread_create().
    static void* threadEntry(void* context);
};

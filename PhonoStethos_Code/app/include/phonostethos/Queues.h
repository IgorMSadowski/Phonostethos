/**
 * Queues.h - Messages and three synchronized communication channels.
 * Queues.cpp implements their methods using Pthreads.
 * CommandQueue: Network and AudioDSP -> Main (FIFO + condition variable).
 * ControlReplyQueue: Main -> Network (FIFO of serialized replies).
 * DataQueue: AudioDSP -> Network (latest waveform and FFT snapshot).
 */
#pragma once

#include "phonostethos/RuntimeTypes.h" // DataPacket and audio types.
#include "phonostethos/protocol.h" // CommandPacket and protocol types.
#include <queue> // FIFO storage for commands and replies.
#include <pthread.h> // Mutex and condition-variable types.
#include <vector> // Serialized replies containing bytes.

using namespace std;

// Identify which part of MainMessage must be interpreted.
enum MessageKind : uint8_t {
    GUI_COMMAND,
    WORKER_RESULT,
    WORKER_ERROR,
};

// Worker events reported to Main.
enum WorkerResultCode : uint8_t {
    NETWORK_STARTED,
    NETWORK_FAILED,
    CLIENT_CONNECTED,
    CLIENT_DISCONNECTED,
    AUDIO_READY,
};

struct MainMessage {
    // Select whether Main reads a GUI command or worker event.
    MessageKind kind = GUI_COMMAND;
    CommandPacket command{};
    WorkerResultCode result_code = AUDIO_READY;
    // Zero means success; otherwise this is a protocol error code.
    uint8_t error_code = 0;
};

// Network and AudioDSP enqueue; Main dequeues the oldest message.
class CommandQueue {
public:
    CommandQueue();
    ~CommandQueue();

    void enqueue(CommandPacket command);
    void enqueue(MainMessage message);
    // Wait for a message for up to 10 milliseconds.
    bool dequeue(MainMessage& message);

private:
    pthread_mutex_t mutex_;
    pthread_cond_t available_;
    queue<MainMessage> queue_;
};

// Main inserts state and command replies; Network takes the oldest.
class ControlReplyQueue {
public:
    ControlReplyQueue();
    ~ControlReplyQueue();

    void enqueue(vector<uint8_t> frame);
    bool dequeue(vector<uint8_t>& frame);
    // Discard pending replies when the connection changes.
    void clear();

private:
    pthread_mutex_t mutex_;
    queue<vector<uint8_t>> queue_;
};

// AudioDSP replaces the latest snapshot; Network takes it when available.
class DataQueue {
public:
    DataQueue();
    ~DataQueue();

    // Try once to acquire the mutex so audio does not wait for Network.
    bool enqueue(const DataPacket& packet);
    bool dequeue(DataPacket& packet);
    void set_connected(bool connected);
    void clear();

private:
    pthread_mutex_t mutex_;
    DataPacket packet_{};
    bool has_packet_ = false;
    bool connected_ = false;
};

/**
 * NetworkManager.h declares th_Network and owns its outgoing reply queue.
 *
 * CONNECTIONS: Queues.h defines the channels used by NetworkManager. Only Network performs TCP I/O. It sends Main commands through CommandQueue and takes control replies before the latest DataQueue snapshot.
 *
 * FUNCTIONS:
 * - NetworkManager(): connect the owned resources/references used by this class.
 * - startListening(): create, bind and listen on the Raspberry Pi TCP server socket.
 * - receiveCommand(): retain partial TCP input until all five command bytes can be decoded.
 * - sendData(): serialize a waveform/FFT snapshot and send its complete frame.
 * - sendStatus(): serialize capability flags and enqueue a control reply for Network.
 * - sendFileList(): serialize one archive page and enqueue it for Network.
 * - queue_control(): put a complete serialized reply into the Main-to-Network ControlReplyQueue.
 * - start(): create this worker pthread once and retain its handle for joining.
 * - stop(): request teardown and join workers before destroying their shared resources.
 * - connected(): read whether Network currently has a GUI client.
 * - run(): execute this class's thread loop in the order shown in its flowchart.
 * - serve_client(): alternate one outgoing frame with command reception for one connected GUI.
 * - set_network_thread_policy(): request CPU 3 affinity and SCHED_OTHER priority 0 with nice 0.
 * - send_all(): retry partial TCP sends using an offset and a cumulative deadline.
 * - post_network_event(): send a connection or network error event to Main through CommandQueue.
 * - send_next_frame(): take one control reply first, otherwise take the latest visualization snapshot.
 * - threadEntry(): recover the object pointer passed to pthread_create and call its worker loop.
 */

// API DOCUMENTATION FOR THIS FILE:
// POSIX threads: creation, joining, mutexes and condition variables:
// https://man7.org/linux/man-pages/man7/pthreads.7.html
// pthread mutex lock, try-lock and unlock:
// https://man7.org/linux/man-pages/man3/pthread_mutex_lock.3p.html
// Linux scheduling policies and real-time priorities:
// https://man7.org/linux/man-pages/man7/sched.7.html
// These links document external library/OS APIs; project class methods are
// implemented in the corresponding project headers and source files.


// Compile these declarations once per translation unit, even if included repeatedly.
#pragma once

// Include the shared message queues and their payload types.
#include "phonostethos/Queues.h"
// Include the RuntimeTypes class/types used here; defines shared audio constants, runtime options, telemetry and archive identities.
#include "phonostethos/RuntimeTypes.h"

// Include shared flags and counters that must be read/written atomically.
#include <atomic>
// Include POSIX mutex and condition-variable types and operations.
#include <pthread.h>

// Include variable-size byte frames and archive entry lists.
#include <vector>

// Allow the names in this namespace without repeating its prefix.
using namespace std;

// Keep these declarations in the project namespace and avoid global name collisions.
namespace phono_app {
// Declare NetworkManager and its related operations/state.
class NetworkManager {
// The class operations callable by other code.
public:
    // Connect the owned resources/references used by this class.
    NetworkManager(const Options& options, CommandQueue& messages, DataQueue& telemetry);
    ~NetworkManager();

    // REPORT 3.4.2: TCP operations followed by queued reply operations.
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
    // Put a complete serialized reply into the Main-to-Network ControlReplyQueue.
    void queue_control(vector<uint8_t> frame);
    // Create this worker pthread once and retain its handle for joining.
    void start();
    // Request teardown and join workers before destroying their shared resources.
    void stop();
    // Read whether Network currently has a GUI client.
    bool connected() const;

// Internal helpers and state used by this class.
private:
    // Worker loop follows the thread flowchart.
    // Execute this class's thread loop in the order shown in its flowchart.
    void run();

    // Declare options for this class instance.
    const Options& options_;
    // SAME SHARED OBJECTS as SystemController::command_queue_ and data_queue_.
    // Network sends GUI commands/connection events -> Main.
    CommandQueue& messages_;
    // Network takes the latest AudioDSP visualization.
    DataQueue& telemetry_;
    // ACTUAL OUTGOING QUEUE OBJECT: Main calls queue_control() to fill it;
    // Network calls send_next_frame() to consume it before ordinary telemetry.
    // Declare control replies for this class instance.
    ControlReplyQueue control_replies_;
    // Initialize server fd to -1.
    int server_fd_ = -1;
    // Initialize client fd to -1.
    int client_fd_ = -1;
    // Complete this expression or declaration.
    array<uint8_t, phono::protocol::kCommandBytes> command_bytes_{};
    // Initialize bytes received to 0.
    size_t bytes_received_ = 0;
    // Initialize client alive to false.
    bool client_alive_ = false;
    // Declare stop requested for this class instance.
    atomic<bool> stop_requested_{false};
    // Declare connected for this class instance.
    atomic<bool> connected_{false};
    // POSIX pthread handle created by start and later passed to pthread_join.
    pthread_t worker_{};
    // Track whether a pthread was actually created and must be joined.
    bool worker_started_ = false;
    // Alternate one outgoing frame with command reception for one connected GUI.
    // ==================== PRIVATE HELPER METHODS ====================
    void serve_client(int socket_fd);
    // Request CPU 3 affinity and SCHED_OTHER priority 0 with nice 0.
    void set_network_thread_policy();
    // Retry partial TCP sends using an offset and a cumulative deadline.
    bool send_all(int socket_fd, const vector<uint8_t>& frame);
    // Send a MainMessage.
    void post_network_event(WorkerResultCode code, uint8_t error = 0);
    // Take a reply first, otherwise the latest telemetry.
    bool send_next_frame(int socket_fd);
    // Recover the object pointer passed to pthread_create and call its worker loop.
    static void* threadEntry(void* context);

};
}

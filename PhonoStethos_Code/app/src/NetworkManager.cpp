/**
 * NetworkManager.cpp implements th_Network and sends frames from the queues in Queues.h.
 *
 * CONNECTIONS: NetworkManager.h declares both classes; NetworkManager.cpp implements them. Only Network performs TCP I/O. It sends Main commands through CommandQueue and takes control replies before the latest DataQueue snapshot.
 *
 * FUNCTIONS:
 * Main methods are listed first; private helpers are implemented at the end.
 * - NetworkManager(): connect the owned resources/references used by this class.
 * - ~NetworkManager(): release this object's resources after its users have stopped.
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
 * - threadEntry(): recover the object pointer passed to pthread_create and call its worker loop.
 * - set_network_thread_policy(): request CPU 3 affinity and SCHED_OTHER priority 0 with nice 0.
 * - post_network_event(): send a connection or network error event to Main through CommandQueue.
 * - send_next_frame(): take one control reply first, otherwise take the latest visualization snapshot.
 * - send_all(): retry partial TCP sends using an offset and a cumulative deadline.
 * - serve_client(): alternate one outgoing frame with command reception for one connected GUI.
 */

// API DOCUMENTATION FOR THIS FILE:
// POSIX threads: creation, joining, mutexes and condition variables:
// https://man7.org/linux/man-pages/man7/pthreads.7.html
// pthread mutex lock, try-lock and unlock:
// https://man7.org/linux/man-pages/man3/pthread_mutex_lock.3p.html
// Linux pthread CPU affinity:
// https://man7.org/linux/man-pages/man3/pthread_setaffinity_np.3.html
// Linux scheduling policies and real-time priorities:
// https://man7.org/linux/man-pages/man7/sched.7.html
// POSIX TCP socket API; follow the related bind/listen/accept/send/recv pages:
// https://man7.org/linux/man-pages/man2/socket.2.html
// POSIX descriptor open/flags; related read/write/close system calls:
// https://man7.org/linux/man-pages/man2/open.2.html
// These links document external library/OS APIs; project class methods are
// implemented in the corresponding project headers and source files.


// Include NetworkManager, which owns the TCP sockets and uses the queues in Queues.h.
#include "phonostethos/NetworkManager.h"

// Include the protocol class/types used here; defines and validates the client/server binary protocol.
#include "phonostethos/protocol.h"

// Include min/max, copying, sorting and other standard algorithms used in this file.
#include <algorithm>
// Include fixed-size sample and byte arrays whose capacity is known at compile time.
#include <array>
// Include IPv4 text/binary conversion and network byte order.
#include <arpa/inet.h>
// Include errno and named system-call error codes.
#include <cerrno>
// Include typed durations and monotonic deadlines.
#include <chrono>
// Include byte copying/comparison and readable system-error strings.
#include <cstring>
// Include exit() and EXIT_FAILURE for an unrecoverable lock error.
#include <cstdlib>
// Include console diagnostics and test results.
#include <iostream>
// Include IPv4 socket-address structures and TCP/IP constants.
#include <netinet/in.h>
// Include bounded descriptor-readiness checks for sockets and udev.
#include <poll.h>
// Include POSIX thread creation, mutexes and condition-variable APIs.
#include <pthread.h>
// Include CPU affinity masks and Linux scheduling policies/priorities.
#include <sched.h>
// Include Linux nice-value control, distinct from real-time scheduler priority.
#include <sys/resource.h>
// Include TCP socket creation, connection, sending, receiving and options.
#include <sys/socket.h>
// Include timeval values for socket call timeouts.
#include <sys/time.h>
// Include POSIX descriptor read/write/close and synchronization calls.
#include <unistd.h>

// Allow the names in this namespace without repeating its prefix.
using namespace std;

// Keep these declarations in the project namespace and avoid global name collisions.
namespace phono_app {

// Declare telemetry for this operation.
// ==================== OBJECT SETUP ====================

NetworkManager::NetworkManager(const Options& options, CommandQueue& messages, DataQueue& telemetry)
    : options_(options),
      // Call messages_ with the arguments shown here.
      messages_(messages),
      // Share the existing DataQueue and finish construction.
      telemetry_(telemetry) {}

// Stop the worker and release owned resources during destruction.
NetworkManager::~NetworkManager() { stop(); }

// Create, bind and listen on the Raspberry Pi TCP server socket.
// ==================== MAIN METHODS - REPORT ORDER ====================

bool NetworkManager::startListening() {
    /* API: ::socket
     * Documentation: https://man7.org/linux/man-pages/man2/socket.2.html
     * Create a TCP socket. AF_INET means IPv4, SOCK_STREAM means a reliable byte stream. Returns a descriptor or -1 with errno.
     */
    // Set server fd to ::socket(AF_INET, SOCK_STREAM, 0).
    server_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    // Test the condition server_fd_ < 0.
    if (server_fd_ < 0) {
        // Print the diagnostic or test result for the operator.
        cerr << "socket: " << strerror(errno) << '\n';
        // Call post_network_event with the arguments shown here.
        post_network_event(
            WorkerResultCode::NETWORK_FAILED,
            static_cast<uint8_t>(phono::protocol::Error::NetworkError));
        // Report failure or no available item to the caller.
        return false;
    }
    // Initialize reuse to 1.
    int reuse = 1;
    /* API: setsockopt
     * Documentation: https://man7.org/linux/man-pages/man2/setsockopt.2.html
     * Set the named socket option using a pointer and its exact byte size. Check the return; options here configure reuse and per-call send/receive timeouts.
     */
    // Call sizeof with the arguments shown here.
    (void)::setsockopt(server_fd_, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    // Declare address for this operation.
    sockaddr_in address{};
    // Set address.sin family to AF_INET.
    address.sin_family = AF_INET;
    // Set address.sin port to htons(options_.port).
    address.sin_port = htons(options_.port);
    /* API: inet_pton
     * Documentation: https://man7.org/linux/man-pages/man3/inet_pton.3.html
     * Convert the textual bind address into binary IPv4 form. AF_INET success returns 1; invalid text returns 0 and a call error returns -1.
     */
    // Test the condition ::inet_pton(AF_INET, options_.bind_address.c_str(), &address.sin_addr) !=.
    if (::inet_pton(AF_INET, options_.bind_address.c_str(), &address.sin_addr) != 1) {
        // Print the diagnostic or test result for the operator.
        cerr << "Invalid IPv4 bind address: " << options_.bind_address << '\n';
        /* API: ::close
         * Documentation: https://man7.org/linux/man-pages/man2/close.2.html
         * Release a descriptor after its owner has finished using it. Set the stored descriptor to -1 so it cannot be reused accidentally.
         */
        // Release this POSIX descriptor; the owner resets its stored descriptor to -1.
        ::close(server_fd_);
        // Set server fd to -1.
        server_fd_ = -1;
        // Call post_network_event with the arguments shown here.
        post_network_event(
            WorkerResultCode::NETWORK_FAILED,
            static_cast<uint8_t>(phono::protocol::Error::NetworkError));
        // Report failure or no available item to the caller.
        return false;
    }
    /* API: ::bind
     * Documentation: https://man7.org/linux/man-pages/man2/bind.2.html
     * Assign a local IP address and port to the listening socket. The IP must exist on the Pi. Returns 0 or -1 with errno.
     */
    // Test the condition ::bind(server_fd_, reinterpret_cast<sockaddr*>(&address),.
    // Call sizeof with the arguments shown here.
    if (::bind(server_fd_, reinterpret_cast<sockaddr*>(&address), sizeof(address)) < 0 ||
        /* API: ::listen
         * Documentation: https://man7.org/linux/man-pages/man2/listen.2.html
         * Mark the socket as a listener. The backlog limits waiting connections. Accept creates a separate client descriptor.
         */
        ::listen(server_fd_, 1) < 0) {
        // Print the diagnostic or test result for the operator.
        cerr << "Cannot listen on " << options_.bind_address << ':'
                  << options_.port << ": " << strerror(errno) << '\n';
        // Release this POSIX descriptor; the owner resets its stored descriptor to -1.
        ::close(server_fd_);
        // Set server fd to -1.
        server_fd_ = -1;
        // Call post_network_event with the arguments shown here.
        post_network_event(
            WorkerResultCode::NETWORK_FAILED,
            static_cast<uint8_t>(phono::protocol::Error::NetworkError));
        // Report failure or no available item to the caller.
        return false;
    }
    // Report success, readiness or an available result to the caller.
    return true;
}

// TCP has no message boundaries. Keep partial command bytes until all five arrive.
// Retain partial TCP input until all five command bytes can be decoded.
bool NetworkManager::receiveCommand(phono::protocol::CommandPacket& command) {
    /* API: ::recv
     * Documentation: https://man7.org/linux/man-pages/man2/recv.2.html
     * Receive TCP bytes into the remaining command-buffer space. Positive is the number received, zero means peer closure, -1 requires checking errno. TCP may split a five-byte command.
     */
    // Initialize count to ::recv(client_fd_, command_bytes_.data() + bytes_received_.
    // Call command_bytes_.size with the arguments shown here.
    const auto count = ::recv(client_fd_, command_bytes_.data() + bytes_received_,
                              command_bytes_.size() - bytes_received_, 0);
    // Test the condition count < 0.
    if (count < 0) {
        // Test the condition errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK. If true, set client alive to false.
        if (errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK) client_alive_ = false;
        // Report failure or no available item to the caller.
        return false;
    }
    // Test the condition count == 0.
    if (count == 0) { client_alive_ = false; return false; }
    // Update bytes received using += static_cast<size_t>(count).
    bytes_received_ += static_cast<size_t>(count);
    // Test the condition bytes_received_ != command_bytes_.size().
    if (bytes_received_ != command_bytes_.size()) {
        // Report failure or no available item to the caller.
        return false;
    }
    // Set bytes received to 0.
    bytes_received_ = 0;
    // Test the condition !phono::protocol::decode_command(command_bytes_.data(), command_bytes_.size(), command).
    if (!phono::protocol::decode_command(command_bytes_.data(), command_bytes_.size(), command)) {
        // Set client alive to false.
        client_alive_ = false;
        // Report failure or no available item to the caller.
        return false;
    }
    // Report success, readiness or an available result to the caller.
    return true;
}

// Serialize a waveform/FFT snapshot and send its complete frame.
bool NetworkManager::sendData(const DataPacket& packet) {
    // Return send_all(client_fd_, phono::protocol::make_data_packet(packet.waveform, packet.fft_magnitudes)) to the caller.
    return send_all(client_fd_, phono::protocol::make_data_packet(packet.waveform, packet.fft_magnitudes));
}

// Main may call this method: queue the frame rather than writing from Main.
// Serialize capability flags and enqueue a control reply for Network.
bool NetworkManager::sendStatus(const phono::protocol::StatusPacket& status) {
    // Put a complete serialized reply into the Main-to-Network ControlReplyQueue.
    queue_control(phono::protocol::make_status_packet(status));
    // Report success, readiness or an available result to the caller.
    return true;
}

// Declare entries for this operation.
bool NetworkManager::sendFileList(uint32_t cursor, const vector<phono::protocol::FileEntry>& entries) {
    // Put a complete serialized reply into the Main-to-Network ControlReplyQueue.
    queue_control(phono::protocol::make_file_list_packet(cursor, entries));
    // Report success, readiness or an available result to the caller.
    return true;
}

// CONTROL: Main -> ControlReplyQueue -> Network TCP send. This preserves reply order.
// Put a complete serialized reply into the Main-to-Network ControlReplyQueue.
void NetworkManager::queue_control(vector<uint8_t> frame) {
    // Send this record through the named protected queue; the receiver handles it later.
    control_replies_.enqueue(move(frame));
}

// Create this worker pthread once and retain its handle for joining.
void NetworkManager::start() {
    // Test the condition worker_started_.
    if (worker_started_) {
        return;
    }
    // Update the shared stop requested value atomically.
    stop_requested_.store(false);
    /* API: pthread_create
     * Documentation: https://man7.org/linux/man-pages/man7/pthreads.7.html
     * Start a POSIX worker. Pass its pthread_t address, attributes (NULL for defaults), entry callback and context pointer. Returns 0 or an error number.
     */
    // Initialize result to pthread_create(&worker_, nullptr, &NetworkManager::threadEntry, this).
    const int result = pthread_create(&worker_, nullptr, &NetworkManager::threadEntry, this);
    // Test the condition result != 0.
    if (result != 0) {
        // Print the diagnostic or test result for the operator.
        cerr << "Cannot start Network thread: " << strerror(result) << '\n';
        // Call post_network_event with the arguments shown here.
        post_network_event(WorkerResultCode::NETWORK_FAILED,
            static_cast<uint8_t>(phono::protocol::Error::NetworkError));
        return;
    }
    // Set worker started to true.
    worker_started_ = true;
}

// Request teardown and join workers before destroying their shared resources.
void NetworkManager::stop() {
    // Update the shared stop requested value atomically.
    stop_requested_.store(true);
    // Test the condition worker_started_.
    if (worker_started_) {
        /* API: pthread_join
         * Documentation: https://man7.org/linux/man-pages/man7/pthreads.7.html
         * Wait for this worker to return before releasing the objects it uses. Pass the pthread handle and NULL when its return value is unused.
         */
        // Call pthread_join with the arguments shown here.
        pthread_join(worker_, nullptr);
        // Set worker started to false.
        worker_started_ = false;
    }
}

// Read whether the Network worker currently has a GUI client.
bool NetworkManager::connected() const { return connected_.load(); }

// ==================== THREAD FLOW ====================

// This pthread is the sole owner of server_fd_ and client_fd_.
// FLOWCHART: th_Network part 1 -> listen/accept -> serve_client (parts 2-3).
// Execute this class's thread loop in the order shown in its flowchart.
void NetworkManager::run() {
    // Request CPU 3 affinity and SCHED_OTHER priority 0 with nice 0.
    set_network_thread_policy();
    // Test the condition !startListening().
    if (!startListening()) {
        return;
    }
    // Send a connection or network error event to Main through CommandQueue.
    post_network_event(WorkerResultCode::NETWORK_STARTED);
    // Print the diagnostic or test result for the operator.
    cout << "PhonoStethos server listening on " << options_.bind_address << ':'
              << options_.port << '\n';

    // Repeat this block while its condition remains true; recheck shared state on each pass.
    while (!stop_requested_.load() && running.load()) {
        // Declare listener for this operation.
        pollfd listener{server_fd_, POLLIN, 0};
        // Initialize ready to ::poll(&listener, 1, 10).
        const auto ready = ::poll(&listener, 1, 10);
        // Test the condition ready < 0.
        if (ready < 0) {
            // Test the condition errno == EINTR. If true, skip the rest of this pass and check the next loop iteration.
            if (errno == EINTR) continue;
            // Print the diagnostic or test result for the operator.
            cerr << "Listener poll: " << strerror(errno) << '\n';
            // Leave the current loop or switch branch.
            break;
        }
        // Test the condition ready == 0 || !(listener.revents & POLLIN). If true, skip the rest of this pass and check the next loop iteration.
        if (ready == 0 || !(listener.revents & POLLIN)) continue;
        // Declare peer for this operation.
        sockaddr_in peer{};
        // Initialize peer size to sizeof(peer).
        socklen_t peer_size = sizeof(peer);
        client_fd_ =
            /* API: ::accept
             * Documentation: https://man7.org/linux/man-pages/man2/accept.2.html
             * Accept a waiting GUI connection. Returns a new descriptor. Keep the listening descriptor for later reconnects.
             */
            ::accept(server_fd_, reinterpret_cast<sockaddr*>(&peer), &peer_size);
        // Test the condition client_fd_ < 0.
        if (client_fd_ < 0) {
            // Test the condition errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK.
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
                // Skip the rest of this pass and check the next loop iteration.
                continue;
            }
            // Print the diagnostic or test result for the operator.
            cerr << "accept: " << strerror(errno) << '\n';
            // Skip the rest of this pass and check the next loop iteration.
            continue;
        }
        // Discard the previous contents/state of this object.
        control_replies_.clear();
        // Discard the previous contents/state of this object.
        telemetry_.clear();
        // Update the shared connected value atomically.
        connected_.store(true);
        // Call telemetry_.set_connected with the arguments shown here.
        telemetry_.set_connected(true);
        // Send a connection or network error event to Main through CommandQueue.
        post_network_event(WorkerResultCode::CLIENT_CONNECTED);
        // Alternate one outgoing frame with command reception for one connected GUI.
        serve_client(client_fd_);
        // Release this POSIX descriptor; the owner resets its stored descriptor to -1.
        ::close(client_fd_);
        // Set client fd to -1.
        client_fd_ = -1;
        // Update the shared connected value atomically.
        connected_.store(false);
        // Call telemetry_.set_connected with the arguments shown here.
        telemetry_.set_connected(false);
        // Discard the previous contents/state of this object.
        control_replies_.clear();
        // Send a connection or network error event to Main through CommandQueue.
        post_network_event(WorkerResultCode::CLIENT_DISCONNECTED);
    }
    // Release this POSIX descriptor; the owner resets its stored descriptor to -1.
    ::close(server_fd_);
    // Set server fd to -1.
    server_fd_ = -1;
}

// ==================== PRIVATE HELPERS ====================

// pthread_create expects a C-style callback; recover this NetworkManager from void*.
// Recover the object pointer passed to pthread_create and call its worker loop.
void* NetworkManager::threadEntry(void* context) {
    static_cast<NetworkManager*>(context)->run();
    // Return nullptr to the caller.
    return nullptr;
}

// Request CPU 3 affinity and SCHED_OTHER priority 0 with nice 0.
void NetworkManager::set_network_thread_policy() {
    // Main and Network are peers: SCHED_OTHER priority 0, nice 0.
    // Declare normal priority for this operation.
    sched_param normal_priority{};
    /* API: pthread_setschedparam
     * Documentation: https://man7.org/linux/man-pages/man7/pthreads.7.html
     * Request the scheduling policy and sched_priority stored in sched_param. FIFO 80 is AudioDSP and FIFO 50 is FileIO. SCHED_OTHER requires priority 0.
     */
    /* API: pthread_self
     * Documentation: https://man7.org/linux/man-pages/man7/pthreads.7.html
     * Return the calling pthread handle, used when setting this worker's affinity or scheduling policy.
     */
    // Initialize policy error to pthread_setschedparam(pthread_self(), SCHED_OTHER, &normal_priority).
    const int policy_error = pthread_setschedparam(pthread_self(), SCHED_OTHER, &normal_priority);
    // Test the condition policy_error != 0. If true, print the diagnostic or test result for the operator.
    if (policy_error != 0) cerr << "Cannot set normal scheduling: " << strerror(policy_error) << '\n';
    /* API: setpriority
     * Documentation: https://man7.org/linux/man-pages/man2/setpriority.2.html
     * Set the calling Linux thread's nice value with PRIO_PROCESS and ID 0. Nice 0 is normal SCHED_OTHER weight; it is distinct from FIFO priority 50/80. Returns 0 or -1 with errno.
     */
    // Test the condition setpriority(PRIO_PROCESS, 0, 0) != 0. If true, print the diagnostic or test result for the operator.
    if (setpriority(PRIO_PROCESS, 0, 0) != 0) cerr << "Cannot set nice 0: " << strerror(errno) << '\n';

    // Declare cpus for this operation.
    cpu_set_t cpus;
    // Call CPU_ZERO with the arguments shown here.
    CPU_ZERO(&cpus);
    // Call CPU_SET with the arguments shown here.
    CPU_SET(3, &cpus);
    const int result =
        /* API: pthread_setaffinity_np
         * Documentation: https://man7.org/linux/man-pages/man3/pthread_setaffinity_np.3.html
         * Ask Linux to run this pthread on the CPUs in cpu_set_t. pthread_self identifies the current worker. Check the returned error number.
         */
        // Call pthread_setaffinity_np with the arguments shown here.
        pthread_setaffinity_np(pthread_self(), sizeof(cpus), &cpus);
    // Test the condition result != 0.
    if (result != 0) {
        // Print the diagnostic or test result for the operator.
        cerr << "Network thread CPU affinity not set: " << strerror(result)
                  << '\n';
    }

}

// Send a connection or network error event to Main through CommandQueue.
void NetworkManager::post_network_event(WorkerResultCode code, uint8_t error) {
    // Declare message for this operation.
    MainMessage message;
    // Set message.kind to MessageKind::WORKER_RESULT.
    message.kind = MessageKind::WORKER_RESULT;
    // Test the condition error != 0.
    if (error != 0) {
        // Set message.kind to MessageKind::WORKER_ERROR.
        message.kind = MessageKind::WORKER_ERROR;
    }
    // Set message.result code to code.
    message.result_code = code;
    // Set message.error code to error.
    message.error_code = error;
    // QUEUE SEND: connection/startup events also go to Main's CommandQueue.
    // Send this record through the named protected queue; the receiver handles it later.
    messages_.enqueue(move(message));
}

// FLOWCHART: select ControlReplyQueue first, otherwise the latest DataQueue frame.
// Complete this frame before receiving the next command or selecting another frame.
// Take one control reply first, otherwise take the latest visualization snapshot.
bool NetworkManager::send_next_frame(int socket_fd) {
    // Declare control for this operation.
    vector<uint8_t> control;
    // QUEUE RECEIVE: take a reliable control reply before ordinary telemetry.
    // Test the condition control_replies_.dequeue(control).
    if (control_replies_.dequeue(control)) {
        // Return send_all(socket_fd, control) to the caller.
        return send_all(socket_fd, control);
    // Follow the alternative path when the previous condition is false.
    } else {
        // Declare packet for this operation.
        DataPacket packet;
        // telemetry_ aliases SystemController::data_queue_: one latest snapshot.
        // Test the condition telemetry_.dequeue(packet).
        if (telemetry_.dequeue(packet)) {
            // Catch failures from the operations in this block.
            try {
                // Return sendData(packet) to the caller.
                return sendData(packet);
            // Handle the stated exception instead of continuing with an invalid result.
            } catch (const exception& error) {
                // Print the diagnostic or test result for the operator.
                cerr << "Cannot serialize telemetry: " << error.what() << '\n';
                // Call post_network_event with the arguments shown here.
                post_network_event(
                    WorkerResultCode::NETWORK_FAILED,
                    static_cast<uint8_t>(phono::protocol::Error::ProtocolError));
                // Report failure or no available item to the caller.
                return false;
            }
        }
    }
    // Nothing waiting to send is also a normal iteration.
    return true;
}

// A TCP write can be partial: finish this frame before another frame is sent.
// Declare frame for this operation.
bool NetworkManager::send_all(int socket_fd, const vector<uint8_t>& frame) {
    // Retained across retries: never resend accepted bytes.
    size_t bytes_sent = 0;
    const auto deadline =
        chrono::steady_clock::now() + chrono::milliseconds(100);
    // Repeat this block while its condition remains true; recheck shared state on each pass.
    while (bytes_sent < frame.size() && !stop_requested_.load()) {
        // Test the condition chrono::steady_clock::now() >= deadline.
        if (chrono::steady_clock::now() >= deadline) {
            // Report failure or no available item to the caller.
            return false;
        }
        /* API: ::send
         * Documentation: https://man7.org/linux/man-pages/man2/send.2.html
         * Submit remaining frame bytes to TCP. A short positive result advances the offset. MSG_NOSIGNAL prevents a closed peer from raising SIGPIPE.
         */
        // Initialize count to ::send(socket_fd, frame.data() + bytes_sent.
        // Call frame.size with the arguments shown here.
        const auto count = ::send(socket_fd, frame.data() + bytes_sent,
                                  frame.size() - bytes_sent, MSG_NOSIGNAL);
        // Test the condition count < 0.
        if (count < 0) {
            // Test the condition errno == EINTR. If true, skip the rest of this pass and check the next loop iteration.
            if (errno == EINTR) continue;
            // Test the condition errno == EAGAIN || errno == EWOULDBLOCK.
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                // Initialize now to chrono::steady_clock::now().
                const auto now = chrono::steady_clock::now();
                // Test the condition now >= deadline.
                if (now >= deadline) {
                    // Report failure or no available item to the caller.
                    return false;
                }
                const auto remaining =
                    chrono::duration_cast<chrono::milliseconds>(deadline - now)
                        .count();
                // Declare writable for this operation.
                pollfd writable{socket_fd, POLLOUT, 0};
                /* API: ::poll
                 * Documentation: https://man7.org/linux/man-pages/man2/poll.2.html
                 * Wait for descriptor readiness for a bounded number of milliseconds. Positive means events, zero means timeout, -1 means error.
                 */
                // Initialize ready to ::poll(.
                const int ready = ::poll(&writable, 1, static_cast<int>(min<int64_t>(remaining, 10)));
                // Test the condition ready < 0 && errno != EINTR.
                if (ready < 0 && errno != EINTR) {
                    // Report failure or no available item to the caller.
                    return false;
                }
                // Test the condition ready > 0 &&.
                if (ready > 0 && (writable.revents & (POLLERR | POLLHUP | POLLNVAL))) {
                    // Report failure or no available item to the caller.
                    return false;
                }
                // Skip the rest of this pass and check the next loop iteration.
                continue;
            }
            // Report failure or no available item to the caller.
            return false;
        }
        // Test the condition count == 0.
        if (count == 0) {
            // Report failure or no available item to the caller.
            return false;
        }
        // Update bytes sent using += static_cast<size_t>(count).
        bytes_sent += static_cast<size_t>(count);
    }
    // Return bytes_sent == frame.size() to the caller.
    return bytes_sent == frame.size();
}

// One GUI client: send one control/telemetry frame, then check for incoming commands.
// Alternate one outgoing frame with command reception for one connected GUI.
void NetworkManager::serve_client(int socket_fd) {
    // Declare timeout for this operation.
    timeval timeout{};
    // Set timeout.tv usec to 10000.
    timeout.tv_usec = 10000;
    // Test the condition ::setsockopt(socket_fd, SOL_SOCKET, SO_RCVTIMEO, &timeout,.
    // Call sizeof with the arguments shown here.
    // Call sizeof with the arguments shown here.
    if (::setsockopt(socket_fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) != 0 ||
        ::setsockopt(socket_fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) != 0) {
        // Print the diagnostic or test result for the operator.
        cerr << "Cannot configure client socket timeouts: "
                  << strerror(errno) << '\n';
        return;
    }

    // Set bytes received to 0.
    bytes_received_ = 0;
    // Set client alive to true.
    client_alive_ = true;
    // Repeat this block while its condition remains true; recheck shared state on each pass.
    while (client_alive_ && !stop_requested_.load() && running.load()) {
        // Test the condition !send_next_frame(socket_fd).
        if (!send_next_frame(socket_fd)) {
            // Leave the current loop or switch branch.
            break;
        }

        // Declare event for this operation.
        pollfd event{socket_fd, POLLIN, 0};
        // Initialize ready to ::poll(&event, 1, 10).
        const auto ready = ::poll(&event, 1, 10);
        // Test the condition ready < 0.
        if (ready < 0) {
            // Test the condition errno == EINTR. If true, skip the rest of this pass and check the next loop iteration.
            if (errno == EINTR) continue;
            // Print the diagnostic or test result for the operator.
            cerr << "Client poll: " << strerror(errno) << '\n';
            // Leave the current loop or switch branch.
            break;
        }
        // Test the condition ready == 0. If true, skip the rest of this pass and check the next loop iteration.
        if (ready == 0) continue;
        // Test the condition event.revents & (POLLERR | POLLHUP | POLLNVAL). If true, leave the current loop or switch branch.
        if (event.revents & (POLLERR | POLLHUP | POLLNVAL)) break;
        // Test the condition !(event.revents & POLLIN). If true, skip the rest of this pass and check the next loop iteration.
        if (!(event.revents & POLLIN)) continue;

        // Declare command for this operation.
        phono::protocol::CommandPacket command;
        // QUEUE SEND: received TCP bytes have become a complete CommandPacket.
        // enqueue wraps it as MessageKind::GUI_COMMAND and signals Main's queue.
        // Test the condition receiveCommand(command). If true, send this record through the named protected queue; the receiver handles it later.
        if (receiveCommand(command)) messages_.enqueue(command);
    }
}

}

/**
 * NetworkManager.cpp - TCP server worker: receives GUI commands and sends responses and telemetry.
 *
 * Connections:
 * NetworkManager.h declares the interface.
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
// Linux pthread CPU affinity:
// https://man7.org/linux/man-pages/man3/pthread_setaffinity_np.3.html
// Linux scheduling policies and real-time priorities:
// https://man7.org/linux/man-pages/man7/sched.7.html
// POSIX TCP socket API; follow the related bind/listen/accept/send/recv pages:
// https://man7.org/linux/man-pages/man2/socket.2.html
// POSIX descriptor open/flags; related read/write/close system calls:
// https://man7.org/linux/man-pages/man2/open.2.html

// NetworkManager, which owns the TCP sockets and uses the queues in Queues.h.
#include "phonostethos/NetworkManager.h"

// Defines and validates the client/server binary protocol.
#include "phonostethos/protocol.h"

// Standard algorithms: min, max, copy and sort.
#include <algorithm>
// Fixed-size sample and byte arrays.
#include <array>
// IPv4 text/binary conversion and network byte order.
#include <arpa/inet.h>
// Errno and named system-call error codes.
#include <cerrno>
// Durations and monotonic deadlines.
#include <chrono>
// Byte copying/comparison and readable system-error strings.
#include <cstring>
// exit() and EXIT_FAILURE for an unrecoverable lock error.
#include <cstdlib>
// Console diagnostics.
#include <iostream>
// IPv4 socket-address structures and TCP/IP constants.
#include <netinet/in.h>
// Bounded descriptor-readiness checks for sockets and udev.
#include <poll.h>
// POSIX thread creation, mutexes and condition-variable APIs.
#include <pthread.h>
// CPU affinity masks and Linux scheduling policies/priorities.
#include <sched.h>
// Linux nice-value control, distinct from real-time scheduler priority.
#include <sys/resource.h>
// TCP socket creation, connection, sending, receiving and options.
#include <sys/socket.h>
// Timeval values for socket call timeouts.
#include <sys/time.h>
// POSIX descriptor read/write/close and synchronization calls.
#include <unistd.h>

using namespace std;

// ==================== CONSTRUCTOR AND DESTRUCTOR ====================
NetworkManager::NetworkManager(const Options& options, CommandQueue& messages, DataQueue& telemetry)
    : options_(options),
      // Keep the shared CommandQueue reference.
      messages_(messages),
      // Share the existing DataQueue and finish construction.
      telemetry_(telemetry) {}

// Stop the worker and release owned resources during destruction.
NetworkManager::~NetworkManager() { stop(); }

// Create, bind and listen on the Raspberry Pi TCP server socket.
// ==================== MAIN METHODS ====================
bool NetworkManager::startListening() {
    /* API: ::socket
     * Documentation: https://man7.org/linux/man-pages/man2/socket.2.html
     * Create a TCP socket. AF_INET means IPv4, SOCK_STREAM means a reliable byte stream. Returns a descriptor or -1 with errno.
     */

    server_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    // Check whether the listening socket opened successfully.
    if (server_fd_ < 0) {
        cerr << "socket: " << strerror(errno) << '\n';
        // Send the network event to Main through CommandQueue.
        post_network_event(
            WorkerResultCode::NETWORK_FAILED,
            static_cast<uint8_t>(phono::protocol::Error::NetworkError));
        return false;
    }

    int reuse = 1;
    /* API: setsockopt
     * Documentation: https://man7.org/linux/man-pages/man2/setsockopt.2.html
     * Set the named socket option using a pointer and its exact byte size. Check the return; options here configure reuse and per-call send/receive timeouts.
     */

    (void)::setsockopt(server_fd_, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

    sockaddr_in address{};

    address.sin_family = AF_INET;

    address.sin_port = htons(options_.port);
    /* API: inet_pton
     * Documentation: https://man7.org/linux/man-pages/man3/inet_pton.3.html
     * Convert the textual bind address into binary IPv4 form. AF_INET success returns 1; invalid text returns 0 and a call error returns -1.
     */

    if (::inet_pton(AF_INET, options_.bind_address.c_str(), &address.sin_addr) != 1) {
        cerr << "Invalid IPv4 bind address: " << options_.bind_address << '\n';
        /* API: ::close
         * Documentation: https://man7.org/linux/man-pages/man2/close.2.html
         * Release a descriptor after its owner has finished using it. Set the stored descriptor to -1 so it cannot be reused accidentally.
         */
        // Close the file descriptor.
        ::close(server_fd_);

        server_fd_ = -1;
        // Send the network event to Main through CommandQueue.
        post_network_event(
            WorkerResultCode::NETWORK_FAILED,
            static_cast<uint8_t>(phono::protocol::Error::NetworkError));
        return false;
    }
    /* API: ::bind
     * Documentation: https://man7.org/linux/man-pages/man2/bind.2.html
     * Assign a local IP address and port to the listening socket. The IP must exist on the Pi. Returns 0 or -1 with errno.
     */

    if (::bind(server_fd_, reinterpret_cast<sockaddr*>(&address), sizeof(address)) < 0 ||
        /* API: ::listen
         * Documentation: https://man7.org/linux/man-pages/man2/listen.2.html
         * Mark the socket as a listener. The backlog limits waiting connections. Accept creates a separate client descriptor.
         */
        ::listen(server_fd_, 1) < 0) {
        cerr << "Cannot listen on " << options_.bind_address << ':'
                  << options_.port << ": " << strerror(errno) << '\n';
        // Close the file descriptor.
        ::close(server_fd_);

        server_fd_ = -1;
        // Send the network event to Main through CommandQueue.
        post_network_event(
            WorkerResultCode::NETWORK_FAILED,
            static_cast<uint8_t>(phono::protocol::Error::NetworkError));
        return false;
    }
    return true;
}

// TCP has no message boundaries. Keep partial command bytes until all five arrive.
// Retain partial TCP input until all five command bytes can be decoded.
bool NetworkManager::receiveCommand(phono::protocol::CommandPacket& command) {
    /* API: ::recv
     * Documentation: https://man7.org/linux/man-pages/man2/recv.2.html
     * Receive TCP bytes into the remaining command-buffer space. Positive is the number received, zero means peer closure, -1 requires checking errno. TCP may split a five-byte command.
     */
    // Track the transfer progress.
    const auto count = ::recv(client_fd_, command_bytes_.data() + bytes_received_,
                              command_bytes_.size() - bytes_received_, 0);
    // Check for a transfer error.
    if (count < 0) {
        // Disconnect on fatal errors; interruption and timeout are retryable.
        if (errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK) client_alive_ = false;
        return false;
    }
    // A zero recv() result means the peer closed its connection.
    if (count == 0) { client_alive_ = false; return false; }
    // Advance the receive offset by the bytes actually received.
    bytes_received_ += static_cast<size_t>(count);
    // Keep receiving until the complete command is available.
    if (bytes_received_ != command_bytes_.size()) {
        return false;
    }
    // Update the number of command bytes received.
    bytes_received_ = 0;

    if (!phono::protocol::decode_command(command_bytes_.data(), command_bytes_.size(), command)) {
        client_alive_ = false;
        return false;
    }
    return true;
}

// Serialize a waveform/FFT snapshot and send its complete frame.
bool NetworkManager::sendData(const DataPacket& packet) {
    return send_all(client_fd_, phono::protocol::make_data_packet(packet.waveform, packet.fft_magnitudes));
}

// Main may call this method: queue the frame rather than writing from Main.
// Serialize capability flags and enqueue a control reply for Network.
bool NetworkManager::sendStatus(const phono::protocol::StatusPacket& status) {
    // Queue the serialized reply for Network.
    queue_control(phono::protocol::make_status_packet(status));
    return true;
}

// Encode an archive page and enqueue it for Network.
bool NetworkManager::sendFileList(uint32_t cursor, const vector<phono::protocol::FileEntry>& entries) {
    // Queue the serialized reply for Network.
    queue_control(phono::protocol::make_file_list_packet(cursor, entries));
    return true;
}

// CONTROL: Main -> ControlReplyQueue -> Network TCP send. This preserves reply order.
// Queue the serialized reply for Network.
void NetworkManager::queue_control(vector<uint8_t> frame) {
    // Enqueue the message for the receiving thread.
    control_replies_.enqueue(move(frame));
}

// Create the worker and keep its pthread handle.
void NetworkManager::start() {
    // Check whether the worker has been started.
    if (worker_started_) {
        return;
    }
    // Update the worker stop flag.
    stop_requested_.store(false);
    /* API: pthread_create
     * Documentation: https://man7.org/linux/man-pages/man7/pthreads.7.html
     * Start a POSIX worker. Pass its pthread_t address, attributes (NULL for defaults), entry callback and context pointer. Returns 0 or an error number.
     */
    // Store the API return code.
    const int result = pthread_create(&worker_, nullptr, &NetworkManager::threadEntry, this);
    if (result != 0) {
        cerr << "Cannot start Network thread: " << strerror(result) << '\n';
        // Send the network event to Main through CommandQueue.
        post_network_event(WorkerResultCode::NETWORK_FAILED,
            static_cast<uint8_t>(phono::protocol::Error::NetworkError));
        return;
    }

    worker_started_ = true;
}

// Stop the worker and join it before releasing resources.
void NetworkManager::stop() {
    // Update the worker stop flag.
    stop_requested_.store(true);
    // Check whether the worker has been started.
    if (worker_started_) {
        /* API: pthread_join
         * Documentation: https://man7.org/linux/man-pages/man7/pthreads.7.html
         * Wait for this worker to return before releasing the objects it uses. Pass the pthread handle and NULL when its return value is unused.
         */
        // Wait for the worker thread to terminate.
        pthread_join(worker_, nullptr);

        worker_started_ = false;
    }
}

// Read whether the Network worker currently has a GUI client.
bool NetworkManager::connected() const { return connected_.load(); }

// ==================== THREAD FLOW ====================

// This pthread is the sole owner of server_fd_ and client_fd_.
// Run the worker thread.
void NetworkManager::run() {
    // Request CPU 3 affinity and SCHED_OTHER priority 0 with nice 0.
    set_network_thread_policy();
    // Check whether the TCP listener could be started.
    if (!startListening()) {
        return;
    }
    // Report the network event to Main.
    post_network_event(WorkerResultCode::NETWORK_STARTED);
    cout << "PhonoStethos server listening on " << options_.bind_address << ':'
              << options_.port << '\n';

    while (!stop_requested_.load() && running.load()) {
        pollfd listener{server_fd_, POLLIN, 0};

        const auto ready = ::poll(&listener, 1, 10);
        // Check whether poll() failed.
        if (ready < 0) {
            // Retry after a signal interruption.
            if (errno == EINTR) continue;
            cerr << "Listener poll: " << strerror(errno) << '\n';
            break;
        }
        // Continue waiting until a client connection is ready.
        if (ready == 0 || !(listener.revents & POLLIN)) continue;

        sockaddr_in peer{};

        socklen_t peer_size = sizeof(peer);
        client_fd_ =
            /* API: ::accept
             * Documentation: https://man7.org/linux/man-pages/man2/accept.2.html
             * Accept a waiting GUI connection. Returns a new descriptor. Keep the listening descriptor for later reconnects.
             */
            ::accept(server_fd_, reinterpret_cast<sockaddr*>(&peer), &peer_size);
        // Check whether accept() returned a valid socket.
        if (client_fd_ < 0) {
            // Retry after an interruption or temporary socket unavailability.
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
                continue;
            }
            cerr << "accept: " << strerror(errno) << '\n';
            continue;
        }
        // Clear the previous contents.
        control_replies_.clear();
        // Clear the previous contents.
        telemetry_.clear();
        // Update the shared connected atomically.
        connected_.store(true);
        // Update whether the GUI is receiving telemetry.
        telemetry_.set_connected(true);
        // Report the network event to Main.
        post_network_event(WorkerResultCode::CLIENT_CONNECTED);
        // Alternate one outgoing frame with command reception for one connected GUI.
        serve_client(client_fd_);
        // Close the file descriptor.
        ::close(client_fd_);

        client_fd_ = -1;
        // Update the shared connected atomically.
        connected_.store(false);
        // Update whether the GUI is receiving telemetry.
        telemetry_.set_connected(false);
        // Clear the previous contents.
        control_replies_.clear();
        // Report the network event to Main.
        post_network_event(WorkerResultCode::CLIENT_DISCONNECTED);
    }
    // Close the file descriptor.
    ::close(server_fd_);

    server_fd_ = -1;
}

// ==================== PRIVATE HELPERS ====================

// pthread_create expects a C-style callback; recover this NetworkManager from void*.
// Recover the worker object passed to pthread_create().
void* NetworkManager::threadEntry(void* context) {
    static_cast<NetworkManager*>(context)->run();
    return nullptr;
}

// Request CPU 3 affinity and SCHED_OTHER priority 0 with nice 0.
void NetworkManager::set_network_thread_policy() {
    // Main and Network are peers: SCHED_OTHER priority 0, nice 0.
    sched_param normal_priority{};
    /* API: pthread_setschedparam
     * Documentation: https://man7.org/linux/man-pages/man7/pthreads.7.html
     * Request the scheduling policy and sched_priority stored in sched_param. FIFO 80 is AudioDSP and FIFO 50 is FileIO. SCHED_OTHER requires priority 0.
     */
    /* API: pthread_self
     * Documentation: https://man7.org/linux/man-pages/man7/pthreads.7.html
     * Return the calling pthread handle, used when setting this worker's affinity or scheduling policy.
     */

    const int policy_error = pthread_setschedparam(pthread_self(), SCHED_OTHER, &normal_priority);
    // Check whether the scheduling policy was applied.
    if (policy_error != 0) cerr << "Cannot set normal scheduling: " << strerror(policy_error) << '\n';
    /* API: setpriority
     * Documentation: https://man7.org/linux/man-pages/man2/setpriority.2.html
     * Set the calling Linux thread's nice value with PRIO_PROCESS and ID 0. Nice 0 is normal SCHED_OTHER weight; it is distinct from FIFO priority 50/80. Returns 0 or -1 with errno.
     */

    if (setpriority(PRIO_PROCESS, 0, 0) != 0) cerr << "Cannot set nice 0: " << strerror(errno) << '\n';

    cpu_set_t cpus;

    CPU_ZERO(&cpus);

    CPU_SET(3, &cpus);
    const int result =
        /* API: pthread_setaffinity_np
         * Documentation: https://man7.org/linux/man-pages/man3/pthread_setaffinity_np.3.html
         * Ask Linux to run this pthread on the CPUs in cpu_set_t. pthread_self identifies the current worker. Check the returned error number.
         */

        pthread_setaffinity_np(pthread_self(), sizeof(cpus), &cpus);
    if (result != 0) {
        cerr << "Network thread CPU affinity not set: " << strerror(result)
                  << '\n';
    }
}

// Report the network event to Main.
void NetworkManager::post_network_event(WorkerResultCode code, uint8_t error) {
    // Message to send through CommandQueue.
    MainMessage message;
    // Set the internal message type.
    message.kind = MessageKind::WORKER_RESULT;

    if (error != 0) {
        // Set the internal message type.
        message.kind = MessageKind::WORKER_ERROR;
    }
    // Identify the worker event or result.
    message.result_code = code;
    // Attach the worker error code.
    message.error_code = error;
    // QUEUE SEND: connection/startup events also go to Main's CommandQueue.
    // Enqueue the message for the receiving thread.
    messages_.enqueue(move(message));
}

// Complete this frame before receiving the next command or selecting another frame.
// Take one control reply first, otherwise take the latest visualization snapshot.
bool NetworkManager::send_next_frame(int socket_fd) {
    vector<uint8_t> control;
    // QUEUE RECEIVE: take a reliable control reply before ordinary telemetry.
    if (control_replies_.dequeue(control)) {
        return send_all(socket_fd, control);

    } else {
        DataPacket packet;
        // telemetry_ aliases SystemController::data_queue_: one latest snapshot.
        if (telemetry_.dequeue(packet)) {
            // Catch failures from the operations in this block.
            try {
                return sendData(packet);
            // Handle the stated exception instead of continuing with an invalid result.
            } catch (const exception& error) {
                cerr << "Cannot serialize telemetry: " << error.what() << '\n';
                // Send the network event to Main through CommandQueue.
                post_network_event(
                    WorkerResultCode::NETWORK_FAILED,
                    static_cast<uint8_t>(phono::protocol::Error::ProtocolError));
                return false;
            }
        }
    }
    // Nothing waiting to send is also a normal iteration.
    return true;
}

// A TCP write can be partial: finish this frame before another frame is sent.
bool NetworkManager::send_all(int socket_fd, const vector<uint8_t>& frame) {
    // Retained across retries: never resend accepted bytes.
    size_t bytes_sent = 0;
    const auto deadline =
        chrono::steady_clock::now() + chrono::milliseconds(100);
    while (bytes_sent < frame.size() && !stop_requested_.load()) {
        if (chrono::steady_clock::now() >= deadline) {
            return false;
        }
        /* API: ::send
         * Documentation: https://man7.org/linux/man-pages/man2/send.2.html
         * Submit remaining frame bytes to TCP. A short positive result advances the offset. MSG_NOSIGNAL prevents a closed peer from raising SIGPIPE.
         */
        // Track the transfer progress.
        const auto count = ::send(socket_fd, frame.data() + bytes_sent,
                                  frame.size() - bytes_sent, MSG_NOSIGNAL);
        // Check for a transfer error.
        if (count < 0) {
            // Retry after a signal interruption.
            if (errno == EINTR) continue;

            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                const auto now = chrono::steady_clock::now();

                if (now >= deadline) {
                    return false;
                }
                const auto remaining =
                    chrono::duration_cast<chrono::milliseconds>(deadline - now)
                        .count();

                pollfd writable{socket_fd, POLLOUT, 0};
                /* API: ::poll
                 * Documentation: https://man7.org/linux/man-pages/man2/poll.2.html
                 * Wait for descriptor readiness for a bounded number of milliseconds. Positive means events, zero means timeout, -1 means error.
                 */

                const int ready = ::poll(&writable, 1, static_cast<int>(min<int64_t>(remaining, 10)));

                if (ready < 0 && errno != EINTR) {
                    return false;
                }

                if (ready > 0 && (writable.revents & (POLLERR | POLLHUP | POLLNVAL))) {
                    return false;
                }
                continue;
            }
            return false;
        }
        // Check whether any data was transferred.
        if (count == 0) {
            return false;
        }
        // Advance the send offset by the bytes actually written.
        bytes_sent += static_cast<size_t>(count);
    }
    return bytes_sent == frame.size();
}

// One GUI client: send one control/telemetry frame, then check for incoming commands.
// Alternate one outgoing frame with command reception for one connected GUI.
void NetworkManager::serve_client(int socket_fd) {
    timeval timeout{};

    timeout.tv_usec = 10000;

    if (::setsockopt(socket_fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) != 0 ||
        ::setsockopt(socket_fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) != 0) {
        cerr << "Cannot configure client socket timeouts: "
                  << strerror(errno) << '\n';
        return;
    }

    // Update the number of command bytes received.
    bytes_received_ = 0;

    client_alive_ = true;
    while (client_alive_ && !stop_requested_.load() && running.load()) {
        if (!send_next_frame(socket_fd)) {
            break;
        }

        pollfd event{socket_fd, POLLIN, 0};

        const auto ready = ::poll(&event, 1, 10);
        // Check whether poll() failed.
        if (ready < 0) {
            // Retry after a signal interruption.
            if (errno == EINTR) continue;
            cerr << "Client poll: " << strerror(errno) << '\n';
            break;
        }

        if (ready == 0) continue;

        if (event.revents & (POLLERR | POLLHUP | POLLNVAL)) break;

        if (!(event.revents & POLLIN)) continue;

        // Decoded GUI command.
        phono::protocol::CommandPacket command;
        // QUEUE SEND: received TCP bytes have become a complete CommandPacket.
        // enqueue wraps it as MessageKind::GUI_COMMAND and signals Main's queue.
        if (receiveCommand(command)) messages_.enqueue(command);
    }
}

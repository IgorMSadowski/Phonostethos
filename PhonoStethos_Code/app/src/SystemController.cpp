/**
 * SystemController.cpp - Main thread: coordinates audio, storage, network and LED state.
 *
 * Connections:
 * SystemController.h declares the interface.
 * main.cpp creates the controller and calls initSystem() and run().
 * Main owns AudioEngine, FileIoManager, NetworkManager, DspProcessor and LedDriver.
 * Queues.h and CircularBuffer.h provide communication and shared PCM buffers.
 * Main sends requests through worker mailboxes and receives results through CommandQueue.
 *
 * Functions and data:
 * - initSystem(), run(), stop(): initialize the system, run Main and stop the workers.
 * - processMessage(), processCommand(): dispatch messages and validate GUI commands.
 * - handleWorkerResult(), handle_notification(): process worker results and independent events.
 * - setMode(), setGain(): update shared audio configuration.
 * - startRecording(), stopRecording(): coordinate opening and finalizing a WAV.
 * - startPlayback(), stopPlayback(): coordinate WAV playback and return to live audio.
 * - listFiles(), deleteRecording(), ejectStorage(): coordinate archive and USB operations.
 * - initUdevMonitor(), checkUsbEvents(): detect USB storage at boot and during operation.
 * - generateFilename(): build the mode/date/time/session WAV filename.
 * - begin_operation(), complete_operation(): track a request and send its final result.
 * - request_file(), queue_file_request(), request_audio(): deliver worker mailbox requests.
 * - dispatch_deferred_operation_request(), dispatch_deferred_mount(): retry pending deliveries.
 * - handle_recording_result(), handle_playback_result(): advance the pending audio operation.
 * - handle_operation_error(), start_playback_cleanup(), fail_start_playback(): coordinate failure cleanup.
 * - handle_archive_result(), queue_archive_page(): manage file IDs and archive pages.
 * - broadcastStatus(), publish_status(), publish_state(), publish_command_result(): queue GUI updates.
 * - update_leds(), set_error(), set_main_thread_policy(): update indicators, errors and scheduling.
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
// libudev contexts, device properties, enumeration and hotplug monitoring:
// https://www.freedesktop.org/software/systemd/man/latest/libudev.html

// Implements th_Main: validation, worker coordination, authoritative state and LED masks.
#include "phonostethos/SystemController.h"

// Defines and validates the client/server binary protocol.
#include "phonostethos/protocol.h"

// Linux device enumeration and hotplug event monitoring.
#include <libudev.h>

// Standard algorithms: min, max, copy and sort.
#include <algorithm>
// Errno and named system-call error codes.
#include <cerrno>
// C-style file/console formatting used by this file.
#include <cstdio>
// exit() and EXIT_FAILURE for an unrecoverable lock error.
#include <cstdlib>
// Calendar time for recording filenames.
#include <ctime>
// Console diagnostics.
#include <iostream>
// Bounded descriptor-readiness checks for sockets and udev.
#include <poll.h>
// POSIX thread creation, mutexes and condition-variable APIs.
#include <pthread.h>
// CPU affinity masks and Linux scheduling policies/priorities.
#include <sched.h>
// Linux nice-value control, distinct from real-time scheduler priority.
#include <sys/resource.h>
// Byte copying/comparison and readable system-error strings.
#include <cstring>

using namespace std;

// Defined with the helpers below.
static bool compare_file_names(const phono::protocol::FileEntry& first,
                               const phono::protocol::FileEntry& second);

// ==================== CONSTRUCTOR AND DESTRUCTOR ====================

// WIRING: pass the SAME queue/buffer objects by reference to all their users.
// writer_ owns its FileIO mailbox; audio_ owns its AudioDSP mailbox;
// network_ owns ControlReplyQueue. See the communication map in the class header.
// Construct Main's objects and connect the shared queue/buffer references below.
SystemController::SystemController(const Options& options)
    : options_(options),
      // Initialize the user-space LED interface.
      led_driver_(options.led_device),
      // Connect FileIO to its queues and audio buffers.
      writer_(options, command_queue_, recording_buffer_, playback_buffer_),
      // Connect AudioDSP to its shared audio resources.
      // Protect the mode/gain pair while Main publishes and AudioDSP copies it.
      // Count visualization updates skipped when the channel is busy or disconnected.
      audio_(options, dsp_processor_, mode_, gain_, recording_, error_code_,
             command_queue_, data_queue_, configuration_mutex_,
             recording_buffer_, playback_buffer_, dropped_telemetry_,
             recording_overruns_),
      // Connect Network to the command and telemetry queues.
      network_(options, command_queue_, data_queue_) {
    // Initialize one pthread mutex and reject initialization failure.
    if (pthread_mutex_init(&configuration_mutex_, nullptr) != 0) std::exit(EXIT_FAILURE);
}

// Stop/join all workers before releasing the configuration mutex.
SystemController::~SystemController() {
    // Stop the worker and join it before releasing resources.
    stop();
    // Destroy the mutex after its users have stopped.
    pthread_mutex_destroy(&configuration_mutex_);
}

// ==================== MAIN METHODS ====================

// Prepare shared resources first; only then create the three worker pthreads.
// Prepare shared resources, create the three worker pthreads and check audio readiness.
bool SystemController::initSystem() {
    // Skip initialization if the server is already ready.
    if (initialized_) {
        return true;
    }
    // Request CPU 0 affinity and SCHED_OTHER priority 0 with nice 0.
    set_main_thread_policy();
    // Check whether USB monitoring could be initialized.
    if (!initUdevMonitor()) {
        return false;
    }
    // Detect a missing or inaccessible LED device.
    if (!led_driver_.openDriver()) {
        // Update the shared led error atomically.
        led_error_.store(true);
        cerr << "LED status outputs are unavailable; continuing without LEDs\n";
    }
    // Write the current mode and recording LED mask.
    update_leds();
    // FFTW planning belongs to startup: no worker may execute an unfinished plan.
    // Check whether FFTW initialization succeeded.
    if (!dsp_processor_.initialize()) {
        cerr << "Cannot prepare the FFTW plan\n";
        // Store the system error atomically.
        set_error(static_cast<uint8_t>(phono::protocol::Error::DspError));
        return false;
    }
    // Check whether both audio and FileIO threads started.
    if (!audio_.start() || !writer_.start()) {
        return false;
    }

    // Wait at most five seconds for audio initialization.
    const auto deadline = chrono::steady_clock::now() + chrono::seconds(5);
    // Process worker messages until AudioDSP reports readiness or the deadline expires.
    while (!audio_init_complete_.load() && chrono::steady_clock::now() < deadline) {
        // Message to send through CommandQueue.
        MainMessage message;
        // Wait up to 10 ms for a message from a worker or Network.
        if (command_queue_.dequeue(message, chrono::milliseconds(10))) {
            // Route MainMessage by kind to command handling or worker-result handling.
            processMessage(message);
        }
    }
    // Check whether AudioDSP is available.
    if (!audio_ready_.load()) {
        cerr << "Audio initialization did not complete before timeout\n";
        // Store the system error atomically.
        set_error(static_cast<uint8_t>(phono::protocol::Error::MicLost));
    }
    // Start the TCP server thread.
    network_.start();

    initialized_ = true;

    next_storage_check_ = chrono::steady_clock::now();
    return true;
}

// Main coordinates operations. The queue lock is released before any handler runs.
// Run the worker thread.
void SystemController::run() {
    // Initialize the server before entering its event loop if needed.
    if (!initialized_ && !initSystem()) {
        return;
    }
    // Continue the Main event loop while the service is running.
    while (running.load() && !stopping_) {
        // QUEUE RECEIVE: Main takes one command/result from command_queue_.
        // dequeue() waits on the queue condition if empty and unlocks on return.
        // Message to send through CommandQueue.
        MainMessage message;
        // Wait up to 10 ms for a message from a worker or Network.
        if (command_queue_.dequeue(message, chrono::milliseconds(10))) {
            // Route MainMessage by kind to command handling or worker-result handling.
            processMessage(message);
        }
        // Poll udev without blocking and retain storage requests for FileIO.
        checkUsbEvents();
        // Retry Main's retained operation when the FileIO mailbox becomes free.
        dispatch_deferred_operation_request();
        // Retry Main's retained storage-device request when FileIO can accept it.
        dispatch_deferred_mount();
        // Read the monotonic clock for the storage refresh deadline.
        const auto now = chrono::steady_clock::now();
        // Request a periodic storage refresh only when Main is idle.
        if (now >= next_storage_check_ && !has_deferred_storage_ && !has_pending_operation_) {
            // Control request for the FileIO mailbox.
            FileIoManager::Request request;

            request.kind = FileIoManager::RequestKind::REFRESH_STORAGE;
            // Attempt to copy this control request into the worker mailbox; execution happens in that worker.
            writer_.request(request);

            next_storage_check_ = now + chrono::milliseconds(250);
        }
    }
    // Stop the worker and join it before releasing resources.
    stop();
}

// Reject invalid/conflicting requests before calling the named diagram operation.
void SystemController::processCommand(const phono::protocol::CommandPacket& request) {
    using namespace phono::protocol;

    const auto command = request.cmd_type;
    // Reject an unsupported command argument.
    if (!valid_command_value(request)) {
        // Queue a result for the GUI command.
        publish_command_result(command, Result::Rejected, static_cast<uint32_t>(Error::InvalidArgument));
        return;
    }
    // Check whether another operation is still pending.
    if (has_pending_operation_) {
        // Queue a result for the GUI command.
        publish_command_result(command, Result::Rejected, static_cast<uint32_t>(Error::Busy));
        return;
    }

    switch (command) {
        // Handle SET_MODE.
        case CommandType::SET_MODE:
            // Publish the selected filter mode under the configuration mutex.
            setMode(static_cast<FilterMode>(request.value));
            return;
        // Handle SET_GAIN.
        case CommandType::SET_GAIN:
            // Publish a validated gain code; AudioDSP converts it to a multiplier.
            setGain(static_cast<int>(request.value));
            return;
        // Handle START_REC.
        case CommandType::START_REC:
            // Ask FileIO to open a new WAV and keep recording disabled until OPEN_READY.
            startRecording();
            return;
        // Handle STOP_REC.
        case CommandType::STOP_REC:
            // Close the producer gate and let FileIO drain and finalize the recording.
            stopRecording();
            return;
        // Handle PLAY_AUDIO.
        case CommandType::PLAY_AUDIO:
            // Resolve a file ID and coordinate capture suspension and WAV prefill.
            startPlayback(request.value);
            return;
        // Handle STOP_PLAYBACK.
        case CommandType::STOP_PLAYBACK:
            // Coordinate playback stop, file closure and return to microphone capture.
            stopPlayback();
            return;
        // Handle EJECT_USB.
        case CommandType::EJECT_USB:
            // Synchronize and unmount storage in FileIO, or request that operation from Main.
            ejectStorage();
            return;
        // Handle GET_ARCHIVE.
        case CommandType::GET_ARCHIVE:
            // Request an archive scan or queue the requested page of an existing scan.
            listFiles(request.value);
            return;
        // Handle DELETE_RECORDING.
        case CommandType::DELETE_RECORDING:
            // Resolve the selected file ID and request deletion in FileIO.
            deleteRecording(request.value);
            return;
    }
}

// Each result advances one pending transition. operation_id rejects replies from older work.

// First handle general notifications, then match the current operation ID.
// Match a worker result to the pending operation before committing system state.
void SystemController::handleWorkerResult(const MainMessage& message) {
    using namespace phono::protocol;
    // Handle independent worker notifications first.
    if (handle_notification(message)) {
        return;
    }
    const bool playback_completion_matches_pending =
        message.result_code == WorkerResultCode::PLAYBACK_FINISHED &&
        has_pending_operation_ &&
        (pending_.kind == OperationKind::StopPlayback ||
         (pending_.kind == OperationKind::EjectStorage &&
          pending_.argument ==
              static_cast<uint32_t>(Transport::Playback)));
    // Check that a worker result belongs to a pending operation.
    if (!has_pending_operation_ ||
        (pending_.operation_id != message.operation_id && !playback_completion_matches_pending)) {
        return;
    }
    // Check whether the worker reported an error.
    if (message.error_code != 0) {
        // Fail the matching transition and coordinate any required cleanup.
        handle_operation_error(message);
        return;
    }

    switch (message.result_code) {
        // FileIO returned the recording-open result.
        case WorkerResultCode::OPEN_READY:
        // FileIO finalized the recording.
        case WorkerResultCode::RECORD_CLOSED:
            // Advance recording open/close only after the matching FileIO result.
            handle_recording_result(message);
            return;
        // FileIO returned the playback preparation result.
        case WorkerResultCode::PLAYBACK_READY:
        // Capture suspension completed.
        case WorkerResultCode::CAPTURE_SUSPENDED:
        // AudioDSP started playback.
        case WorkerResultCode::PLAYBACK_STARTED:
        // FileIO closed the playback file.
        case WorkerResultCode::PLAYBACK_CLOSED:
        // AudioDSP stopped playback.
        case WorkerResultCode::PLAYBACK_STOPPED:
        // AudioDSP reached playback completion or a playback error.
        case WorkerResultCode::PLAYBACK_FINISHED:
        // Live capture resumption completed.
        case WorkerResultCode::CAPTURE_RESUMED:
            // Advance playback preparation/stop through worker acknowledgements.
            handle_playback_result(message);
            return;
        // FileIO returned the archive listing.
        case WorkerResultCode::ARCHIVE_READY:
            // Check whether the pending operation is ListArchive.
            if (pending_.kind == OperationKind::ListArchive) {
                // Update the stable connection-scoped file-ID registry from FileIO's scan.
                handle_archive_result(message);
            }
            return;
        // FileIO returned the deletion result.
        case WorkerResultCode::RECORDING_DELETED:

            if (pending_.kind != OperationKind::DeleteRecording) {
                return;
            }
            // Complete the pending command.
            complete_operation(message.error_code == 0, message.error_code);
            return;
        // FileIO returned the eject result.
        case WorkerResultCode::STORAGE_EJECTED:

            if (pending_.kind != OperationKind::EjectStorage) {
                return;
            }
            // Check whether the worker completed successfully.
            if (message.error_code == 0) storage_flags_ = 0;
            // Update the shared transport atomically.
            transport_.store(Transport::Live);
            // Complete the pending command.
            complete_operation(message.error_code == 0, message.error_code);
            return;
        // Audio initialization result.
        case WorkerResultCode::AUDIO_READY:
        // FileIO initialization and storage status.
        case WorkerResultCode::FILEIO_READY:
        // USB mount or storage status changed.
        case WorkerResultCode::STORAGE_CHANGED:
        // TCP listening socket is ready.
        case WorkerResultCode::NETWORK_STARTED:
        // Network initialization failed.
        case WorkerResultCode::NETWORK_FAILED:
        // GUI client connected.
        case WorkerResultCode::CLIENT_CONNECTED:
        // GUI client disconnected.
        case WorkerResultCode::CLIENT_DISCONNECTED:
            return;
    }
}

// Publish the selected filter mode under the configuration mutex.
void SystemController::setMode(FilterMode mode) {
    using namespace phono::protocol;

    const auto command = CommandType::SET_MODE;
    // Keep the variables in this block local.
    {
        // Lock this shared object until the local scope ends, including an early return.
        if (pthread_mutex_lock(&configuration_mutex_) != 0) std::exit(EXIT_FAILURE);
        // Update the shared mode atomically.
        mode_.store(static_cast<unsigned>(mode));
        pthread_mutex_unlock(&configuration_mutex_);
    }
    // Write the current mode and recording LED mask.
    update_leds();
    // Queue the updated state for Network.
    broadcastStatus();
    // Queue the command acknowledgement for the GUI.
    publish_command_result(command, Result::Completed, 0);
}

// Publish a validated gain code; AudioDSP converts it to a multiplier.
void SystemController::setGain(int gain) {
    using namespace phono::protocol;

    const auto command = CommandType::SET_GAIN;
    // Keep the variables in this block local.
    {
        // Lock this shared object until the local scope ends, including an early return.
        if (pthread_mutex_lock(&configuration_mutex_) != 0) std::exit(EXIT_FAILURE);
        // Update the shared gain atomically.
        gain_.store(static_cast<unsigned>(gain));
        pthread_mutex_unlock(&configuration_mutex_);
    }
    // Queue the updated state for Network.
    broadcastStatus();
    // Queue the command acknowledgement for the GUI.
    publish_command_result(command, Result::Completed, 0);
}

// Ask FileIO to open the WAV. Recording starts only after OPEN_READY arrives.
// Ask FileIO to open a new WAV and keep recording disabled until OPEN_READY.
void SystemController::startRecording() {
    using namespace phono::protocol;

    const auto command = CommandType::START_REC;

    const auto required =
        StorageMounted | StorageWritable | StorageSpaceOk;
    // Check whether AudioDSP is available.
    if (!audio_ready_.load()) {
        // Queue a result for the GUI command.
        publish_command_result(command, Result::Rejected, static_cast<uint32_t>(Error::MicLost));
        return;
    }
    // Require live mode for this operation.
    if (transport_.load() != Transport::Live) {
        // Queue a result for the GUI command.
        publish_command_result(command, Result::Rejected, static_cast<uint32_t>(Error::Busy));
        return;
    }
    // Check the required storage capability bits.
    if ((storage_flags_ & required) != required) {
        // Queue a result for the GUI command.
        publish_command_result(command, Result::Rejected, static_cast<uint32_t>(Error::StorageLost));
        return;
    }
    const auto mode =
        static_cast<FilterMode>(mode_.load());

    const auto path = options_.storage / generateFilename(mode);

    const auto session_id = next_session_id_ - 1;

    const auto operation_id =
        begin_operation(OperationKind::StartRecording, command, session_id);
    // Control request for the FileIO mailbox.
    FileIoManager::Request file_request;
    // Select the FileIO control operation.
    file_request.kind = FileIoManager::RequestKind::OPEN_RECORD;
    // Attach the operation ID to the FileIO request.
    file_request.operation_id = operation_id;
    // Set the file or storage path requested from FileIO.
    file_request.path = path;
    // MAILBOX SEND: the struct is ready; request_file -> writer_.request copies
    // it into FileIO's mailbox. true means accepted, not that the WAV is open.
    // FileIO later reports OPEN_READY through CommandQueue with this ID.
    // Check whether the FileIO mailbox accepted the request.
    if (!request_file(file_request)) {
        // Clear the pending operation.
        has_pending_operation_ = false;
        // Queue a result for the GUI command.
        publish_command_result(command, Result::Rejected, static_cast<uint32_t>(Error::Busy));
        return;
    }
    // Queue the command acknowledgement for the GUI.
    publish_command_result(command, Result::AcceptedPending, 0);
    return;
}

// Close the producer gate now. FileIO drains accepted samples and closes the WAV later.
// Close the producer gate and let FileIO drain and finalize the recording.
void SystemController::stopRecording() {
    using namespace phono::protocol;

    const auto command = CommandType::STOP_REC;
    // Require an active recording.
    if (transport_.load() != Transport::Recording) {
        // Queue a result for the GUI command.
        publish_command_result(command, Result::Rejected, static_cast<uint32_t>(Error::Busy));
        return;
    }
    // Allocate a correlation ID and remember the accepted command in Main.
    const auto operation_id =
        begin_operation(OperationKind::StopRecording, command, 0);
    // Update the shared transport atomically.
    transport_.store(Transport::Stopping);
    // Update the shared recording atomically.
    recording_.store(false);
    // Stop accepting samples; keep queued samples available for draining.
    recording_buffer_.stop_producing();
    // Control request for the FileIO mailbox.
    FileIoManager::Request file_request;
    // Select the FileIO control operation.
    file_request.kind = FileIoManager::RequestKind::CLOSE_RECORD;
    // Attach the operation ID to the FileIO request.
    file_request.operation_id = operation_id;
    // Try to submit or defer the FileIO request.
    if (!queue_file_request(file_request)) {
        // Store the system error atomically.
        set_error(static_cast<uint8_t>(Error::Busy));
        // Complete the pending command.
        complete_operation(false, static_cast<uint8_t>(Error::Busy));
        return;
    }
    // Queue the updated state for Network.
    broadcastStatus();
    // Queue the command acknowledgement for the GUI.
    publish_command_result(command, Result::AcceptedPending, 0);
    return;
}

// Prepare the file and suspend microphone capture; both workers must be ready.
// Resolve a file ID and coordinate capture suspension and WAV prefill.
void SystemController::startPlayback(uint32_t file_id) {
    using namespace phono::protocol;

    const auto command = CommandType::PLAY_AUDIO;

    const auto found = archive_by_id_.find(file_id);
    // Check whether the selected archive ID still exists.
    if (found == archive_by_id_.end()) {
        // Queue a result for the GUI command.
        publish_command_result(command, Result::Rejected, static_cast<uint32_t>(Error::StaleFileId));
        return;
    }

    const auto required =
        StorageMounted | StorageReadable | StorageSpaceOk;

    // Read an atomic snapshot.
    if (!audio_ready_.load() || transport_.load() != Transport::Live ||
        (storage_flags_ & required) != required || error_code_.load() != 0) {
        // Queue a result for the GUI command.
        publish_command_result(command, Result::Rejected, static_cast<uint32_t>(Error::StorageLost));
        return;
    }

    const auto operation_id =
        begin_operation(OperationKind::StartPlayback, command, file_id);
    // Update the shared transport atomically.
    transport_.store(Transport::Stopping);
    // Control request for the FileIO mailbox.
    FileIoManager::Request file_request;
    // Select the FileIO control operation.
    file_request.kind = FileIoManager::RequestKind::PREPARE_PLAYBACK;
    // Attach the operation ID to the FileIO request.
    file_request.operation_id = operation_id;
    // Attach the selected archive identity.
    file_request.identity = found->second;
    // Check whether the FileIO mailbox accepted the request.
    if (!request_file(file_request)) {
        // Update the shared transport atomically.
        transport_.store(Transport::Live);
        // Clear the pending operation.
        has_pending_operation_ = false;
        // Queue a result for the GUI command.
        publish_command_result(command, Result::Rejected, static_cast<uint32_t>(Error::Busy));
        return;
    }
    // Ask AudioDSP to suspend capture before playback.
    if (!request_audio({AudioEngine::RequestKind::SUSPEND_CAPTURE, operation_id})) {
        // Undo partial playback preparation and report the failure.
        fail_start_playback(static_cast<uint8_t>(Error::Busy));
        // Queue the command acknowledgement for the GUI.
        publish_command_result(command, Result::AcceptedPending, 0);
        return;
    }
    // Queue the updated state for Network.
    broadcastStatus();
    // Queue the command acknowledgement for the GUI.
    publish_command_result(command, Result::AcceptedPending, 0);
    return;
}

// Request both worker transitions; LIVE is published only after their acknowledgements.
// Coordinate playback stop, file closure and return to microphone capture.
void SystemController::stopPlayback() {
    using namespace phono::protocol;

    const auto command = CommandType::STOP_PLAYBACK;
    // Require active playback.
    if (transport_.load() != Transport::Playback) {
        // Queue a result for the GUI command.
        publish_command_result(command, Result::Rejected, static_cast<uint32_t>(Error::Busy));
        return;
    }
    // Allocate a correlation ID and remember the accepted command in Main.
    const auto operation_id =
        begin_operation(OperationKind::StopPlayback, command, 0);
    // Update the shared transport atomically.
    transport_.store(Transport::Stopping);
    // Control request for the FileIO mailbox.
    FileIoManager::Request file_request;
    // Select the FileIO control operation.
    file_request.kind = FileIoManager::RequestKind::STOP_PLAYBACK;
    // Attach the operation ID to the FileIO request.
    file_request.operation_id = operation_id;
    // Try to submit or defer the FileIO request.
    if (!queue_file_request(file_request)) {
        // Update the shared transport atomically.
        transport_.store(Transport::Playback);
        // Clear the pending operation.
        has_pending_operation_ = false;
        // Queue a result for the GUI command.
        publish_command_result(command, Result::Rejected, static_cast<uint32_t>(Error::Busy));
        return;
    }
    // Ask AudioDSP to stop the playback stream.
    if (!request_audio({AudioEngine::RequestKind::STOP_PLAYBACK, operation_id})) {
        // Remember the operation error for the final reply.
        pending_.error_code = static_cast<uint8_t>(Error::Busy);
    }
    // Queue the updated state for Network.
    broadcastStatus();
    // Queue the command acknowledgement for the GUI.
    publish_command_result(command, Result::AcceptedPending, 0);
    return;
}

// Resolve the selected file ID and request deletion in FileIO.
void SystemController::deleteRecording(uint32_t file_id) {
    using namespace phono::protocol;

    const auto command = CommandType::DELETE_RECORDING;

    const auto found = archive_by_id_.find(file_id);
    // Check whether the selected archive ID still exists.
    if (found == archive_by_id_.end()) {
        // Queue a result for the GUI command.
        publish_command_result(command, Result::Rejected, static_cast<uint32_t>(Error::StaleFileId));
        return;
    }

    if (transport_.load() != Transport::Live ||
        (storage_flags_ & (StorageMounted | StorageWritable)) !=
            (StorageMounted | StorageWritable)) {
        // Queue a result for the GUI command.
        publish_command_result(command, Result::Rejected, static_cast<uint32_t>(Error::StorageLost));
        return;
    }

    const auto operation_id =
        begin_operation(OperationKind::DeleteRecording, command, file_id);
    // Control request for the FileIO mailbox.
    FileIoManager::Request file_request;
    // Select the FileIO control operation.
    file_request.kind = FileIoManager::RequestKind::DELETE;
    // Attach the operation ID to the FileIO request.
    file_request.operation_id = operation_id;
    // Attach the selected archive identity.
    file_request.identity = found->second;
    // Check whether the FileIO mailbox accepted the request.
    if (!request_file(file_request)) {
        // Clear the pending operation.
        has_pending_operation_ = false;
        // Queue a result for the GUI command.
        publish_command_result(command, Result::Rejected, static_cast<uint32_t>(Error::Busy));
        return;
    }
    // Queue the command acknowledgement for the GUI.
    publish_command_result(command, Result::AcceptedPending, 0);
    return;
}

// Request an archive scan or queue the requested page of an existing scan.
void SystemController::listFiles(uint32_t cursor) {
    using namespace phono::protocol;

    const auto command = CommandType::GET_ARCHIVE;

    const auto operation_id =
        begin_operation(OperationKind::ListArchive, command, cursor);
    // Control request for the FileIO mailbox.
    FileIoManager::Request file_request;
    // Select the FileIO control operation.
    file_request.kind = FileIoManager::RequestKind::LIST;
    // Attach the operation ID to the FileIO request.
    file_request.operation_id = operation_id;
    // Check whether the FileIO mailbox accepted the request.
    if (!request_file(file_request)) {
        // Clear the pending operation.
        has_pending_operation_ = false;
        // Queue a result for the GUI command.
        publish_command_result(command, Result::Rejected, static_cast<uint32_t>(Error::Busy));
        return;
    }
    // Queue the command acknowledgement for the GUI.
    publish_command_result(command, Result::AcceptedPending, 0);
    return;
}

// Finish active storage work before FileIO checks syncfs() and unmount.
// Synchronize and unmount storage in FileIO, or request that operation from Main.
void SystemController::ejectStorage() {
    using namespace phono::protocol;

    const auto command = CommandType::EJECT_USB;
    // Read an atomic snapshot.
    const auto previous_transport = transport_.load();
    // Allocate a correlation ID and remember the accepted command in Main.
    const auto operation_id =
        begin_operation(OperationKind::EjectStorage, command, 0);
    // Store the command argument for this operation.
    pending_.argument = static_cast<uint32_t>(previous_transport);
    // Update the shared transport atomically.
    transport_.store(Transport::Ejecting);

    if (previous_transport == Transport::Recording) {
        // Update the shared recording atomically.
        recording_.store(false);
        // Stop accepting samples; keep queued samples available for draining.
        recording_buffer_.stop_producing();
        // Control request for the FileIO mailbox.
        FileIoManager::Request file_request;
        // Select the FileIO control operation.
        file_request.kind = FileIoManager::RequestKind::CLOSE_RECORD;
        // Attach the operation ID to the FileIO request.
        file_request.operation_id = operation_id;
        // Try to submit or defer the FileIO request.
        if (!queue_file_request(file_request)) {
            // Update the shared transport atomically.
            transport_.store(Transport::Recording);
            // Clear the pending operation.
            has_pending_operation_ = false;
            // Queue a result for the GUI command.
            publish_command_result(command, Result::Rejected, static_cast<uint32_t>(Error::Busy));
            return;
        }

    } else if (previous_transport == Transport::Playback) {
        // Mark FileIO's part as complete.
        pending_.file_done = false;
        // Mark AudioDSP's part as complete.
        pending_.audio_done = false;
        // Control request for the FileIO mailbox.
        FileIoManager::Request file_request;
        // Select the FileIO control operation.
        file_request.kind = FileIoManager::RequestKind::STOP_PLAYBACK;
        // Attach the operation ID to the FileIO request.
        file_request.operation_id = operation_id;
        // Try to submit or defer the FileIO request.
        if (!queue_file_request(file_request)) {
            // Update the shared transport atomically.
            transport_.store(Transport::Playback);
            // Clear the pending operation.
            has_pending_operation_ = false;
            // Queue a result for the GUI command.
            publish_command_result(command, Result::Rejected, static_cast<uint32_t>(Error::Busy));
            return;
        }

        const bool audio_requested = request_audio({AudioEngine::RequestKind::STOP_PLAYBACK, operation_id});

        if (!audio_requested) {
            // Remember the operation error for the final reply.
            pending_.error_code = static_cast<uint8_t>(Error::Busy);
        }
        // Record that the next control request has been submitted.
        pending_.commit_requested = false;

    } else {
        // Update the current workflow stage.
        pending_.stage = WorkflowStage::EjectingStorage;
        // Control request for the FileIO mailbox.
        FileIoManager::Request file_request;
        // Select the FileIO control operation.
        file_request.kind = FileIoManager::RequestKind::EJECT;
        // Attach the operation ID to the FileIO request.
        file_request.operation_id = operation_id;
        // Try to submit or defer the FileIO request.
        if (!queue_file_request(file_request)) {
            // Update the shared transport atomically.
            transport_.store(Transport::Live);
            // Complete the pending operation.
            complete_operation(false, static_cast<uint8_t>(Error::Busy));
            return;
        }
    }
    // Queue the updated state for Network.
    broadcastStatus();
    // Queue the command acknowledgement for the GUI.
    publish_command_result(command, Result::AcceptedPending, 0);
    return;
}

// Subscribe to Linux block-device events and obtain the monitor descriptor.
bool SystemController::initUdevMonitor() {
    /* API: udev_new
     * Documentation: https://www.freedesktop.org/software/systemd/man/latest/libudev.html
     * Create the userspace udev context. NULL means creation failed. Release the context with udev_unref after the monitor is no longer used.
     */

    udev_context_ = udev_new();
    // Check whether the udev context was created.
    if (udev_context_ == nullptr) {
        cerr << "Cannot initialize udev context\n";
        return false;
    }
    /* API: udev_monitor_new_from_netlink
     * Documentation: https://www.freedesktop.org/software/systemd/man/latest/libudev.html
     * Subscribe to udev device notifications using the existing context. Add a subsystem filter and enable receiving before polling its descriptor.
     */

    udev_monitor_ = udev_monitor_new_from_netlink(udev_context_, "udev");
    // Check for an unavailable handle or pointer.
    if (udev_monitor_ == nullptr ||
        /* API: udev_monitor_filter_add_match_subsystem_devtype
         * Documentation: https://www.freedesktop.org/software/systemd/man/latest/libudev.html
         * Filter monitor events to the required subsystem/device type before receiving. A negative return indicates failure.
         */
        udev_monitor_filter_add_match_subsystem_devtype(udev_monitor_, "block", nullptr) < 0 ||
        /* API: udev_monitor_enable_receiving
         * Documentation: https://www.freedesktop.org/software/systemd/man/latest/libudev.html
         * Enable delivery to the configured monitor. Check the return before asking for its descriptor.
         */
        udev_monitor_enable_receiving(udev_monitor_) < 0) {
        cerr << "Cannot initialize udev block-device monitor\n";
        // Check whether the udev monitor exists.
        if (udev_monitor_ != nullptr) {
            /* API: udev_monitor_unref
             * Documentation: https://www.freedesktop.org/software/systemd/man/latest/libudev.html
             * Release the monitor during teardown, after Main has stopped checking its descriptor.
             */

            udev_monitor_unref(udev_monitor_);

            udev_monitor_ = nullptr;
        }
        /* API: udev_unref
         * Documentation: https://www.freedesktop.org/software/systemd/man/latest/libudev.html
         * Release the libudev context after its monitor is released.
         */

        udev_unref(udev_context_);

        udev_context_ = nullptr;
        return false;
    }
    /* API: udev_monitor_get_fd
     * Documentation: https://www.freedesktop.org/software/systemd/man/latest/libudev.html
     * Get the monitor's file descriptor for poll(). Poll with zero timeout in Main so USB checking does not block command dispatch.
     */

    udev_fd_ = udev_monitor_get_fd(udev_monitor_);
    // Check whether a monitor descriptor is available.
    if (udev_fd_ < 0) {
        cerr << "Cannot get udev monitor descriptor\n";

        udev_monitor_unref(udev_monitor_);

        udev_monitor_ = nullptr;

        udev_unref(udev_context_);

        udev_context_ = nullptr;
        return false;
    }
    /* API: udev_enumerate_new(), udev_enumerate_scan_devices()
     * https://www.freedesktop.org/software/systemd/man/latest/udev_enumerate_new.html
     * Find block devices already connected when the program starts.
     * The monitor handles later additions and removals.
     */
    udev_enumerate* devices = udev_enumerate_new(udev_context_);
    if (devices != nullptr) {
        udev_enumerate_add_match_subsystem(devices, "block");
        if (udev_enumerate_scan_devices(devices) == 0) {
            udev_list_entry* entry;
            udev_list_entry_foreach(entry, udev_enumerate_get_list_entry(devices)) {
                // Open the existing device and check whether it is USB storage.
                udev_device* device = udev_device_new_from_syspath(udev_context_, udev_list_entry_get_name(entry));
                if (device == nullptr) continue;
                const char* path = udev_device_get_devnode(device);
                const char* type = udev_device_get_property_value(device, "ID_FS_TYPE");
                bool usb = udev_device_get_parent_with_subsystem_devtype(device, "usb", "usb_device") != nullptr;
                // The project uses a single FAT32 pen. FileIO performs the mount.
                if (usb && path != nullptr && type != nullptr && strcmp(type, "vfat") == 0) {
                    deferred_storage_request_.kind = FileIoManager::RequestKind::MOUNT;
                    deferred_storage_request_.path = path;
                    deferred_storage_request_.filesystem_type = type;
                    has_deferred_storage_ = true;
                    udev_device_unref(device);
                    break;
                }
                udev_device_unref(device);
            }
        }
        udev_enumerate_unref(devices);
    }
    return true;
}

// Poll udev without blocking Main; mount/unmount/file work stays in FileIO.
// Poll udev without blocking and retain storage requests for FileIO.
void SystemController::checkUsbEvents() {
    // Check whether a monitor descriptor is available.
    if (udev_fd_ < 0) {
        return;
    }

    pollfd event{udev_fd_, POLLIN, 0};
    /* API: ::poll
     * Documentation: https://man7.org/linux/man-pages/man2/poll.2.html
     * Wait for descriptor readiness for a bounded number of milliseconds. Positive means events, zero means timeout, -1 means error.
     */

    const int ready = ::poll(&event, 1, 0);
    // Check whether poll() failed.
    if (ready < 0) {
        // Check for an error other than a signal interruption.
        if (errno != EINTR) {
            cerr << "udev monitor poll: " << strerror(errno) << '\n';
        }
        return;
    }
    // Skip the receive if poll() found no readable event.
    if (ready == 0 || !(event.revents & POLLIN)) {
        return;
    }

    while (true) {
        errno = 0;
        /* API: udev_monitor_receive_device
         * Documentation: https://www.freedesktop.org/software/systemd/man/latest/libudev.html
         * Read one available device event from the udev monitor. Inspect its action, devnode and properties, then release it with udev_device_unref.
         */
        // Device identifier from file metadata.
        udev_device* device = udev_monitor_receive_device(udev_monitor_);
        // Check whether udev returned a device.
        if (device == nullptr) {
            if (errno != 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                cerr << "Cannot read udev event: " << strerror(errno) << '\n';
            }
            return;
        }
        const auto* usb_parent =
            /* API: udev_device_get_parent_with_subsystem_devtype
             * Documentation: https://www.freedesktop.org/software/systemd/man/latest/libudev.html
             * Find a matching parent device, used here to distinguish USB storage. The returned parent is borrowed; the current device owns the reference relationship.
             */

            udev_device_get_parent_with_subsystem_devtype(device, "usb", "usb_device");
        /* API: udev_device_get_action
         * Documentation: https://www.freedesktop.org/software/systemd/man/latest/libudev.html
         * Read the event action string such as add/remove/change. The borrowed string may be nullptr and remains tied to this udev device.
         */

        const char* action = udev_device_get_action(device);
        /* API: udev_device_get_devnode
         * Documentation: https://www.freedesktop.org/software/systemd/man/latest/libudev.html
         * Read the block-device path, for example /dev/sda1. Check nullptr before building the FileIO request.
         */

        const char* device_node = udev_device_get_devnode(device);
        const char* filesystem_type =
            /* API: udev_device_get_property_value
             * Documentation: https://www.freedesktop.org/software/systemd/man/latest/libudev.html
             * Read a named property such as ID_FS_TYPE. The returned string is borrowed; copy it into the mailbox request before unref.
             */

            udev_device_get_property_value(device, "ID_FS_TYPE");
        // Check whether the handle or pointer is available.
        if (usb_parent != nullptr && action != nullptr) {
            // Control request for the FileIO mailbox.
            FileIoManager::Request request;

            request.path = device_node != nullptr ? device_node : "";

            if (strcmp(action, "remove") == 0 && device_node != nullptr) {
                request.kind = FileIoManager::RequestKind::DEVICE_REMOVED;

                deferred_storage_request_ = request;
                // Mark deferred storage as available.
                has_deferred_storage_ = true;

            } else if ((strcmp(action, "add") == 0 || strcmp(action, "change") == 0) &&
                       device_node != nullptr && filesystem_type != nullptr && strcmp(filesystem_type, "vfat") == 0) {
                request.kind = FileIoManager::RequestKind::MOUNT;

                request.filesystem_type = filesystem_type;

                deferred_storage_request_ = request;
                // Mark deferred storage as available.
                has_deferred_storage_ = true;
            }
        }
        /* API: udev_device_unref
         * Documentation: https://www.freedesktop.org/software/systemd/man/latest/libudev.html
         * Release the event-device reference after copying the required fields. Do not keep borrowed strings after this point.
         */

        udev_device_unref(device);
    }
}

// These methods enqueue replies. Only th_Network writes to the TCP socket.
// Queue the updated state for Network.
void SystemController::broadcastStatus() {
    // Derive the storage/button capability packet from current authoritative state.
    publish_status();
    // Serialize transport, mode, gain, storage, session and diagnostic counters.
    publish_state();
}

// Build a mode/date/time/counter WAV name without overwriting an existing file.
string SystemController::generateFilename(FilterMode mode) {
    const auto now =
        chrono::system_clock::to_time_t(chrono::system_clock::now());

    tm local{};
    /* API: localtime_r
     * Convert a calendar timestamp into caller-owned local-time fields for the filename. This form does not share a static tm buffer.
     */

    localtime_r(&now, &local);

    char timestamp[32]{};
    /* API: strftime
     * Format the date/time into the supplied bounded character buffer using the given format string.
     */

    strftime(timestamp, sizeof(timestamp), "%Y%m%d_%H%M%S", &local);

    const char* modes[] = {"GENERAL", "HEART", "LUNG"};

    char session[16]{};
    /* API: snprintf
     * Format text into the supplied bounded buffer, including the filename counter. The size limit prevents writing beyond the array.
     */
    // Format the session counter into this bounded character array.
    snprintf(session, sizeof(session), "%06u", next_session_id_++);
    return string(modes[min(static_cast<unsigned>(mode), 2U)]) + "_" +

           timestamp + "_" + session + ".wav";
}

// Developer/service stop: wake workers and join them before shared objects are destroyed.
// Stop the worker and join it before releasing resources.
void SystemController::stop() {
    if (stopping_) {
        return;
    }

    stopping_ = true;

    network_.stop();
    // Update the shared recording atomically.
    recording_.store(false);
    // Stop accepting samples; keep queued samples available for draining.
    recording_buffer_.stop_producing();
    // Stop accepting samples; keep queued samples available for draining.
    playback_buffer_.stop_producing();

    audio_.stop();

    writer_.stop();
    // Check whether the udev monitor exists.
    if (udev_monitor_ != nullptr) {
        udev_monitor_unref(udev_monitor_);

        udev_monitor_ = nullptr;
    }
    // Check whether the udev context exists.
    if (udev_context_ != nullptr) {
        udev_unref(udev_context_);

        udev_context_ = nullptr;
    }

    udev_fd_ = -1;

    led_driver_.closeDriver();

    command_queue_.close();
}

// ==================== PRIVATE HELPERS ====================
uint32_t SystemController::begin_operation(
    OperationKind kind, phono::protocol::CommandType command, uint32_t argument) {
    // Identifier used to match a worker result to the operation.
    auto operation_id = next_operation_id_++;

    if (operation_id == 0) operation_id = next_operation_id_++;
    // Reset flags and stage to their defaults.
    pending_ = PendingOperation{};
    // Store the kind of operation being tracked.
    pending_.kind = kind;

    pending_.command = command;
    // Store the operation ID used to correlate worker results.
    pending_.operation_id = operation_id;
    // Store the command argument for this operation.
    pending_.argument = argument;
    // Mark pending operation as available.
    has_pending_operation_ = true;
    return operation_id;
}

// CONTROL: Main -> FileIO mailbox (one request record, not a socket call).
// Attempt delivery to FileIO's one-slot control mailbox.
bool SystemController::request_file(FileIoManager::Request request) {
    if (writer_.request(request)) {
        return true;
    }
    cerr << "FileIO request rejected because its mailbox is occupied\n";
    return false;
}

// Deliver a FileIO request or retain it in Main for a later retry.
bool SystemController::queue_file_request(FileIoManager::Request request) {
    if (writer_.request(request)) {
        return true;
    }
    // Check whether a FileIO operation is waiting for retry.
    if (has_deferred_operation_) {
        cerr << "A deferred FileIO operation is already pending\n";
        return false;
    }
    // Main keeps this locally until FileIO's shared mailbox has a free slot.
    // It has not been delivered yet; dispatch_deferred_operation_request retries.
    deferred_operation_request_ = request;
    // Mark deferred operation as available.
    has_deferred_operation_ = true;
    return true;
}

// CONTROL: Main -> AudioDSP mailbox; AudioDSP executes the requested ALSA change.
// Attempt delivery to AudioDSP's one-slot control mailbox.
bool SystemController::request_audio(AudioEngine::Request request) {
    if (audio_.request(request)) {
        return true;
    }
    cerr << "Audio request rejected because its mailbox is occupied\n";
    return false;
}

// Retry Main's retained operation when the FileIO mailbox becomes free.
void SystemController::dispatch_deferred_operation_request() {
    // Skip the retry when no FileIO operation is waiting.
    if (!has_deferred_operation_) {
        return;
    }
    // RETRY DELIVERY: clear Main's local retry flag only after mailbox acceptance.
    // Try delivering the pending FileIO operation again.
    if (writer_.request(deferred_operation_request_)) {
        // Mark deferred operation as empty.
        has_deferred_operation_ = false;
    }
}

// Retry Main's retained storage-device request when FileIO can accept it.
void SystemController::dispatch_deferred_mount() {
    // Skip the retry when no USB request is waiting.
    if (!has_deferred_storage_) {
        return;
    }
    // Try delivering the pending storage request again.
    if (writer_.request(deferred_storage_request_)) {
        // Mark deferred storage as empty.
        has_deferred_storage_ = false;
    }
}

// Derive the storage/button capability packet from current authoritative state.
void SystemController::publish_status() {
    using namespace phono::protocol;
    // Read an atomic snapshot.
    const bool healthy = error_code_.load() == 0;

    const bool mounted = (storage_flags_ & StorageMounted) != 0;

    StatusPacket status;

    status.storage_mounted = mounted;
    // Read an atomic snapshot.
    status.allow_record = mounted && audio_ready_.load() && healthy &&
        (storage_flags_ & StorageWritable) != 0 &&

        (storage_flags_ & StorageSpaceOk) != 0;
    // Read an atomic snapshot.
    status.allow_playback = mounted && audio_ready_.load() && healthy &&
        (storage_flags_ & StorageReadable) != 0 &&

        (storage_flags_ & StorageSpaceOk) != 0;
    // Read an atomic snapshot.
    status.error_code = static_cast<uint8_t>(error_code_.load());

    if (status.error_code == 0 && led_error_.load()) {
        status.error_code = static_cast<uint8_t>(Error::LedDriverError);
    }

    network_.sendStatus(status);
}

// Serialize transport, mode, gain, storage, session and diagnostic counters.
void SystemController::publish_state() {
    using namespace phono::protocol;

    unsigned mode;

    unsigned gain;
    // Keep the variables in this block local.
    {
        // Lock this shared object until the local scope ends, including an early return.
        if (pthread_mutex_lock(&configuration_mutex_) != 0) std::exit(EXIT_FAILURE);
        // Read an atomic snapshot.
        mode = mode_.load();
        // Read an atomic snapshot.
        gain = gain_.load();
        pthread_mutex_unlock(&configuration_mutex_);
    }

    State state;
    // Read an atomic snapshot.
    state.transport = transport_.load();

    state.filter = static_cast<uint8_t>(mode);

    state.gain = static_cast<uint8_t>(gain);

    state.storage_flags = storage_flags_;
    // Read an atomic snapshot.
    state.error_code = static_cast<uint8_t>(error_code_.load());

    if (state.error_code == 0 && led_error_.load()) {
        state.error_code = static_cast<uint8_t>(Error::LedDriverError);
    }
    // Read an atomic snapshot.
    state.active_session = active_session_.load();
    // Read an atomic snapshot.
    state.dropped_telemetry = dropped_telemetry_.load();
    // Read an atomic snapshot.
    state.recording_overruns = recording_overruns_.load();

    network_.queue_control(make_state_packet(state));
}

// Encode and queue the GUI command result for Network.
void SystemController::publish_command_result(
    phono::protocol::CommandType command, phono::protocol::Result result,
    uint32_t detail) {
    network_.queue_control(phono::protocol::make_command_result_packet({command, result, detail}));
}

// Write the current mode and recording LED mask.
void SystemController::update_leds() {
    // Write the complete target mask once; never erase the selected mode on STOP.
    uint8_t mask = 0;
    // Check the shared recording state.
    if (recording_.load()) mask = 0x08;

    const uint8_t mode_masks[] = {0x04, 0x01, 0x02};
    // Read an atomic snapshot.
    mask |= mode_masks[min(mode_.load(), 2U)];

    const bool ok = led_driver_.writeByte(mask);
    // Update the shared led error atomically.
    led_error_.store(!ok);
}

// Keep stable connection-scoped IDs for unchanged files, using filesystem identity.
// Update the stable connection-scoped file-ID registry from FileIO's scan.
void SystemController::handle_archive_result(const MainMessage& message) {
    // Clear the previous contents.
    archive_entries_.clear();
    for (const auto& identity : message.archive) {
        auto known = archive_id_by_name_.find(identity.basename);

        bool unchanged = false;

        if (known != archive_id_by_name_.end()) {
            const auto old = archive_by_id_.find(known->second);
            unchanged =
                old != archive_by_id_.end() &&
                old->second.device == identity.device &&
                old->second.inode == identity.inode &&
                old->second.size == identity.size &&
                old->second.modified_seconds == identity.modified_seconds &&
                old->second.modified_nanoseconds == identity.modified_nanoseconds;
        }

        uint32_t id = 0;

        if (unchanged) {
            id = known->second;

            archive_by_id_[id] = identity;

        } else {
            if (next_file_id_ == 0) {
                // Complete the pending operation.
                complete_operation(false, static_cast<uint8_t>(phono::protocol::Error::StaleFileId));
                return;
            }

            id = next_file_id_++;

            archive_id_by_name_[identity.basename] = id;

            archive_by_id_[id] = identity;
        }

        if (identity.basename.size() <=
                phono::protocol::kMaxBasenameBytes &&
            identity.basename.find_first_of("\t\r\n/\\") == string::npos) {
            // Append the item.
            archive_entries_.push_back({id, identity.basename});
        }
    }
    // Standard library sort calls compare_file_names for each comparison.
    // Sort the archive entries.
    sort(archive_entries_.begin(), archive_entries_.end(), compare_file_names);
    // Prepare a bounded page of IDs and names for the GUI archive.
    queue_archive_page(pending_.argument);
}

// Prepare a bounded page of IDs and names for the GUI archive.
void SystemController::queue_archive_page(uint32_t cursor) {
    using namespace phono::protocol;

    size_t start = 0;

    if (cursor != 0) {
        bool found = false;
        for (size_t i = 0; i < archive_entries_.size(); i++) {
            if (archive_entries_[i].id == cursor) {
                start = i + 1;

                found = true;
                break;
            }
        }

        if (!found) {
            // Complete the pending command.
            complete_operation(false, static_cast<uint8_t>(Error::StaleFileId));
            return;
        }
    }

    vector<FileEntry> page;

    size_t payload_size = string("next_cursor=4294967295\n").size();

    // Advance this index/counter for the next item.
    for (size_t i = start;
         i < archive_entries_.size() && page.size() < kMaxFileListEntries;
         ++i) {
        const auto& entry = archive_entries_[i];

        const auto entry_size =
            to_string(entry.id).size() + 1 + entry.basename.size() + 1;

        if (payload_size + entry_size > kMaxFileListPayloadBytes) break;
        // Append the item.
        page.push_back(entry);
        payload_size += entry_size;
    }

    const bool more = start + page.size() < archive_entries_.size();

    uint32_t next_cursor = 0;

    if (more && !page.empty()) next_cursor = page.back().id;
    // Catch failures from the operations in this block.
    try {
        network_.sendFileList(next_cursor, page);
        // Complete the pending command.
        complete_operation(true);
    // Handle the stated exception instead of continuing with an invalid result.
    } catch (const exception& error) {
        cerr << "Cannot serialize archive page: " << error.what() << '\n';
        // Complete the pending command.
        complete_operation(false, static_cast<uint8_t>(Error::ProtocolError));
    }
}

// Store the system error atomically.
void SystemController::set_error(uint8_t error_code) {
    // Update the shared error code atomically.
    error_code_.store(error_code);
}

// Request CPU 0 affinity and SCHED_OTHER priority 0 with nice 0.
void SystemController::set_main_thread_policy() {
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

    CPU_SET(0, &cpus);
    const int result =
        /* API: pthread_setaffinity_np
         * Documentation: https://man7.org/linux/man-pages/man3/pthread_setaffinity_np.3.html
         * Ask Linux to run this pthread on the CPUs in cpu_set_t. pthread_self identifies the current worker. Check the returned error number.
         */

        pthread_setaffinity_np(pthread_self(), sizeof(cpus), &cpus);
    if (result != 0) {
        cerr << "Main thread CPU affinity not set: " << strerror(result)
                  << '\n';
    }
}

// The same queue carries GUI commands and worker replies; kind tells them apart.
// Route MainMessage by kind to command handling or worker-result handling.
void SystemController::processMessage(const MainMessage& message) {
    // Dispatch messages of type GUI_COMMAND.
    if (message.kind == MessageKind::GUI_COMMAND) {
        // Validate a decoded GUI command and dispatch its named system operation.
        processCommand(message.command);
        return;
    }
    // Dispatch messages of type WORKER_ERROR.
    if (message.kind == MessageKind::WORKER_ERROR) {
        // Store the system error atomically.
        set_error(message.error_code);
    }
    // Match a worker result to the pending operation before committing system state.
    handleWorkerResult(message);
}

// Returns true when a notification was handled without a pending GUI operation.
// Handle unsolicited worker/connection events outside an active GUI transition.
bool SystemController::handle_notification(const MainMessage& message) {
    using namespace phono::protocol;
    // Handle the NETWORK_FAILED worker result.
    if (message.result_code == WorkerResultCode::NETWORK_FAILED) {
        // Check whether the worker reported an error.
        if (message.error_code != 0) set_error(message.error_code);
        // Update the shared running atomically.
        running.store(false);
        return true;
    }
    // Handle the NETWORK_STARTED worker result.
    if (message.result_code == WorkerResultCode::NETWORK_STARTED) {
        return true;
    }
    // Handle the CLIENT_CONNECTED worker result.
    if (message.result_code == WorkerResultCode::CLIENT_CONNECTED) {
        // Clear the previous contents.
        archive_by_id_.clear();
        // Clear the previous contents.
        archive_id_by_name_.clear();
        // Clear the previous contents.
        archive_entries_.clear();

        next_file_id_ = 1;
        // Queue the updated state for Network.
        broadcastStatus();
        return true;
    }
    // Handle the CLIENT_DISCONNECTED worker result.
    if (message.result_code == WorkerResultCode::CLIENT_DISCONNECTED) {
        // Clear the previous contents.
        archive_by_id_.clear();
        // Clear the previous contents.
        archive_id_by_name_.clear();
        // Clear the previous contents.
        archive_entries_.clear();
        return true;
    }
    // Handle the AUDIO_READY worker result.
    if (message.result_code == WorkerResultCode::AUDIO_READY) {
        // Update the shared audio ready atomically.
        audio_ready_.store(message.kind == MessageKind::WORKER_RESULT);
        // Update the shared audio init complete atomically.
        audio_init_complete_.store(true);
        // Check whether the worker completed successfully.
        if (message.error_code == 0) error_code_.store(0);
        // Check whether the worker reported an error.
        if (message.error_code != 0) {
            // Update the shared transport atomically.
            transport_.store(phono::protocol::Transport::Error);
        }
        // Queue the updated state for Network.
        broadcastStatus();
        return true;
    }

    if (message.result_code == WorkerResultCode::FILEIO_READY ||
        message.result_code == WorkerResultCode::STORAGE_CHANGED) {
        const auto changed = storage_flags_ != message.storage_flags;
        // Update the storage capability flags.
        storage_flags_ = message.storage_flags;
        const auto storage_usable =
            (storage_flags_ & (StorageMounted | StorageSpaceOk)) ==
                (StorageMounted | StorageSpaceOk) &&

            (storage_flags_ & (StorageReadable | StorageWritable)) != 0;
        const bool recovered =
            message.kind == MessageKind::WORKER_RESULT && storage_usable &&
            // Read an atomic snapshot.
            error_code_.load() ==
                static_cast<unsigned>(Error::StorageLost);

        if (recovered) {
            // Update the shared error code atomically.
            error_code_.store(0);

            if (transport_.load() == Transport::Error) {
                // Update the shared transport atomically.
                transport_.store(Transport::Live);
            }
            // Write the current mode and recording LED mask.
            update_leds();
        }

        if (changed || message.result_code == WorkerResultCode::FILEIO_READY ||
            message.kind == MessageKind::WORKER_ERROR || recovered) {
            // Queue the updated state for Network.
            broadcastStatus();
        }
        return true;
    }

    if (message.result_code == WorkerResultCode::PLAYBACK_FINISHED && !has_pending_operation_) {
        // Stop the consumer before FileIO closes/discards playback data.
        start_playback_cleanup(message.operation_id, false, message.error_code);
        return true;
    }

    // Read an atomic snapshot.
    if (message.result_code == WorkerResultCode::RECORD_CLOSED &&
        !has_pending_operation_ &&
        transport_.load() == Transport::Recording) {
        // Update the shared recording atomically.
        recording_.store(false);
        // Update the shared active session atomically.
        active_session_.store(0);

        if (message.operation_id == 0) {
            // Control request for the FileIO mailbox.
            FileIoManager::Request close_request;

            close_request.kind = FileIoManager::RequestKind::CLOSE_RECORD;
            // Attempt delivery to FileIO's one-slot control mailbox.
            request_file(close_request);
        }
        // Update the shared transport state.
        transport_.store(message.error_code == 0 ? Transport::Live : Transport::Error);
        // Write the current mode and recording LED mask.
        update_leds();
        // Check whether the worker reported an error.
        if (message.error_code != 0) set_error(message.error_code);
        // Queue the updated state for Network.
        broadcastStatus();
        return true;
    }
    return false;
}

// Failed operations still close files and restore capture where necessary.
// Keeping this separate makes the normal success path easier to follow.
// Fail the matching transition and coordinate any required cleanup.
void SystemController::handle_operation_error(const MainMessage& message) {
    using namespace phono::protocol;
    // Remember the operation error for the final reply.
    pending_.error_code = message.error_code;
    // Check whether the pending operation is StartPlayback.
    if (pending_.kind == OperationKind::StartPlayback) {
        // Handle the CAPTURE_RESUMED worker result.
        if (message.result_code == WorkerResultCode::CAPTURE_RESUMED) {
            // Mark AudioDSP's part as complete.
            pending_.audio_done = true;
            // Update the shared transport atomically.
            transport_.store(phono::protocol::Transport::Error);
            // Check whether FileIO has completed its part.
            if (pending_.file_done) {
                // Complete the pending command.
                complete_operation(false, pending_.error_code);
            }
            return;
        }
        // Handle the PLAYBACK_CLOSED worker result.
        if (message.result_code == WorkerResultCode::PLAYBACK_CLOSED) {
            // Mark FileIO's part as complete.
            pending_.file_done = true;
            // Update the shared transport atomically.
            transport_.store(Transport::Error);
            // Check whether AudioDSP has completed its part.
            if (pending_.audio_done) {
                // Complete the pending command.
                complete_operation(false, pending_.error_code);
            }
            return;
        }
        // Undo partial playback preparation and report the failure.
        fail_start_playback(message.error_code);
        return;
    }

    if (pending_.kind == OperationKind::StartRecording ||
        pending_.kind == OperationKind::StopRecording ||
        pending_.kind == OperationKind::ListArchive ||
        pending_.kind == OperationKind::DeleteRecording ||
        (pending_.kind == OperationKind::EjectStorage &&
         pending_.argument !=
             static_cast<uint32_t>(Transport::Playback))) {
        if (pending_.kind == OperationKind::StartRecording ||
            pending_.kind == OperationKind::StopRecording ||
            pending_.kind == OperationKind::EjectStorage) {
            // Update the shared recording atomically.
            recording_.store(false);
            // Update the shared active session atomically.
            active_session_.store(0);
            // Update the shared transport atomically.
            transport_.store(Transport::Live);
            // Write the current mode and recording LED mask.
            update_leds();
        }
        // Complete the pending command.
        complete_operation(false, message.error_code);
        return;
    }

    if (pending_.kind == OperationKind::EjectStorage &&
        pending_.argument ==
            static_cast<uint32_t>(Transport::Playback)) {
        // Handle the PLAYBACK_CLOSED worker result.
        if (message.result_code == WorkerResultCode::PLAYBACK_CLOSED) {
            // Mark FileIO's part as complete.
            pending_.file_done = true;

        } else if (message.result_code == WorkerResultCode::PLAYBACK_STOPPED ||
                   message.result_code ==
                       WorkerResultCode::PLAYBACK_FINISHED) {
            // Mark AudioDSP's part as complete.
            pending_.audio_done = true;

        } else if (message.result_code == WorkerResultCode::CAPTURE_RESUMED) {
            // Mark AudioDSP's part as complete.
            pending_.audio_done = true;

        } else {
            // Update the shared transport atomically.
            transport_.store(Transport::Error);
            // Complete the pending command.
            complete_operation(false, message.error_code);
            return;
        }

        if (pending_.stage == WorkflowStage::WaitingForWorkers && pending_.file_done && pending_.audio_done) {
            // Update the current workflow stage.
            pending_.stage = WorkflowStage::ResumingCapture;
            // Ask AudioDSP to reopen the live capture stream.
            if (!request_audio({AudioEngine::RequestKind::RESUME_CAPTURE, pending_.operation_id})) {
                // Update the shared transport atomically.
                transport_.store(Transport::Error);
                // Complete the pending operation.
                complete_operation(false, static_cast<uint8_t>(Error::Busy));
            }

        } else if (pending_.stage == WorkflowStage::ResumingCapture && pending_.file_done &&
                   pending_.audio_done) {
            // Update the shared transport atomically.
            transport_.store(Transport::Live);
            // Complete the pending command.
            complete_operation(false, pending_.error_code);
        }
        return;
    }
    // Check whether the pending operation is StopPlayback.
    if (pending_.kind == OperationKind::StopPlayback) {
        // Check the current workflow stage.
        if (pending_.stage == WorkflowStage::ResumingCapture) {
            // Handle the PLAYBACK_CLOSED worker result.
            if (message.result_code == WorkerResultCode::PLAYBACK_CLOSED) {
                // Mark FileIO's part as complete.
                pending_.file_done = true;

            } else if (message.result_code == WorkerResultCode::CAPTURE_RESUMED) {
                // Mark AudioDSP's part as complete.
                pending_.audio_done = true;
            }
            // Wait for both workers before continuing the operation.
            if (pending_.file_done && pending_.audio_done) {
                // Update the shared transport state.
                transport_.store(Transport::Error);
                // Complete the pending command.
                complete_operation(false, pending_.error_code);
            }
            return;
        }
        // Handle the PLAYBACK_CLOSED worker result.
        if (message.result_code == WorkerResultCode::PLAYBACK_CLOSED) {
            // Mark FileIO's part as complete.
            pending_.file_done = true;

        } else if (message.result_code == WorkerResultCode::PLAYBACK_STOPPED ||
                   message.result_code ==
                       WorkerResultCode::PLAYBACK_FINISHED) {
            // Mark AudioDSP's part as complete.
            pending_.audio_done = true;

        } else {
            // Update the shared transport atomically.
            transport_.store(Transport::Error);
            // Complete the pending command.
            complete_operation(false, message.error_code);
            return;
        }
        // Wait for both workers before continuing the operation.
        if (pending_.file_done && pending_.audio_done) {
            // Update the current workflow stage.
            pending_.stage = WorkflowStage::ResumingCapture;
            // Record that the next control request has been submitted.
            pending_.commit_requested = true;
            // Ask AudioDSP to reopen the live capture stream.
            if (!request_audio({AudioEngine::RequestKind::RESUME_CAPTURE, pending_.operation_id})) {
                // Update the shared transport atomically.
                transport_.store(Transport::Error);
                // Complete the pending operation.
                complete_operation(false, static_cast<uint8_t>(Error::Busy));
            }
        }
        return;
    }
}

// Advance recording open/close only after the matching FileIO result.
void SystemController::handle_recording_result(const MainMessage& message) {
    using namespace phono::protocol;
    switch (message.result_code) {
        // FileIO returned the recording-open result.
        case WorkerResultCode::OPEN_READY:

            if (pending_.kind != OperationKind::StartRecording) {
                return;
            }

            if (!recording_buffer_.begin_session()) {
                // Remember the operation error for the final reply.
                pending_.error_code = static_cast<uint8_t>(Error::Busy);
                // Control request for the FileIO mailbox.
                FileIoManager::Request close_request;

                close_request.kind = FileIoManager::RequestKind::CLOSE_RECORD;

                close_request.operation_id = pending_.operation_id;
                // Check whether FileIO accepted the request.
                if (!request_file(close_request)) {
                    // Update the shared transport atomically.
                    transport_.store(Transport::Error);
                    // Complete the pending command.
                    complete_operation(false, pending_.error_code);
                }
                return;
            }
            // Update the shared active session atomically.
            active_session_.store(pending_.argument);
            // Update the shared recording atomically.
            recording_.store(true);
            // Update the shared transport atomically.
            transport_.store(Transport::Recording);
            // Write the current mode and recording LED mask.
            update_leds();
            // Complete the pending command.
            complete_operation(true);
            return;
        // FileIO finalized the recording.
        case WorkerResultCode::RECORD_CLOSED:
            // Check whether the pending operation is StartRecording.
            if (pending_.kind == OperationKind::StartRecording) {
                // Update the shared recording atomically.
                recording_.store(false);
                // Update the shared active session atomically.
                active_session_.store(0);
                // Update the shared transport atomically.
                transport_.store(Transport::Live);
                // Write the current mode and recording LED mask.
                update_leds();
                // Complete the pending operation.
                // Convert to the explicitly stated numeric type for this API or record.
                complete_operation(false,
                                   pending_.error_code == 0
                                       ? static_cast<uint8_t>(Error::Busy)
                                       : pending_.error_code);
                return;
            }
            // Check whether the pending operation is EjectStorage.
            if (pending_.kind == OperationKind::EjectStorage) {
                // Check whether the worker reported an error.
                if (message.error_code != 0) {
                    // Update the shared transport atomically.
                    transport_.store(Transport::Live);
                    // Complete the pending command.
                    complete_operation(false, message.error_code);
                    return;
                }
                // Update the shared recording atomically.
                recording_.store(false);
                // Update the shared active session atomically.
                active_session_.store(0);
                // Control request for the FileIO mailbox.
                FileIoManager::Request eject_request;

                eject_request.kind = FileIoManager::RequestKind::EJECT;

                eject_request.operation_id = pending_.operation_id;
                // Update the current workflow stage.
                pending_.stage = WorkflowStage::EjectingStorage;
                // Try to submit the storage-eject request.
                if (!request_file(eject_request)) {
                    // Update the shared transport atomically.
                    transport_.store(Transport::Live);
                    // Complete the pending command.
                    complete_operation(false, static_cast<uint8_t>(Error::Busy));
                }
                return;
            }

            if (pending_.kind != OperationKind::StopRecording) {
                return;
            }
            // Update the shared recording atomically.
            recording_.store(false);
            // Update the shared active session atomically.
            active_session_.store(0);
            // Update the shared transport atomically.
            transport_.store(Transport::Live);
            // Write the current mode and recording LED mask.
            update_leds();
            // Complete the pending command.
            complete_operation(message.error_code == 0, message.error_code);
            return;
        // Handle values not matched by an earlier case.
        default:
            return;
    }
}

// FileIO and AudioDSP reply independently. Wait for both before the next stage.
// Advance playback preparation/stop through worker acknowledgements.
void SystemController::handle_playback_result(const MainMessage& message) {
    using namespace phono::protocol;
    switch (message.result_code) {
        // FileIO returned the playback preparation result.
        case WorkerResultCode::PLAYBACK_READY:
        // Capture suspension completed.
        case WorkerResultCode::CAPTURE_SUSPENDED:

            if (pending_.kind != OperationKind::StartPlayback || pending_.error_code != 0) return;
            // Handle the PLAYBACK_READY worker result.
            if (message.result_code == WorkerResultCode::PLAYBACK_READY) {
                // Mark FileIO's part as complete.
                pending_.file_done = true;

            } else {
                // Mark AudioDSP's part as complete.
                pending_.audio_done = true;
            }
            // Both workers must be ready before AudioDSP can start playback.
            if (pending_.file_done && pending_.audio_done && !pending_.commit_requested) {
                // Record that the next control request has been submitted.
                pending_.commit_requested = true;
                // Ask AudioDSP to start using the prepared playback buffer.
                if (!request_audio({AudioEngine::RequestKind::START_PLAYBACK, pending_.operation_id})) {
                    // Undo partial playback preparation and report the failure.
                    fail_start_playback(static_cast<uint8_t>(Error::Busy));
                }
            }
            return;
        // AudioDSP started playback.
        case WorkerResultCode::PLAYBACK_STARTED:

            if (pending_.kind != OperationKind::StartPlayback) {
                return;
            }
            // Update the shared transport atomically.
            transport_.store(Transport::Playback);
            // Complete the pending command.
            complete_operation(true);
            return;
        // FileIO closed the playback file.
        case WorkerResultCode::PLAYBACK_CLOSED:

            if (pending_.kind == OperationKind::StartPlayback && pending_.error_code != 0) {
                // Mark FileIO's part as complete.
                pending_.file_done = true;
                // Check whether AudioDSP has completed its part.
                if (pending_.audio_done) {
                    if (transport_.load() != Transport::Error) {
                        // Update the shared transport atomically.
                        transport_.store(Transport::Live);
                    }
                    // Complete the pending command.
                    complete_operation(false, pending_.error_code);
                }
                return;
            }
            // Check whether the pending operation is EjectStorage.
            if (pending_.kind == OperationKind::EjectStorage) {
                if (pending_.stage != WorkflowStage::WaitingForWorkers) {
                    return;
                }
                // Mark FileIO's part as complete.
                pending_.file_done = true;
                // Check whether AudioDSP has completed its part.
                if (pending_.audio_done) {
                    // Update the current workflow stage.
                    pending_.stage = WorkflowStage::ResumingCapture;
                    // Ask AudioDSP to reopen the live capture stream.
                    if (!request_audio({AudioEngine::RequestKind::RESUME_CAPTURE, pending_.operation_id})) {
                        // Update the shared transport atomically.
                        transport_.store(Transport::Live);
                        // Complete the pending operation.
                        complete_operation(false, static_cast<uint8_t>(Error::Busy));
                    }
                }
                return;
            }

            if (pending_.kind != OperationKind::StopPlayback) {
                return;
            }
            // Mark FileIO's part as complete.
            pending_.file_done = true;
            // Check the current workflow stage.
            if (pending_.stage == WorkflowStage::ResumingCapture) {
                // Check whether AudioDSP has completed its part.
                if (pending_.audio_done) {
                    // Update the shared transport state.
                    transport_.store(pending_.error_code == 0 ? Transport::Live : Transport::Error);
                    // Complete the pending operation.
                    complete_operation(pending_.error_code == 0, pending_.error_code);
                }
                return;
            }

            if (pending_.audio_done && !pending_.commit_requested) {
                // Record that the next control request has been submitted.
                pending_.commit_requested = true;
                // Update the current workflow stage.
                pending_.stage = WorkflowStage::ResumingCapture;
                // Ask AudioDSP to reopen the live capture stream.
                if (!request_audio({AudioEngine::RequestKind::RESUME_CAPTURE, pending_.operation_id})) {
                    // Update the shared transport atomically.
                    transport_.store(Transport::Error);
                    // Complete the pending operation.
                    complete_operation(false, static_cast<uint8_t>(Error::Busy));
                }
            }
            return;
        // AudioDSP stopped playback.
        case WorkerResultCode::PLAYBACK_STOPPED:
            // Check whether the pending operation is EjectStorage.
            if (pending_.kind == OperationKind::EjectStorage) {
                if (pending_.stage != WorkflowStage::WaitingForWorkers) {
                    return;
                }
                // Mark AudioDSP's part as complete.
                pending_.audio_done = true;
                // Check whether FileIO has completed its part.
                if (pending_.file_done) {
                    // Update the current workflow stage.
                    pending_.stage = WorkflowStage::ResumingCapture;
                    // Ask AudioDSP to reopen the live capture stream.
                    if (!request_audio({AudioEngine::RequestKind::RESUME_CAPTURE, pending_.operation_id})) {
                        // Update the shared transport atomically.
                        transport_.store(Transport::Live);
                        // Complete the pending operation.
                        complete_operation(false, static_cast<uint8_t>(Error::Busy));
                    }
                }
                return;
            }

            if (pending_.kind != OperationKind::StopPlayback) {
                return;
            }

            if (pending_.stage != WorkflowStage::WaitingForWorkers) {
                return;
            }
            // Mark AudioDSP's part as complete.
            pending_.audio_done = true;

            if (pending_.file_done && !pending_.commit_requested) {
                // Record that the next control request has been submitted.
                pending_.commit_requested = true;
                // Update the current workflow stage.
                pending_.stage = WorkflowStage::ResumingCapture;
                // Ask AudioDSP to reopen the live capture stream.
                if (!request_audio({AudioEngine::RequestKind::RESUME_CAPTURE, pending_.operation_id})) {
                    // Update the shared transport atomically.
                    transport_.store(Transport::Error);
                    // Complete the pending operation.
                    complete_operation(false, static_cast<uint8_t>(Error::Busy));
                }
            }
            return;
        // AudioDSP reached playback completion or a playback error.
        case WorkerResultCode::PLAYBACK_FINISHED:

            if (pending_.kind == OperationKind::EjectStorage &&
                pending_.argument ==
                    static_cast<uint32_t>(Transport::Playback) &&
                pending_.stage == WorkflowStage::WaitingForWorkers) {
                // Mark AudioDSP's part as complete.
                pending_.audio_done = true;
                // Check whether FileIO has completed its part.
                if (pending_.file_done) {
                    // Update the current workflow stage.
                    pending_.stage = WorkflowStage::ResumingCapture;
                    // Ask AudioDSP to reopen the live capture stream.
                    if (!request_audio({AudioEngine::RequestKind::RESUME_CAPTURE, pending_.operation_id})) {
                        // Update the shared transport atomically.
                        transport_.store(Transport::Error);
                        // Complete the pending operation.
                        complete_operation(false, static_cast<uint8_t>(Error::Busy));
                    }
                }
                return;
            }

            if (pending_.kind == OperationKind::StopPlayback &&
                pending_.stage == WorkflowStage::WaitingForWorkers) {
                // Mark AudioDSP's part as complete.
                pending_.audio_done = true;

                if (pending_.file_done && !pending_.commit_requested) {
                    // Record that the next control request has been submitted.
                    pending_.commit_requested = true;
                    // Update the current workflow stage.
                    pending_.stage = WorkflowStage::ResumingCapture;
                    // Ask AudioDSP to reopen the live capture stream.
                    if (!request_audio({AudioEngine::RequestKind::RESUME_CAPTURE, pending_.operation_id})) {
                        // Update the shared transport atomically.
                        transport_.store(Transport::Error);
                        // Complete the pending operation.
                        complete_operation(false, static_cast<uint8_t>(Error::Busy));
                    }
                }
                return;
            }
            return;
        // Live capture resumption completed.
        case WorkerResultCode::CAPTURE_RESUMED:

            if (pending_.kind == OperationKind::StartPlayback && pending_.error_code != 0) {
                // Mark AudioDSP's part as complete.
                pending_.audio_done = true;
                // Check whether FileIO has completed its part.
                if (pending_.file_done) {
                    if (transport_.load() != Transport::Error) {
                        // Update the shared transport atomically.
                        transport_.store(Transport::Live);
                    }
                    // Complete the pending command.
                    complete_operation(false, pending_.error_code);
                }
                return;
            }
            // Check whether the pending operation is EjectStorage.
            if (pending_.kind == OperationKind::EjectStorage) {
                if (pending_.error_code != 0) {
                    // Update the shared transport atomically.
                    transport_.store(Transport::Live);
                    // Complete the pending command.
                    complete_operation(false, pending_.error_code);
                    return;
                }
                // Control request for the FileIO mailbox.
                FileIoManager::Request eject_request;

                eject_request.kind = FileIoManager::RequestKind::EJECT;

                eject_request.operation_id = pending_.operation_id;
                // Update the current workflow stage.
                pending_.stage = WorkflowStage::EjectingStorage;
                // Try to submit the storage-eject request.
                if (!request_file(eject_request)) {
                    // Update the shared transport atomically.
                    transport_.store(Transport::Live);
                    // Complete the pending command.
                    complete_operation(false, static_cast<uint8_t>(Error::Busy));
                }
                return;
            }
            // Check whether the pending operation is StopPlayback.
            if (pending_.kind == OperationKind::StopPlayback) {
                if (pending_.stage != WorkflowStage::ResumingCapture) {
                    return;
                }
                // Mark AudioDSP's part as complete.
                pending_.audio_done = true;
                // Check whether FileIO has completed its part.
                if (pending_.file_done) {
                    // Update the shared transport state.
                    transport_.store(pending_.error_code == 0 ? Transport::Live : Transport::Error);
                    // Complete the pending operation.
                    complete_operation(pending_.error_code == 0, pending_.error_code);
                }
                return;
            }
            return;
        // Handle values not matched by an earlier case.
        default:
            return;
    }
}

// Clear the pending request and send its final result, capabilities and state to the GUI.
// Complete the pending command.
void SystemController::complete_operation(bool success, uint8_t error_code) {
    if (!has_pending_operation_) {
        return;
    }

    const auto operation = pending_;
    // Clear the pending operation.
    has_pending_operation_ = false;

    if (!success && error_code != 0) set_error(error_code);

    if (operation.report_result) {
        if (success) {
            // Queue a result for the GUI command.
            publish_command_result(operation.command, phono::protocol::Result::Completed, 0);

        } else {
            // Queue a result for the GUI command.
            publish_command_result(operation.command, phono::protocol::Result::Failed, error_code);
        }
    }
    // Queue the updated state for Network.
    broadcastStatus();
}

// EOF uses the same asynchronous close/resume coordination as an explicit stop.
void SystemController::start_playback_cleanup(uint32_t operation_id, bool report_result, uint8_t error_code) {
    // Check whether another operation is still pending.
    if (has_pending_operation_) {
        return;
    }

    pending_ = PendingOperation{};
    // Store the kind of operation being tracked.
    pending_.kind = OperationKind::StopPlayback;

    pending_.command = phono::protocol::CommandType::STOP_PLAYBACK;
    // Store the operation ID used to correlate worker results.
    pending_.operation_id = operation_id;
    // Remember the operation error for the final reply.
    pending_.error_code = error_code;
    // Remember whether the GUI expects a command result.
    pending_.report_result = report_result;
    // Record that the next control request has been submitted.
    pending_.commit_requested = true;
    // Update the current workflow stage.
    pending_.stage = WorkflowStage::ResumingCapture;
    // Mark pending operation as available.
    has_pending_operation_ = true;
    // Update the shared transport atomically.
    transport_.store(phono::protocol::Transport::Stopping);
    // Control request for the FileIO mailbox.
    FileIoManager::Request file_request;
    // Select the FileIO control operation.
    file_request.kind = FileIoManager::RequestKind::STOP_PLAYBACK;
    // Attach the operation ID to the FileIO request.
    file_request.operation_id = operation_id;
    // Check whether the FileIO mailbox accepted the request.
    if (!request_file(file_request)) {
        // Mark FileIO's part as complete.
        pending_.file_done = true;
        // Remember the operation error for the final reply.
        pending_.error_code = static_cast<uint8_t>(phono::protocol::Error::Busy);
        // Update the shared transport atomically.
        transport_.store(phono::protocol::Transport::Error);
    }
    // Ask AudioDSP to reopen the live capture stream.
    if (!request_audio({AudioEngine::RequestKind::RESUME_CAPTURE, operation_id})) {
        // Mark AudioDSP's part as complete.
        pending_.audio_done = true;
        // Remember the operation error for the final reply.
        pending_.error_code = static_cast<uint8_t>(phono::protocol::Error::Busy);
        // Update the shared transport atomically.
        transport_.store(phono::protocol::Transport::Error);
    }
    // Wait for both workers before continuing the operation.
    if (pending_.file_done && pending_.audio_done) {
        // Complete the pending command.
        complete_operation(false, pending_.error_code);
    }
}

// Undo partial playback preparation and report the failure.
void SystemController::fail_start_playback(uint8_t error_code) {
    // Check that a worker result belongs to a pending operation.
    if (!has_pending_operation_ || pending_.kind != OperationKind::StartPlayback) {
        return;
    }
    // Remember the operation error for the final reply.
    pending_.error_code = error_code;
    // Record that the next control request has been submitted.
    pending_.commit_requested = true;
    // Mark FileIO's part as complete.
    pending_.file_done = false;
    // Mark AudioDSP's part as complete.
    pending_.audio_done = false;

    // Control request for the FileIO mailbox.
    FileIoManager::Request stop_request;

    stop_request.kind = FileIoManager::RequestKind::STOP_PLAYBACK;

    stop_request.operation_id = pending_.operation_id;
    // Try to submit the FileIO stop request.
    if (!request_file(stop_request)) {
        // Mark FileIO's part as complete.
        pending_.file_done = true;
        // Update the shared transport atomically.
        transport_.store(phono::protocol::Transport::Error);
    }
    // Ask AudioDSP to reopen the live capture stream.
    if (!request_audio({AudioEngine::RequestKind::RESUME_CAPTURE, pending_.operation_id})) {
        // Mark AudioDSP's part as complete.
        pending_.audio_done = true;
        // Update the shared transport atomically.
        transport_.store(phono::protocol::Transport::Error);
    }
    // Wait for both workers before continuing the operation.
    if (pending_.file_done && pending_.audio_done) {
        // Complete the pending command.
        complete_operation(false, pending_.error_code);
    }
}

// sort() needs a comparison function. This keeps the callback explicit and named.
static bool compare_file_names(const phono::protocol::FileEntry& first,
                               const phono::protocol::FileEntry& second) {
    return first.basename < second.basename;
}

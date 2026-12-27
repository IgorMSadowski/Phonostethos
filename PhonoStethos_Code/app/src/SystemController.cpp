/**
 * SystemController.cpp - implements th_Main: validation, worker coordination, authoritative state and LED masks.
 *
 * CONNECTIONS: SystemController.h declares the coordinator and owned objects; SystemController.cpp implements it. main.cpp starts it. It owns both sample buffers, all three managers and the DSP/LED objects, and handles worker results without blocking on worker I/O.
 *
 * FUNCTIONS:
 * Main methods are listed first; private helpers are implemented at the end.
 * - SystemController(): connect the owned resources/references used by this class.
 * - ~SystemController(): release this object's resources after its users have stopped.
 * - initSystem(): prepare shared resources, create the three worker pthreads and check audio readiness.
 * - run(): execute this class's thread loop in the order shown in its flowchart.
 * - processCommand(): validate a decoded GUI command and dispatch its named system operation.
 * - handleWorkerResult(): match a worker result to the pending operation before committing system state.
 * - setMode(): publish the selected filter mode under the configuration mutex.
 * - setGain(): publish a validated gain code; AudioDSP converts it to a multiplier.
 * - startRecording(): ask FileIO to open a new WAV and keep recording disabled until OPEN_READY.
 * - stopRecording(): close the producer gate and let FileIO drain and finalize the recording.
 * - startPlayback(): resolve a file ID and coordinate capture suspension and WAV prefill.
 * - stopPlayback(): coordinate playback stop, file closure and return to microphone capture.
 * - deleteRecording(): resolve the selected file ID and request deletion in FileIO.
 * - listFiles(): request an archive scan or queue the requested page of an existing scan.
 * - ejectStorage(): synchronize and unmount storage in FileIO, or request that operation from Main.
 * - initUdevMonitor(): subscribe to Linux block-device events and obtain the monitor descriptor.
 * - checkUsbEvents(): poll udev without blocking and retain storage requests for FileIO.
 * - broadcastStatus(): queue capability and State snapshots for Network rather than writing a socket.
 * - generateFilename(): build a mode/date/time/counter WAV name without overwriting an existing file.
 * - stop(): request teardown and join workers before destroying their shared resources.
 * - begin_operation(): allocate a correlation ID and remember the accepted command in Main.
 * - request_file(): attempt delivery to FileIO's one-slot control mailbox.
 * - queue_file_request(): deliver a FileIO request or retain it in Main for a later retry.
 * - request_audio(): attempt delivery to AudioDSP's one-slot control mailbox.
 * - dispatch_deferred_operation_request(): retry Main's retained operation when the FileIO mailbox becomes free.
 * - dispatch_deferred_mount(): retry Main's retained storage-device request when FileIO can accept it.
 * - publish_status(): derive the storage/button capability packet from current authoritative state.
 * - publish_state(): serialize transport, mode, gain, storage, session and diagnostic counters.
 * - publish_command_result(): queue a final or pending acknowledgement for the GUI command.
 * - update_leds(): build and write the complete mode-plus-recording mask from Main's acknowledged state.
 * - handle_archive_result(): update the stable connection-scoped file-ID registry from FileIO's scan.
 * - queue_archive_page(): prepare a bounded page of IDs and names for the GUI archive.
 * - set_error(): publish the current system error code atomically.
 * - set_main_thread_policy(): request CPU 0 affinity and SCHED_OTHER priority 0 with nice 0.
 * - processMessage(): route MainMessage by kind to command handling or worker-result handling.
 * - handle_notification(): handle unsolicited worker/connection events outside an active GUI transition.
 * - handle_operation_error(): fail the matching transition and coordinate any required cleanup.
 * - handle_recording_result(): advance recording open/close only after the matching FileIO result.
 * - handle_playback_result(): advance playback preparation/stop through worker acknowledgements.
 * - complete_operation(): publish the final command result and clear Main's pending context.
 * - start_playback_cleanup(): stop the consumer before FileIO closes/discards playback data.
 * - fail_start_playback(): undo partial playback preparation and report the failure.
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
// libudev contexts, device properties, enumeration and hotplug monitoring:
// https://www.freedesktop.org/software/systemd/man/latest/libudev.html
// These links document external library/OS APIs; project class methods are
// implemented in the corresponding project headers and source files.


// Include the SystemController class/types used here; implements th_Main: validation, worker coordination, authoritative state and LED masks.
#include "phonostethos/SystemController.h"

// Include the protocol class/types used here; defines and validates the client/server binary protocol.
#include "phonostethos/protocol.h"

// Include Linux device enumeration and hotplug event monitoring.
#include <libudev.h>

// Include min/max, copying, sorting and other standard algorithms used in this file.
#include <algorithm>
// Include errno and named system-call error codes.
#include <cerrno>
// Include C-style file/console formatting used by this file.
#include <cstdio>
// Include exit() and EXIT_FAILURE for an unrecoverable lock error.
#include <cstdlib>
// Include calendar time for recording filenames.
#include <ctime>
// Include console diagnostics and test results.
#include <iostream>
// Include bounded descriptor-readiness checks for sockets and udev.
#include <poll.h>
// Include POSIX thread creation, mutexes and condition-variable APIs.
#include <pthread.h>
// Include CPU affinity masks and Linux scheduling policies/priorities.
#include <sched.h>
// Include Linux nice-value control, distinct from real-time scheduler priority.
#include <sys/resource.h>
// Include byte copying/comparison and readable system-error strings.
#include <cstring>

// Allow the names in this namespace without repeating its prefix.
using namespace std;

// Defined with the helpers below.
static bool compare_file_names(const phono::protocol::FileEntry& first,
                               const phono::protocol::FileEntry& second);

// ==================== OBJECT SETUP ====================

// WIRING: pass the SAME queue/buffer objects by reference to all their users.
// writer_ owns its FileIO mailbox; audio_ owns its AudioDSP mailbox;
// network_ owns ControlReplyQueue. See the communication map in the class header.
// Construct Main's objects and connect the shared queue/buffer references below.
SystemController::SystemController(const Options& options)
    : options_(options),
      // Call led_driver_ with the arguments shown here.
      led_driver_(options.led_device),
      // Call writer_ with the arguments shown here.
      writer_(options, command_queue_, recording_buffer_, playback_buffer_),
      // Call audio_ with the arguments shown here.
      // Protect the mode/gain pair while Main publishes and AudioDSP copies it.
      // Count visualization updates skipped when the channel is busy or disconnected.
      audio_(options, dsp_processor_, mode_, gain_, recording_, error_code_,
             command_queue_, data_queue_, configuration_mutex_,
             recording_buffer_, playback_buffer_, dropped_telemetry_,
             recording_overruns_),
      // Call network_ with the arguments shown here.
      network_(options, command_queue_, data_queue_) {
    // Initialize one pthread mutex and reject initialization failure.
    if (pthread_mutex_init(&configuration_mutex_, nullptr) != 0) std::exit(EXIT_FAILURE);
}

// Stop/join all workers before releasing the configuration mutex.
SystemController::~SystemController() {
    // Request teardown and join workers before destroying their shared resources.
    stop();
    // Release this initialized mutex after its users have stopped.
    pthread_mutex_destroy(&configuration_mutex_);
}

// ==================== MAIN METHODS - REPORT ORDER ====================

// Prepare shared resources first; only then create the three worker pthreads.
// FLOWCHART: Boot -> prepare devices/buffers/FFTW -> start worker threads.
// Prepare shared resources, create the three worker pthreads and check audio readiness.
bool SystemController::initSystem() {
    // Test the condition initialized_.
    if (initialized_) {
        // Report success, readiness or an available result to the caller.
        return true;
    }
    // Request CPU 0 affinity and SCHED_OTHER priority 0 with nice 0.
    set_main_thread_policy();
    // Test the condition !initUdevMonitor().
    if (!initUdevMonitor()) {
        // Report failure or no available item to the caller.
        return false;
    }
    // Test the condition !led_driver_.openDriver().
    if (!led_driver_.openDriver()) {
        // Update the shared led error value atomically.
        led_error_.store(true);
        // Print the diagnostic or test result for the operator.
        cerr << "LED status outputs are unavailable; continuing without LEDs\n";
    }
    // Build and write the complete mode-plus-recording mask from Main's acknowledged state.
    update_leds();
    // FFTW planning belongs to startup: no worker may execute an unfinished plan.
    // Test the condition !dsp_processor_.initialize().
    if (!dsp_processor_.initialize()) {
        // Print the diagnostic or test result for the operator.
        cerr << "Cannot prepare the FFTW plan\n";
        // Publish the current system error code atomically.
        set_error(static_cast<uint8_t>(phono::protocol::Error::DspError));
        // Report failure or no available item to the caller.
        return false;
    }
    // Test the condition !audio_.start() || !writer_.start().
    if (!audio_.start() || !writer_.start()) {
        // Report failure or no available item to the caller.
        return false;
    }

    // Initialize deadline to chrono::steady_clock::now() + chrono::seconds(5).
    const auto deadline = chrono::steady_clock::now() + chrono::seconds(5);
    // Repeat this block while its condition remains true; recheck shared state on each pass.
    while (!audio_init_complete_.load() && chrono::steady_clock::now() < deadline) {
        // Declare message for this operation.
        MainMessage message;
        // Test the condition command_queue_.dequeue(message, chrono::milliseconds(10)).
        if (command_queue_.dequeue(message, chrono::milliseconds(10))) {
            // Route MainMessage by kind to command handling or worker-result handling.
            processMessage(message);
        }
    }
    // Test the condition !audio_ready_.load().
    if (!audio_ready_.load()) {
        // Print the diagnostic or test result for the operator.
        cerr << "Audio initialization did not complete before timeout\n";
        // Publish the current system error code atomically.
        set_error(static_cast<uint8_t>(phono::protocol::Error::MicLost));
    }
    // Call network_.start with the arguments shown here.
    network_.start();
    // Set initialized to true.
    initialized_ = true;
    // Set next storage check to chrono::steady_clock::now().
    next_storage_check_ = chrono::steady_clock::now();
    // Report success, readiness or an available result to the caller.
    return true;
}

// Main coordinates operations. The queue lock is released before any handler runs.
// FLOWCHART: th_Main -> dequeue MainMessage -> dispatch -> check USB events.
// Execute this class's thread loop in the order shown in its flowchart.
void SystemController::run() {
    // Test the condition !initialized_ && !initSystem().
    if (!initialized_ && !initSystem()) {
        return;
    }
    // Repeat this block while its condition remains true; recheck shared state on each pass.
    while (running.load() && !stopping_) {
        // QUEUE RECEIVE: Main takes one command/result from command_queue_.
        // dequeue() waits on the queue condition if empty and unlocks on return.
        // Declare message for this operation.
        MainMessage message;
        // Test the condition command_queue_.dequeue(message, chrono::milliseconds(10)).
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
        // Initialize now to chrono::steady_clock::now().
        const auto now = chrono::steady_clock::now();
        // Test the condition now >= next_storage_check_ && !has_deferred_storage_ &&.
        if (now >= next_storage_check_ && !has_deferred_storage_ && !has_pending_operation_) {
            // Declare request for this operation.
            FileIoManager::Request request;
            // Set request.kind to FileIoManager::RequestKind::REFRESH_STORAGE.
            request.kind = FileIoManager::RequestKind::REFRESH_STORAGE;
            // Attempt to copy this control request into the worker mailbox; execution happens in that worker.
            writer_.request(request);
            // Set next storage check to now + chrono::milliseconds(250).
            next_storage_check_ = now + chrono::milliseconds(250);
        }
    }
    // Request teardown and join workers before destroying their shared resources.
    stop();
}

// Reject invalid/conflicting requests before calling the named diagram operation.
// FLOWCHART: thMain_PROCESS -> cmd.cmd_type decision and its command boxes.
// Declare request for this operation.
void SystemController::processCommand(const phono::protocol::CommandPacket& request) {
    // Allow the names in this namespace without repeating its prefix.
    using namespace phono::protocol;
    // Initialize command to request.cmd_type.
    const auto command = request.cmd_type;
    // Test the condition !valid_command_value(request).
    if (!valid_command_value(request)) {
        // Call publish_command_result with the arguments shown here.
        publish_command_result(command, Result::Rejected, static_cast<uint32_t>(Error::InvalidArgument));
        return;
    }
    // Test the condition has_pending_operation_.
    if (has_pending_operation_) {
        // Call publish_command_result with the arguments shown here.
        publish_command_result(command, Result::Rejected, static_cast<uint32_t>(Error::Busy));
        return;
    }

    // Choose one branch from the supplied command/state value.
    switch (command) {
        // Handle the CommandType::SET_MODE choice in this switch.
        case CommandType::SET_MODE:
            // Publish the selected filter mode under the configuration mutex.
            setMode(static_cast<FilterMode>(request.value));
            return;
        // Handle the CommandType::SET_GAIN choice in this switch.
        case CommandType::SET_GAIN:
            // Publish a validated gain code; AudioDSP converts it to a multiplier.
            setGain(static_cast<int>(request.value));
            return;
        // Handle the CommandType::START_REC choice in this switch.
        case CommandType::START_REC:
            // Ask FileIO to open a new WAV and keep recording disabled until OPEN_READY.
            startRecording();
            return;
        // Handle the CommandType::STOP_REC choice in this switch.
        case CommandType::STOP_REC:
            // Close the producer gate and let FileIO drain and finalize the recording.
            stopRecording();
            return;
        // Handle the CommandType::PLAY_AUDIO choice in this switch.
        case CommandType::PLAY_AUDIO:
            // Resolve a file ID and coordinate capture suspension and WAV prefill.
            startPlayback(request.value);
            return;
        // Handle the CommandType::STOP_PLAYBACK choice in this switch.
        case CommandType::STOP_PLAYBACK:
            // Coordinate playback stop, file closure and return to microphone capture.
            stopPlayback();
            return;
        // Handle the CommandType::EJECT_USB choice in this switch.
        case CommandType::EJECT_USB:
            // Synchronize and unmount storage in FileIO, or request that operation from Main.
            ejectStorage();
            return;
        // Handle the CommandType::GET_ARCHIVE choice in this switch.
        case CommandType::GET_ARCHIVE:
            // Request an archive scan or queue the requested page of an existing scan.
            listFiles(request.value);
            return;
        // Handle the CommandType::DELETE_RECORDING choice in this switch.
        case CommandType::DELETE_RECORDING:
            // Resolve the selected file ID and request deletion in FileIO.
            deleteRecording(request.value);
            return;
    }
}

// Each result advances one pending transition. operation_id rejects replies from older work.

// FLOWCHART: thMain_PROCESS -> WORKER_RESULT / WORKER_ERROR.
// First handle general notifications, then match the current operation ID.
// Match a worker result to the pending operation before committing system state.
void SystemController::handleWorkerResult(const MainMessage& message) {
    // Allow the names in this namespace without repeating its prefix.
    using namespace phono::protocol;
    // Test the condition handle_notification(message).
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
    // Test the condition !has_pending_operation_ ||.
    if (!has_pending_operation_ ||
        (pending_.operation_id != message.operation_id && !playback_completion_matches_pending)) {
        return;
    }
    // Test the condition message.error_code != 0.
    if (message.error_code != 0) {
        // Fail the matching transition and coordinate any required cleanup.
        handle_operation_error(message);
        return;
    }

    // Choose one branch from the supplied command/state value.
    switch (message.result_code) {
        // Handle the WorkerResultCode::OPEN_READY choice in this switch.
        case WorkerResultCode::OPEN_READY:
        // Handle the WorkerResultCode::RECORD_CLOSED choice in this switch.
        case WorkerResultCode::RECORD_CLOSED:
            // Advance recording open/close only after the matching FileIO result.
            handle_recording_result(message);
            return;
        // Handle the WorkerResultCode::PLAYBACK_READY choice in this switch.
        case WorkerResultCode::PLAYBACK_READY:
        // Handle the WorkerResultCode::CAPTURE_SUSPENDED choice in this switch.
        case WorkerResultCode::CAPTURE_SUSPENDED:
        // Handle the WorkerResultCode::PLAYBACK_STARTED choice in this switch.
        case WorkerResultCode::PLAYBACK_STARTED:
        // Handle the WorkerResultCode::PLAYBACK_CLOSED choice in this switch.
        case WorkerResultCode::PLAYBACK_CLOSED:
        // Handle the WorkerResultCode::PLAYBACK_STOPPED choice in this switch.
        case WorkerResultCode::PLAYBACK_STOPPED:
        // Handle the WorkerResultCode::PLAYBACK_FINISHED choice in this switch.
        case WorkerResultCode::PLAYBACK_FINISHED:
        // Handle the WorkerResultCode::CAPTURE_RESUMED choice in this switch.
        case WorkerResultCode::CAPTURE_RESUMED:
            // Advance playback preparation/stop through worker acknowledgements.
            handle_playback_result(message);
            return;
        // Handle the WorkerResultCode::ARCHIVE_READY choice in this switch.
        case WorkerResultCode::ARCHIVE_READY:
            // Test the condition pending_.kind == OperationKind::ListArchive.
            if (pending_.kind == OperationKind::ListArchive) {
                // Update the stable connection-scoped file-ID registry from FileIO's scan.
                handle_archive_result(message);
            }
            return;
        // Handle the WorkerResultCode::RECORDING_DELETED choice in this switch.
        case WorkerResultCode::RECORDING_DELETED:
            // Test the condition pending_.kind != OperationKind::DeleteRecording.
            if (pending_.kind != OperationKind::DeleteRecording) {
                return;
            }
            // Publish the final command result and clear Main's pending context.
            complete_operation(message.error_code == 0, message.error_code);
            return;
        // Handle the WorkerResultCode::STORAGE_EJECTED choice in this switch.
        case WorkerResultCode::STORAGE_EJECTED:
            // Test the condition pending_.kind != OperationKind::EjectStorage.
            if (pending_.kind != OperationKind::EjectStorage) {
                return;
            }
            // Test the condition message.error_code == 0. If true, set storage flags to 0.
            if (message.error_code == 0) storage_flags_ = 0;
            // Update the shared transport value atomically.
            transport_.store(Transport::Live);
            // Publish the final command result and clear Main's pending context.
            complete_operation(message.error_code == 0, message.error_code);
            return;
        // Handle the WorkerResultCode::AUDIO_READY choice in this switch.
        case WorkerResultCode::AUDIO_READY:
        // Handle the WorkerResultCode::FILEIO_READY choice in this switch.
        case WorkerResultCode::FILEIO_READY:
        // Handle the WorkerResultCode::STORAGE_CHANGED choice in this switch.
        case WorkerResultCode::STORAGE_CHANGED:
        // Handle the WorkerResultCode::NETWORK_STARTED choice in this switch.
        case WorkerResultCode::NETWORK_STARTED:
        // Handle the WorkerResultCode::NETWORK_FAILED choice in this switch.
        case WorkerResultCode::NETWORK_FAILED:
        // Handle the WorkerResultCode::CLIENT_CONNECTED choice in this switch.
        case WorkerResultCode::CLIENT_CONNECTED:
        // Handle the WorkerResultCode::CLIENT_DISCONNECTED choice in this switch.
        case WorkerResultCode::CLIENT_DISCONNECTED:
            return;
    }
}

// Publish the selected filter mode under the configuration mutex.
void SystemController::setMode(FilterMode mode) {
    // Allow the names in this namespace without repeating its prefix.
    using namespace phono::protocol;
    // Initialize command to CommandType::SET_MODE.
    const auto command = CommandType::SET_MODE;
    // Keep the variables in this block local.
    {
        // Lock this shared object until the local scope ends, including an early return.
        if (pthread_mutex_lock(&configuration_mutex_) != 0) std::exit(EXIT_FAILURE);
        // Update the shared mode value atomically.
        mode_.store(static_cast<unsigned>(mode));
        pthread_mutex_unlock(&configuration_mutex_);
    }
    // Build and write the complete mode-plus-recording mask from Main's acknowledged state.
    update_leds();
    // Queue capability and State snapshots for Network rather than writing a socket.
    broadcastStatus();
    // Queue a final or pending acknowledgement for the GUI command.
    publish_command_result(command, Result::Completed, 0);
}

// Publish a validated gain code; AudioDSP converts it to a multiplier.
void SystemController::setGain(int gain) {
    // Allow the names in this namespace without repeating its prefix.
    using namespace phono::protocol;
    // Initialize command to CommandType::SET_GAIN.
    const auto command = CommandType::SET_GAIN;
    // Keep the variables in this block local.
    {
        // Lock this shared object until the local scope ends, including an early return.
        if (pthread_mutex_lock(&configuration_mutex_) != 0) std::exit(EXIT_FAILURE);
        // Update the shared gain value atomically.
        gain_.store(static_cast<unsigned>(gain));
        pthread_mutex_unlock(&configuration_mutex_);
    }
    // Queue capability and State snapshots for Network rather than writing a socket.
    broadcastStatus();
    // Queue a final or pending acknowledgement for the GUI command.
    publish_command_result(command, Result::Completed, 0);
}

// Ask FileIO to open the WAV. Recording starts only after OPEN_READY arrives.
// Ask FileIO to open a new WAV and keep recording disabled until OPEN_READY.
void SystemController::startRecording() {
    // Allow the names in this namespace without repeating its prefix.
    using namespace phono::protocol;
    // Initialize command to CommandType::START_REC.
    const auto command = CommandType::START_REC;
    // Complete this expression or declaration.
    const auto required =
        StorageMounted | StorageWritable | StorageSpaceOk;
    // Test the condition !audio_ready_.load().
    if (!audio_ready_.load()) {
        // Call publish_command_result with the arguments shown here.
        publish_command_result(command, Result::Rejected, static_cast<uint32_t>(Error::MicLost));
        return;
    }
    // Test the condition transport_.load() != Transport::Live.
    if (transport_.load() != Transport::Live) {
        // Call publish_command_result with the arguments shown here.
        publish_command_result(command, Result::Rejected, static_cast<uint32_t>(Error::Busy));
        return;
    }
    // Test the condition (storage_flags_ & required) != required.
    if ((storage_flags_ & required) != required) {
        // Call publish_command_result with the arguments shown here.
        publish_command_result(command, Result::Rejected, static_cast<uint32_t>(Error::StorageLost));
        return;
    }
    const auto mode =
        static_cast<FilterMode>(mode_.load());
    // Initialize path to options_.storage / generateFilename(mode).
    const auto path = options_.storage / generateFilename(mode);
    // Initialize session id to next_session_id_ - 1.
    const auto session_id = next_session_id_ - 1;
    // Call begin_operation with the arguments shown here.
    const auto operation_id =
        begin_operation(OperationKind::StartRecording, command, session_id);
    // Declare file request for this operation.
    FileIoManager::Request file_request;
    // Set file request.kind to FileIoManager::RequestKind::OPEN_RECORD.
    file_request.kind = FileIoManager::RequestKind::OPEN_RECORD;
    // Set file request.operation id to operation_id.
    file_request.operation_id = operation_id;
    // Set file request.path to path.
    file_request.path = path;
    // MAILBOX SEND: the struct is ready; request_file -> writer_.request copies
    // it into FileIO's mailbox. true means accepted, not that the WAV is open.
    // FileIO later reports OPEN_READY through CommandQueue with this ID.
    // Test the condition !request_file(file_request).
    if (!request_file(file_request)) {
        // Mark pending operation as empty.
        has_pending_operation_ = false;
        // Call publish_command_result with the arguments shown here.
        publish_command_result(command, Result::Rejected, static_cast<uint32_t>(Error::Busy));
        return;
    }
    // Queue a final or pending acknowledgement for the GUI command.
    publish_command_result(command, Result::AcceptedPending, 0);
    return;
}

// Close the producer gate now. FileIO drains accepted samples and closes the WAV later.
// Close the producer gate and let FileIO drain and finalize the recording.
void SystemController::stopRecording() {
    // Allow the names in this namespace without repeating its prefix.
    using namespace phono::protocol;
    // Initialize command to CommandType::STOP_REC.
    const auto command = CommandType::STOP_REC;
    // Test the condition transport_.load() != Transport::Recording.
    if (transport_.load() != Transport::Recording) {
        // Call publish_command_result with the arguments shown here.
        publish_command_result(command, Result::Rejected, static_cast<uint32_t>(Error::Busy));
        return;
    }
    // Allocate a correlation ID and remember the accepted command in Main.
    const auto operation_id =
        begin_operation(OperationKind::StopRecording, command, 0);
    // Update the shared transport value atomically.
    transport_.store(Transport::Stopping);
    // Update the shared recording value atomically.
    recording_.store(false);
    // Close this sample buffer's production gate while preserving accepted samples for draining.
    recording_buffer_.stop_producing();
    // Declare file request for this operation.
    FileIoManager::Request file_request;
    // Set file request.kind to FileIoManager::RequestKind::CLOSE_RECORD.
    file_request.kind = FileIoManager::RequestKind::CLOSE_RECORD;
    // Set file request.operation id to operation_id.
    file_request.operation_id = operation_id;
    // Test the condition !queue_file_request(file_request).
    if (!queue_file_request(file_request)) {
        // Publish the current system error code atomically.
        set_error(static_cast<uint8_t>(Error::Busy));
        // Publish the final command result and clear Main's pending context.
        complete_operation(false, static_cast<uint8_t>(Error::Busy));
        return;
    }
    // Queue capability and State snapshots for Network rather than writing a socket.
    broadcastStatus();
    // Queue a final or pending acknowledgement for the GUI command.
    publish_command_result(command, Result::AcceptedPending, 0);
    return;
}

// Prepare the file and suspend microphone capture; both workers must be ready.
// Resolve a file ID and coordinate capture suspension and WAV prefill.
void SystemController::startPlayback(uint32_t file_id) {
    // Allow the names in this namespace without repeating its prefix.
    using namespace phono::protocol;
    // Initialize command to CommandType::PLAY_AUDIO.
    const auto command = CommandType::PLAY_AUDIO;
    // Initialize found to archive_by_id_.find(file_id).
    const auto found = archive_by_id_.find(file_id);
    // Test the condition found == archive_by_id_.end().
    if (found == archive_by_id_.end()) {
        // Call publish_command_result with the arguments shown here.
        publish_command_result(command, Result::Rejected, static_cast<uint32_t>(Error::StaleFileId));
        return;
    }
    // Complete this expression or declaration.
    const auto required =
        StorageMounted | StorageReadable | StorageSpaceOk;
    // Test the condition !audio_ready_.load() || transport_.load() != Transport::Live ||.
    // Read the shared atomic value into this local snapshot.
    if (!audio_ready_.load() || transport_.load() != Transport::Live ||
        (storage_flags_ & required) != required || error_code_.load() != 0) {
        // Call publish_command_result with the arguments shown here.
        publish_command_result(command, Result::Rejected, static_cast<uint32_t>(Error::StorageLost));
        return;
    }
    // Call begin_operation with the arguments shown here.
    const auto operation_id =
        begin_operation(OperationKind::StartPlayback, command, file_id);
    // Update the shared transport value atomically.
    transport_.store(Transport::Stopping);
    // Declare file request for this operation.
    FileIoManager::Request file_request;
    // Set file request.kind to FileIoManager::RequestKind::PREPARE_PLAYBACK.
    file_request.kind = FileIoManager::RequestKind::PREPARE_PLAYBACK;
    // Set file request.operation id to operation_id.
    file_request.operation_id = operation_id;
    // Set file request.identity to found->second.
    file_request.identity = found->second;
    // Test the condition !request_file(file_request).
    if (!request_file(file_request)) {
        // Update the shared transport value atomically.
        transport_.store(Transport::Live);
        // Mark pending operation as empty.
        has_pending_operation_ = false;
        // Call publish_command_result with the arguments shown here.
        publish_command_result(command, Result::Rejected, static_cast<uint32_t>(Error::Busy));
        return;
    }
    // Test the condition !request_audio({AudioEngine::RequestKind::SUSPEND_CAPTURE,.
    if (!request_audio({AudioEngine::RequestKind::SUSPEND_CAPTURE, operation_id})) {
        // Undo partial playback preparation and report the failure.
        fail_start_playback(static_cast<uint8_t>(Error::Busy));
        // Queue a final or pending acknowledgement for the GUI command.
        publish_command_result(command, Result::AcceptedPending, 0);
        return;
    }
    // Queue capability and State snapshots for Network rather than writing a socket.
    broadcastStatus();
    // Queue a final or pending acknowledgement for the GUI command.
    publish_command_result(command, Result::AcceptedPending, 0);
    return;
}

// Request both worker transitions; LIVE is published only after their acknowledgements.
// Coordinate playback stop, file closure and return to microphone capture.
void SystemController::stopPlayback() {
    // Allow the names in this namespace without repeating its prefix.
    using namespace phono::protocol;
    // Initialize command to CommandType::STOP_PLAYBACK.
    const auto command = CommandType::STOP_PLAYBACK;
    // Test the condition transport_.load() != Transport::Playback.
    if (transport_.load() != Transport::Playback) {
        // Call publish_command_result with the arguments shown here.
        publish_command_result(command, Result::Rejected, static_cast<uint32_t>(Error::Busy));
        return;
    }
    // Allocate a correlation ID and remember the accepted command in Main.
    const auto operation_id =
        begin_operation(OperationKind::StopPlayback, command, 0);
    // Update the shared transport value atomically.
    transport_.store(Transport::Stopping);
    // Declare file request for this operation.
    FileIoManager::Request file_request;
    // Set file request.kind to FileIoManager::RequestKind::STOP_PLAYBACK.
    file_request.kind = FileIoManager::RequestKind::STOP_PLAYBACK;
    // Set file request.operation id to operation_id.
    file_request.operation_id = operation_id;
    // Test the condition !queue_file_request(file_request).
    if (!queue_file_request(file_request)) {
        // Update the shared transport value atomically.
        transport_.store(Transport::Playback);
        // Mark pending operation as empty.
        has_pending_operation_ = false;
        // Call publish_command_result with the arguments shown here.
        publish_command_result(command, Result::Rejected, static_cast<uint32_t>(Error::Busy));
        return;
    }
    // Test the condition !request_audio({AudioEngine::RequestKind::STOP_PLAYBACK,.
    if (!request_audio({AudioEngine::RequestKind::STOP_PLAYBACK, operation_id})) {
        // Set pending .error code to static_cast<uint8_t>(Error::Busy).
        pending_.error_code = static_cast<uint8_t>(Error::Busy);
    }
    // Queue capability and State snapshots for Network rather than writing a socket.
    broadcastStatus();
    // Queue a final or pending acknowledgement for the GUI command.
    publish_command_result(command, Result::AcceptedPending, 0);
    return;
}

// Resolve the selected file ID and request deletion in FileIO.
void SystemController::deleteRecording(uint32_t file_id) {
    // Allow the names in this namespace without repeating its prefix.
    using namespace phono::protocol;
    // Initialize command to CommandType::DELETE_RECORDING.
    const auto command = CommandType::DELETE_RECORDING;
    // Initialize found to archive_by_id_.find(file_id).
    const auto found = archive_by_id_.find(file_id);
    // Test the condition found == archive_by_id_.end().
    if (found == archive_by_id_.end()) {
        // Call publish_command_result with the arguments shown here.
        publish_command_result(command, Result::Rejected, static_cast<uint32_t>(Error::StaleFileId));
        return;
    }
    // Test the condition transport_.load() != Transport::Live ||.
    if (transport_.load() != Transport::Live ||
        (storage_flags_ & (StorageMounted | StorageWritable)) !=
            (StorageMounted | StorageWritable)) {
        // Call publish_command_result with the arguments shown here.
        publish_command_result(command, Result::Rejected, static_cast<uint32_t>(Error::StorageLost));
        return;
    }
    // Call begin_operation with the arguments shown here.
    const auto operation_id =
        begin_operation(OperationKind::DeleteRecording, command, file_id);
    // Declare file request for this operation.
    FileIoManager::Request file_request;
    // Set file request.kind to FileIoManager::RequestKind::DELETE.
    file_request.kind = FileIoManager::RequestKind::DELETE;
    // Set file request.operation id to operation_id.
    file_request.operation_id = operation_id;
    // Set file request.identity to found->second.
    file_request.identity = found->second;
    // Test the condition !request_file(file_request).
    if (!request_file(file_request)) {
        // Mark pending operation as empty.
        has_pending_operation_ = false;
        // Call publish_command_result with the arguments shown here.
        publish_command_result(command, Result::Rejected, static_cast<uint32_t>(Error::Busy));
        return;
    }
    // Queue a final or pending acknowledgement for the GUI command.
    publish_command_result(command, Result::AcceptedPending, 0);
    return;
}

// Request an archive scan or queue the requested page of an existing scan.
void SystemController::listFiles(uint32_t cursor) {
    // Allow the names in this namespace without repeating its prefix.
    using namespace phono::protocol;
    // Initialize command to CommandType::GET_ARCHIVE.
    const auto command = CommandType::GET_ARCHIVE;
    // Call begin_operation with the arguments shown here.
    const auto operation_id =
        begin_operation(OperationKind::ListArchive, command, cursor);
    // Declare file request for this operation.
    FileIoManager::Request file_request;
    // Set file request.kind to FileIoManager::RequestKind::LIST.
    file_request.kind = FileIoManager::RequestKind::LIST;
    // Set file request.operation id to operation_id.
    file_request.operation_id = operation_id;
    // Test the condition !request_file(file_request).
    if (!request_file(file_request)) {
        // Mark pending operation as empty.
        has_pending_operation_ = false;
        // Call publish_command_result with the arguments shown here.
        publish_command_result(command, Result::Rejected, static_cast<uint32_t>(Error::Busy));
        return;
    }
    // Queue a final or pending acknowledgement for the GUI command.
    publish_command_result(command, Result::AcceptedPending, 0);
    return;
}

// Finish active storage work before FileIO checks syncfs() and unmount.
// Synchronize and unmount storage in FileIO, or request that operation from Main.
void SystemController::ejectStorage() {
    // Allow the names in this namespace without repeating its prefix.
    using namespace phono::protocol;
    // Initialize command to CommandType::EJECT_USB.
    const auto command = CommandType::EJECT_USB;
    // Read the shared atomic value into this local snapshot.
    const auto previous_transport = transport_.load();
    // Allocate a correlation ID and remember the accepted command in Main.
    const auto operation_id =
        begin_operation(OperationKind::EjectStorage, command, 0);
    // Set pending .argument to static_cast<uint32_t>(previous_transport).
    pending_.argument = static_cast<uint32_t>(previous_transport);
    // Update the shared transport value atomically.
    transport_.store(Transport::Ejecting);
    // Test the condition previous_transport == Transport::Recording.
    if (previous_transport == Transport::Recording) {
        // Update the shared recording value atomically.
        recording_.store(false);
        // Close this sample buffer's production gate while preserving accepted samples for draining.
        recording_buffer_.stop_producing();
        // Declare file request for this operation.
        FileIoManager::Request file_request;
        // Set file request.kind to FileIoManager::RequestKind::CLOSE_RECORD.
        file_request.kind = FileIoManager::RequestKind::CLOSE_RECORD;
        // Set file request.operation id to operation_id.
        file_request.operation_id = operation_id;
        // Test the condition !queue_file_request(file_request).
        if (!queue_file_request(file_request)) {
            // Update the shared transport value atomically.
            transport_.store(Transport::Recording);
            // Mark pending operation as empty.
            has_pending_operation_ = false;
            // Call publish_command_result with the arguments shown here.
            publish_command_result(command, Result::Rejected, static_cast<uint32_t>(Error::Busy));
            return;
        }
    // Follow the alternative path when the previous condition is false.
    } else if (previous_transport == Transport::Playback) {
        // Set pending .file done to false.
        pending_.file_done = false;
        // Set pending .audio done to false.
        pending_.audio_done = false;
        // Declare file request for this operation.
        FileIoManager::Request file_request;
        // Set file request.kind to FileIoManager::RequestKind::STOP_PLAYBACK.
        file_request.kind = FileIoManager::RequestKind::STOP_PLAYBACK;
        // Set file request.operation id to operation_id.
        file_request.operation_id = operation_id;
        // Test the condition !queue_file_request(file_request).
        if (!queue_file_request(file_request)) {
            // Update the shared transport value atomically.
            transport_.store(Transport::Playback);
            // Mark pending operation as empty.
            has_pending_operation_ = false;
            // Call publish_command_result with the arguments shown here.
            publish_command_result(command, Result::Rejected, static_cast<uint32_t>(Error::Busy));
            return;
        }
        // Initialize audio requested to request_audio(.
        const bool audio_requested = request_audio({AudioEngine::RequestKind::STOP_PLAYBACK, operation_id});
        // Test the condition !audio_requested.
        if (!audio_requested) {
            // Set pending .error code to static_cast<uint8_t>(Error::Busy).
            pending_.error_code = static_cast<uint8_t>(Error::Busy);
        }
        // Set pending .commit requested to false.
        pending_.commit_requested = false;
    // Follow the alternative path when the previous condition is false.
    } else {
        // Set pending .stage to WorkflowStage::EjectingStorage.
        pending_.stage = WorkflowStage::EjectingStorage;
        // Declare file request for this operation.
        FileIoManager::Request file_request;
        // Set file request.kind to FileIoManager::RequestKind::EJECT.
        file_request.kind = FileIoManager::RequestKind::EJECT;
        // Set file request.operation id to operation_id.
        file_request.operation_id = operation_id;
        // Test the condition !queue_file_request(file_request).
        if (!queue_file_request(file_request)) {
            // Update the shared transport value atomically.
            transport_.store(Transport::Live);
            // Call complete_operation with the arguments shown here.
            complete_operation(false, static_cast<uint8_t>(Error::Busy));
            return;
        }
    }
    // Queue capability and State snapshots for Network rather than writing a socket.
    broadcastStatus();
    // Queue a final or pending acknowledgement for the GUI command.
    publish_command_result(command, Result::AcceptedPending, 0);
    return;
}

// Subscribe to Linux block-device events and obtain the monitor descriptor.
bool SystemController::initUdevMonitor() {
    /* API: udev_new
     * Documentation: https://www.freedesktop.org/software/systemd/man/latest/libudev.html
     * Create the userspace udev context. NULL means creation failed. Release the context with udev_unref after the monitor is no longer used.
     */
    // Set udev context to udev_new().
    udev_context_ = udev_new();
    // Test the condition udev_context_ == nullptr.
    if (udev_context_ == nullptr) {
        // Print the diagnostic or test result for the operator.
        cerr << "Cannot initialize udev context\n";
        // Report failure or no available item to the caller.
        return false;
    }
    /* API: udev_monitor_new_from_netlink
     * Documentation: https://www.freedesktop.org/software/systemd/man/latest/libudev.html
     * Subscribe to udev device notifications using the existing context. Add a subsystem filter and enable receiving before polling its descriptor.
     */
    // Set udev monitor to udev_monitor_new_from_netlink(udev_context_, "udev").
    udev_monitor_ = udev_monitor_new_from_netlink(udev_context_, "udev");
    // Test the condition udev_monitor_ == nullptr ||.
    // Call udev_monitor_filter_add_match_subsystem_devtype with the arguments shown here.
    // Call udev_monitor_enable_receiving with the arguments shown here.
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
        // Print the diagnostic or test result for the operator.
        cerr << "Cannot initialize udev block-device monitor\n";
        // Test the condition udev_monitor_ != nullptr.
        if (udev_monitor_ != nullptr) {
            /* API: udev_monitor_unref
             * Documentation: https://www.freedesktop.org/software/systemd/man/latest/libudev.html
             * Release the monitor during teardown, after Main has stopped checking its descriptor.
             */
            // Call udev_monitor_unref with the arguments shown here.
            udev_monitor_unref(udev_monitor_);
            // Set udev monitor to nullptr.
            udev_monitor_ = nullptr;
        }
        /* API: udev_unref
         * Documentation: https://www.freedesktop.org/software/systemd/man/latest/libudev.html
         * Release the libudev context after its monitor is released.
         */
        // Call udev_unref with the arguments shown here.
        udev_unref(udev_context_);
        // Set udev context to nullptr.
        udev_context_ = nullptr;
        // Report failure or no available item to the caller.
        return false;
    }
    /* API: udev_monitor_get_fd
     * Documentation: https://www.freedesktop.org/software/systemd/man/latest/libudev.html
     * Get the monitor's file descriptor for poll(). Poll with zero timeout in Main so USB checking does not block command dispatch.
     */
    // Set udev fd to udev_monitor_get_fd(udev_monitor_).
    udev_fd_ = udev_monitor_get_fd(udev_monitor_);
    // Test the condition udev_fd_ < 0.
    if (udev_fd_ < 0) {
        // Print the diagnostic or test result for the operator.
        cerr << "Cannot get udev monitor descriptor\n";
        // Call udev_monitor_unref with the arguments shown here.
        udev_monitor_unref(udev_monitor_);
        // Set udev monitor to nullptr.
        udev_monitor_ = nullptr;
        // Call udev_unref with the arguments shown here.
        udev_unref(udev_context_);
        // Set udev context to nullptr.
        udev_context_ = nullptr;
        // Report failure or no available item to the caller.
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
    // Test the condition udev_fd_ < 0.
    if (udev_fd_ < 0) {
        return;
    }
    // Declare event for this operation.
    pollfd event{udev_fd_, POLLIN, 0};
    /* API: ::poll
     * Documentation: https://man7.org/linux/man-pages/man2/poll.2.html
     * Wait for descriptor readiness for a bounded number of milliseconds. Positive means events, zero means timeout, -1 means error.
     */
    // Initialize ready to ::poll(&event, 1, 0).
    const int ready = ::poll(&event, 1, 0);
    // Test the condition ready < 0.
    if (ready < 0) {
        // Test the condition errno != EINTR.
        if (errno != EINTR) {
            // Print the diagnostic or test result for the operator.
            cerr << "udev monitor poll: " << strerror(errno) << '\n';
        }
        return;
    }
    // Test the condition ready == 0 || !(event.revents & POLLIN).
    if (ready == 0 || !(event.revents & POLLIN)) {
        return;
    }

    // Repeat this block while its condition remains true; recheck shared state on each pass.
    while (true) {
        // Set errno to 0.
        errno = 0;
        /* API: udev_monitor_receive_device
         * Documentation: https://www.freedesktop.org/software/systemd/man/latest/libudev.html
         * Read one available device event from the udev monitor. Inspect its action, devnode and properties, then release it with udev_device_unref.
         */
        // Initialize device to udev_monitor_receive_device(udev_monitor_).
        udev_device* device = udev_monitor_receive_device(udev_monitor_);
        // Test the condition device == nullptr.
        if (device == nullptr) {
            // Test the condition errno != 0 && errno != EAGAIN && errno != EWOULDBLOCK &&.
            if (errno != 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                // Print the diagnostic or test result for the operator.
                cerr << "Cannot read udev event: " << strerror(errno) << '\n';
            }
            return;
        }
        const auto* usb_parent =
            /* API: udev_device_get_parent_with_subsystem_devtype
             * Documentation: https://www.freedesktop.org/software/systemd/man/latest/libudev.html
             * Find a matching parent device, used here to distinguish USB storage. The returned parent is borrowed; the current device owns the reference relationship.
             */
            // Call udev_device_get_parent_with_subsystem_devtype with the arguments shown here.
            udev_device_get_parent_with_subsystem_devtype(device, "usb", "usb_device");
        /* API: udev_device_get_action
         * Documentation: https://www.freedesktop.org/software/systemd/man/latest/libudev.html
         * Read the event action string such as add/remove/change. The borrowed string may be nullptr and remains tied to this udev device.
         */
        // Initialize action to udev_device_get_action(device).
        const char* action = udev_device_get_action(device);
        /* API: udev_device_get_devnode
         * Documentation: https://www.freedesktop.org/software/systemd/man/latest/libudev.html
         * Read the block-device path, for example /dev/sda1. Check nullptr before building the FileIO request.
         */
        // Initialize device node to udev_device_get_devnode(device).
        const char* device_node = udev_device_get_devnode(device);
        const char* filesystem_type =
            /* API: udev_device_get_property_value
             * Documentation: https://www.freedesktop.org/software/systemd/man/latest/libudev.html
             * Read a named property such as ID_FS_TYPE. The returned string is borrowed; copy it into the mailbox request before unref.
             */
            // Call udev_device_get_property_value with the arguments shown here.
            udev_device_get_property_value(device, "ID_FS_TYPE");
        // Test the condition usb_parent != nullptr && action != nullptr.
        if (usb_parent != nullptr && action != nullptr) {
            // Declare request for this operation.
            FileIoManager::Request request;
            // Set request.path to device_node != nullptr ? device_node : "".
            request.path = device_node != nullptr ? device_node : "";
            // Test the condition strcmp(action, "remove") == 0 && device_node != nullptr.
            if (strcmp(action, "remove") == 0 && device_node != nullptr) {
                // Set request.kind to FileIoManager::RequestKind::DEVICE_REMOVED.
                request.kind = FileIoManager::RequestKind::DEVICE_REMOVED;
                // Set deferred storage request to request.
                deferred_storage_request_ = request;
                // Mark deferred storage as available.
                has_deferred_storage_ = true;
            // Follow the alternative path when the previous condition is false.
            // Call strcmp with the arguments shown here.
            } else if ((strcmp(action, "add") == 0 || strcmp(action, "change") == 0) &&
                       device_node != nullptr && filesystem_type != nullptr && strcmp(filesystem_type, "vfat") == 0) {
                // Set request.kind to FileIoManager::RequestKind::MOUNT.
                request.kind = FileIoManager::RequestKind::MOUNT;
                // Set request.filesystem type to filesystem_type.
                request.filesystem_type = filesystem_type;
                // Set deferred storage request to request.
                deferred_storage_request_ = request;
                // Mark deferred storage as available.
                has_deferred_storage_ = true;
            // Follow the alternative path when the previous condition is false.
            }
        }
        /* API: udev_device_unref
         * Documentation: https://www.freedesktop.org/software/systemd/man/latest/libudev.html
         * Release the event-device reference after copying the required fields. Do not keep borrowed strings after this point.
         */
        // Call udev_device_unref with the arguments shown here.
        udev_device_unref(device);
    }
}

// These methods enqueue replies. Only th_Network writes to the TCP socket.
// Queue capability and State snapshots for Network rather than writing a socket.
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
    // Declare local for this operation.
    tm local{};
    /* API: localtime_r
     * Convert a calendar timestamp into caller-owned local-time fields for the filename. This form does not share a static tm buffer.
     */
    // Call localtime_r with the arguments shown here.
    localtime_r(&now, &local);
    // Declare timestamp for this operation.
    char timestamp[32]{};
    /* API: strftime
     * Format the date/time into the supplied bounded character buffer using the given format string.
     */
    // Call strftime with the arguments shown here.
    strftime(timestamp, sizeof(timestamp), "%Y%m%d_%H%M%S", &local);
    // Initialize modes to {"GENERAL", "HEART", "LUNG"}.
    const char* modes[] = {"GENERAL", "HEART", "LUNG"};
    // Declare session for this operation.
    char session[16]{};
    /* API: snprintf
     * Format text into the supplied bounded buffer, including the filename counter. The size limit prevents writing beyond the array.
     */
    // Format the session counter into this bounded character array.
    snprintf(session, sizeof(session), "%06u", next_session_id_++);
    // Return string(modes[min(static_cast<unsigned>(mode), 2U)]) + "_" + to the caller.
    return string(modes[min(static_cast<unsigned>(mode), 2U)]) + "_" +
           // Complete this expression or declaration.
           timestamp + "_" + session + ".wav";
}

// Developer/service stop: wake workers and join them before shared objects are destroyed.
// Request teardown and join workers before destroying their shared resources.
void SystemController::stop() {
    // Test the condition stopping_.
    if (stopping_) {
        return;
    }
    // Set stopping to true.
    stopping_ = true;
    // Call network_.stop with the arguments shown here.
    network_.stop();
    // Update the shared recording value atomically.
    recording_.store(false);
    // Close this sample buffer's production gate while preserving accepted samples for draining.
    recording_buffer_.stop_producing();
    // Close this sample buffer's production gate while preserving accepted samples for draining.
    playback_buffer_.stop_producing();
    // Call audio_.stop with the arguments shown here.
    audio_.stop();
    // Call writer_.stop with the arguments shown here.
    writer_.stop();
    // Test the condition udev_monitor_ != nullptr.
    if (udev_monitor_ != nullptr) {
        // Call udev_monitor_unref with the arguments shown here.
        udev_monitor_unref(udev_monitor_);
        // Set udev monitor to nullptr.
        udev_monitor_ = nullptr;
    }
    // Test the condition udev_context_ != nullptr.
    if (udev_context_ != nullptr) {
        // Call udev_unref with the arguments shown here.
        udev_unref(udev_context_);
        // Set udev context to nullptr.
        udev_context_ = nullptr;
    }
    // Set udev fd to -1.
    udev_fd_ = -1;
    // Call led_driver_.closeDriver with the arguments shown here.
    led_driver_.closeDriver();
    // Call command_queue_.close with the arguments shown here.
    command_queue_.close();
}

// Declare kind for this operation.
// ==================== PRIVATE HELPERS ====================

uint32_t SystemController::begin_operation(
    OperationKind kind, phono::protocol::CommandType command, uint32_t argument) {
    // Initialize operation id to next_operation_id_++.
    auto operation_id = next_operation_id_++;
    // Test the condition operation_id == 0. If true, set operation id to next_operation_id_++.
    if (operation_id == 0) operation_id = next_operation_id_++;
    // Reset flags and stage to their defaults.
    pending_ = PendingOperation{};
    // Set pending .kind to kind.
    pending_.kind = kind;
    // Set pending .command to command.
    pending_.command = command;
    // Set pending .operation id to operation_id.
    pending_.operation_id = operation_id;
    // Set pending .argument to argument.
    pending_.argument = argument;
    // Mark pending operation as available.
    has_pending_operation_ = true;
    // Return operation_id to the caller.
    return operation_id;
}

// CONTROL: Main -> FileIO mailbox (one request record, not a socket call).
// Attempt delivery to FileIO's one-slot control mailbox.
bool SystemController::request_file(FileIoManager::Request request) {
    // Test the condition writer_.request(request).
    if (writer_.request(request)) {
        // Report success, readiness or an available result to the caller.
        return true;
    }
    // Print the diagnostic or test result for the operator.
    cerr << "FileIO request rejected because its mailbox is occupied\n";
    // Report failure or no available item to the caller.
    return false;
}

// Deliver a FileIO request or retain it in Main for a later retry.
bool SystemController::queue_file_request(FileIoManager::Request request) {
    // Test the condition writer_.request(request).
    if (writer_.request(request)) {
        // Report success, readiness or an available result to the caller.
        return true;
    }
    // Test the condition has_deferred_operation_.
    if (has_deferred_operation_) {
        // Print the diagnostic or test result for the operator.
        cerr << "A deferred FileIO operation is already pending\n";
        // Report failure or no available item to the caller.
        return false;
    }
    // Main keeps this locally until FileIO's shared mailbox has a free slot.
    // It has not been delivered yet; dispatch_deferred_operation_request retries.
    // Set deferred operation request to request.
    deferred_operation_request_ = request;
    // Mark deferred operation as available.
    has_deferred_operation_ = true;
    // Report success, readiness or an available result to the caller.
    return true;
}

// CONTROL: Main -> AudioDSP mailbox; AudioDSP executes the requested ALSA change.
// Attempt delivery to AudioDSP's one-slot control mailbox.
bool SystemController::request_audio(AudioEngine::Request request) {
    // Test the condition audio_.request(request).
    if (audio_.request(request)) {
        // Report success, readiness or an available result to the caller.
        return true;
    }
    // Print the diagnostic or test result for the operator.
    cerr << "Audio request rejected because its mailbox is occupied\n";
    // Report failure or no available item to the caller.
    return false;
}

// Retry Main's retained operation when the FileIO mailbox becomes free.
void SystemController::dispatch_deferred_operation_request() {
    // Test the condition !has_deferred_operation_.
    if (!has_deferred_operation_) {
        return;
    }
    // RETRY DELIVERY: clear Main's local retry flag only after mailbox acceptance.
    // Test the condition writer_.request(deferred_operation_request_).
    if (writer_.request(deferred_operation_request_)) {
        // Mark deferred operation as empty.
        has_deferred_operation_ = false;
    }
}

// Retry Main's retained storage-device request when FileIO can accept it.
void SystemController::dispatch_deferred_mount() {
    // Test the condition !has_deferred_storage_.
    if (!has_deferred_storage_) {
        return;
    }
    // Test the condition writer_.request(deferred_storage_request_).
    if (writer_.request(deferred_storage_request_)) {
        // Mark deferred storage as empty.
        has_deferred_storage_ = false;
    }
}

// Derive the storage/button capability packet from current authoritative state.
void SystemController::publish_status() {
    // Allow the names in this namespace without repeating its prefix.
    using namespace phono::protocol;
    // Read the shared atomic value into this local snapshot.
    const bool healthy = error_code_.load() == 0;
    // Initialize mounted to (storage_flags_ & StorageMounted) != 0.
    const bool mounted = (storage_flags_ & StorageMounted) != 0;
    // Declare status for this operation.
    StatusPacket status;
    // Set status.storage mounted to mounted.
    status.storage_mounted = mounted;
    // Read the shared atomic value into this local snapshot.
    status.allow_record = mounted && audio_ready_.load() && healthy &&
        (storage_flags_ & StorageWritable) != 0 &&
        // Complete this expression or declaration.
        (storage_flags_ & StorageSpaceOk) != 0;
    // Read the shared atomic value into this local snapshot.
    status.allow_playback = mounted && audio_ready_.load() && healthy &&
        (storage_flags_ & StorageReadable) != 0 &&
        // Complete this expression or declaration.
        (storage_flags_ & StorageSpaceOk) != 0;
    // Read the shared atomic value into this local snapshot.
    status.error_code = static_cast<uint8_t>(error_code_.load());
    // Test the condition status.error_code == 0 && led_error_.load().
    if (status.error_code == 0 && led_error_.load()) {
        // Set status.error code to static_cast<uint8_t>(Error::LedDriverError).
        status.error_code = static_cast<uint8_t>(Error::LedDriverError);
    }
    // Call network_.sendStatus with the arguments shown here.
    network_.sendStatus(status);
}

// Serialize transport, mode, gain, storage, session and diagnostic counters.
void SystemController::publish_state() {
    // Allow the names in this namespace without repeating its prefix.
    using namespace phono::protocol;
    // Declare mode for this operation.
    unsigned mode;
    // Declare gain for this operation.
    unsigned gain;
    // Keep the variables in this block local.
    {
        // Lock this shared object until the local scope ends, including an early return.
        if (pthread_mutex_lock(&configuration_mutex_) != 0) std::exit(EXIT_FAILURE);
        // Read the shared atomic value into this local snapshot.
        mode = mode_.load();
        // Read the shared atomic value into this local snapshot.
        gain = gain_.load();
        pthread_mutex_unlock(&configuration_mutex_);
    }
    // Declare state for this operation.
    State state;
    // Read the shared atomic value into this local snapshot.
    state.transport = transport_.load();
    // Set state.filter to static_cast<uint8_t>(mode).
    state.filter = static_cast<uint8_t>(mode);
    // Set state.gain to static_cast<uint8_t>(gain).
    state.gain = static_cast<uint8_t>(gain);
    // Set state.storage flags to storage_flags_.
    state.storage_flags = storage_flags_;
    // Read the shared atomic value into this local snapshot.
    state.error_code = static_cast<uint8_t>(error_code_.load());
    // Test the condition state.error_code == 0 && led_error_.load().
    if (state.error_code == 0 && led_error_.load()) {
        // Set state.error code to static_cast<uint8_t>(Error::LedDriverError).
        state.error_code = static_cast<uint8_t>(Error::LedDriverError);
    }
    // Read the shared atomic value into this local snapshot.
    state.active_session = active_session_.load();
    // Read the shared atomic value into this local snapshot.
    state.dropped_telemetry = dropped_telemetry_.load();
    // Read the shared atomic value into this local snapshot.
    state.recording_overruns = recording_overruns_.load();
    // Call network_.queue_control with the arguments shown here.
    network_.queue_control(make_state_packet(state));
}

// Declare command for this operation.
// Declare detail for this operation.
void SystemController::publish_command_result(
    phono::protocol::CommandType command, phono::protocol::Result result,
    uint32_t detail) {
    // Call network_.queue_control with the arguments shown here.
    network_.queue_control(phono::protocol::make_command_result_packet({command, result, detail}));
}

// Build and write the complete mode-plus-recording mask from Main's acknowledged state.
void SystemController::update_leds() {
    // Write the complete target mask once; never erase the selected mode on STOP.
    // Initialize mask to 0.
    uint8_t mask = 0;
    // Test the condition recording_.load(). If true, set mask to 0x08.
    if (recording_.load()) mask = 0x08;
    // Initialize mode masks to {0x04, 0x01, 0x02}.
    const uint8_t mode_masks[] = {0x04, 0x01, 0x02};
    // Read the shared atomic value into this local snapshot.
    mask |= mode_masks[min(mode_.load(), 2U)];
    // Initialize ok to led_driver_.writeByte(mask).
    const bool ok = led_driver_.writeByte(mask);
    // Update the shared led error value atomically.
    led_error_.store(!ok);
}

// Keep stable connection-scoped IDs for unchanged files, using filesystem identity.
// Update the stable connection-scoped file-ID registry from FileIO's scan.
void SystemController::handle_archive_result(const MainMessage& message) {
    // Discard the previous contents/state of this object.
    archive_entries_.clear();
    // Visit the specified items/indexes in order.
    for (const auto& identity : message.archive) {
        // Initialize known to archive_id_by_name_.find(identity.basename).
        auto known = archive_id_by_name_.find(identity.basename);
        // Initialize unchanged to false.
        bool unchanged = false;
        // Test the condition known != archive_id_by_name_.end().
        if (known != archive_id_by_name_.end()) {
            // Initialize old to archive_by_id_.find(known->second).
            const auto old = archive_by_id_.find(known->second);
            unchanged =
                old != archive_by_id_.end() &&
                old->second.device == identity.device &&
                old->second.inode == identity.inode &&
                old->second.size == identity.size &&
                old->second.modified_seconds == identity.modified_seconds &&
                old->second.modified_nanoseconds == identity.modified_nanoseconds;
        }
        // Initialize id to 0.
        uint32_t id = 0;
        // Test the condition unchanged.
        if (unchanged) {
            // Set id to known->second.
            id = known->second;
            // Set archive by id [id] to identity.
            archive_by_id_[id] = identity;
        // Follow the alternative path when the previous condition is false.
        } else {
            // Test the condition next_file_id_ == 0.
            if (next_file_id_ == 0) {
                // Call complete_operation with the arguments shown here.
                complete_operation(false, static_cast<uint8_t>(phono::protocol::Error::StaleFileId));
                return;
            }
            // Set id to next_file_id_++.
            id = next_file_id_++;
            // Set archive id by name [identity.basename] to id.
            archive_id_by_name_[identity.basename] = id;
            // Set archive by id [id] to identity.
            archive_by_id_[id] = identity;
        }
        // Test the condition identity.basename.size() <=.
        if (identity.basename.size() <=
                phono::protocol::kMaxBasenameBytes &&
            identity.basename.find_first_of("\t\r\n/\\") == string::npos) {
            // Append the owned item at the back of this container.
            archive_entries_.push_back({id, identity.basename});
        }
    }
    // Standard library sort calls compare_file_names for each comparison.
    // Call sort with the arguments shown here.
    sort(archive_entries_.begin(), archive_entries_.end(), compare_file_names);
    // Prepare a bounded page of IDs and names for the GUI archive.
    queue_archive_page(pending_.argument);
}

// Prepare a bounded page of IDs and names for the GUI archive.
void SystemController::queue_archive_page(uint32_t cursor) {
    // Allow the names in this namespace without repeating its prefix.
    using namespace phono::protocol;
    // Initialize start to 0.
    size_t start = 0;
    // Test the condition cursor != 0.
    if (cursor != 0) {
        // Initialize found to false.
        bool found = false;
        // Visit the specified items/indexes in order.
        for (size_t i = 0; i < archive_entries_.size(); i++) {
            // Test the condition archive_entries_[i].id == cursor.
            if (archive_entries_[i].id == cursor) {
                // Set start to i + 1.
                start = i + 1;
                // Set found to true.
                found = true;
                // Leave the current loop or switch branch.
                break;
            }
        }
        // Test the condition !found.
        if (!found) {
            // Publish the final command result and clear Main's pending context.
            complete_operation(false, static_cast<uint8_t>(Error::StaleFileId));
            return;
        }
    }
    // Declare page for this operation.
    vector<FileEntry> page;
    // Initialize payload size to string("next_cursor=4294967295\n").size().
    size_t payload_size = string("next_cursor=4294967295\n").size();
    // Visit the specified items/indexes in order.
    // Complete this expression or declaration.
    // Advance this index/counter for the next item.
    for (size_t i = start;
         i < archive_entries_.size() && page.size() < kMaxFileListEntries;
         ++i) {
        // Initialize entry to archive_entries_[i].
        const auto& entry = archive_entries_[i];
        // Call to_string with the arguments shown here.
        const auto entry_size =
            to_string(entry.id).size() + 1 + entry.basename.size() + 1;
        // Test the condition payload_size + entry_size > kMaxFileListPayloadBytes. If true, leave the current loop or switch branch.
        if (payload_size + entry_size > kMaxFileListPayloadBytes) break;
        // Append the owned item at the back of this container.
        page.push_back(entry);
        // Update payload size using += entry_size.
        payload_size += entry_size;
    }
    // Initialize more to start + page.size() < archive_entries_.size().
    const bool more = start + page.size() < archive_entries_.size();
    // Initialize next cursor to 0.
    uint32_t next_cursor = 0;
    // Test the condition more && !page.empty(). If true, set next cursor to page.back().id.
    if (more && !page.empty()) next_cursor = page.back().id;
    // Catch failures from the operations in this block.
    try {
        // Call network_.sendFileList with the arguments shown here.
        network_.sendFileList(next_cursor, page);
        // Publish the final command result and clear Main's pending context.
        complete_operation(true);
    // Handle the stated exception instead of continuing with an invalid result.
    } catch (const exception& error) {
        // Print the diagnostic or test result for the operator.
        cerr << "Cannot serialize archive page: " << error.what() << '\n';
        // Publish the final command result and clear Main's pending context.
        complete_operation(false, static_cast<uint8_t>(Error::ProtocolError));
    }
}

// Publish the current system error code atomically.
void SystemController::set_error(uint8_t error_code) {
    // Update the shared error code value atomically.
    error_code_.store(error_code);
}

// Request CPU 0 affinity and SCHED_OTHER priority 0 with nice 0.
void SystemController::set_main_thread_policy() {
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
    CPU_SET(0, &cpus);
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
        cerr << "Main thread CPU affinity not set: " << strerror(result)
                  << '\n';
    }
}

// The same queue carries GUI commands and worker replies; kind tells them apart.
// Route MainMessage by kind to command handling or worker-result handling.
void SystemController::processMessage(const MainMessage& message) {
    // Test the condition message.kind == MessageKind::GUI_COMMAND.
    if (message.kind == MessageKind::GUI_COMMAND) {
        // Validate a decoded GUI command and dispatch its named system operation.
        processCommand(message.command);
        return;
    }
    // Test the condition message.kind == MessageKind::WORKER_ERROR.
    if (message.kind == MessageKind::WORKER_ERROR) {
        // Publish the current system error code atomically.
        set_error(message.error_code);
    }
    // Match a worker result to the pending operation before committing system state.
    handleWorkerResult(message);
}

// Returns true when a notification was handled without a pending GUI operation.
// Handle unsolicited worker/connection events outside an active GUI transition.
bool SystemController::handle_notification(const MainMessage& message) {
    // Allow the names in this namespace without repeating its prefix.
    using namespace phono::protocol;
    // Test the condition message.result_code == WorkerResultCode::NETWORK_FAILED.
    if (message.result_code == WorkerResultCode::NETWORK_FAILED) {
        // Test the condition message.error_code != 0. If true, publish the current system error code atomically.
        if (message.error_code != 0) set_error(message.error_code);
        // Update the shared running value atomically.
        running.store(false);
        // Report success, readiness or an available result to the caller.
        return true;
    }
    // Test the condition message.result_code == WorkerResultCode::NETWORK_STARTED.
    if (message.result_code == WorkerResultCode::NETWORK_STARTED) {
        // Report success, readiness or an available result to the caller.
        return true;
    }
    // Test the condition message.result_code == WorkerResultCode::CLIENT_CONNECTED.
    if (message.result_code == WorkerResultCode::CLIENT_CONNECTED) {
        // Discard the previous contents/state of this object.
        archive_by_id_.clear();
        // Discard the previous contents/state of this object.
        archive_id_by_name_.clear();
        // Discard the previous contents/state of this object.
        archive_entries_.clear();
        // Set next file id to 1.
        next_file_id_ = 1;
        // Queue capability and State snapshots for Network rather than writing a socket.
        broadcastStatus();
        // Report success, readiness or an available result to the caller.
        return true;
    }
    // Test the condition message.result_code == WorkerResultCode::CLIENT_DISCONNECTED.
    if (message.result_code == WorkerResultCode::CLIENT_DISCONNECTED) {
        // Discard the previous contents/state of this object.
        archive_by_id_.clear();
        // Discard the previous contents/state of this object.
        archive_id_by_name_.clear();
        // Discard the previous contents/state of this object.
        archive_entries_.clear();
        // Report success, readiness or an available result to the caller.
        return true;
    }
    // Test the condition message.result_code == WorkerResultCode::AUDIO_READY.
    if (message.result_code == WorkerResultCode::AUDIO_READY) {
        // Update the shared audio ready value atomically.
        audio_ready_.store(message.kind == MessageKind::WORKER_RESULT);
        // Update the shared audio init complete value atomically.
        audio_init_complete_.store(true);
        // Test the condition message.error_code == 0. If true, publish the new shared error code value atomically.
        if (message.error_code == 0) error_code_.store(0);
        // Test the condition message.error_code != 0.
        if (message.error_code != 0) {
            // Update the shared transport value atomically.
            transport_.store(phono::protocol::Transport::Error);
        }
        // Queue capability and State snapshots for Network rather than writing a socket.
        broadcastStatus();
        // Report success, readiness or an available result to the caller.
        return true;
    }
    // Test the condition message.result_code == WorkerResultCode::FILEIO_READY ||.
    if (message.result_code == WorkerResultCode::FILEIO_READY ||
        message.result_code == WorkerResultCode::STORAGE_CHANGED) {
        // Initialize changed to storage_flags_ != message.storage_flags.
        const auto changed = storage_flags_ != message.storage_flags;
        // Set storage flags to message.storage_flags.
        storage_flags_ = message.storage_flags;
        const auto storage_usable =
            (storage_flags_ & (StorageMounted | StorageSpaceOk)) ==
                (StorageMounted | StorageSpaceOk) &&
            // Complete this expression or declaration.
            (storage_flags_ & (StorageReadable | StorageWritable)) != 0;
        const bool recovered =
            message.kind == MessageKind::WORKER_RESULT && storage_usable &&
            // Read the shared atomic value into this local snapshot.
            error_code_.load() ==
                static_cast<unsigned>(Error::StorageLost);
        // Test the condition recovered.
        if (recovered) {
            // Update the shared error code value atomically.
            error_code_.store(0);
            // Test the condition transport_.load() == Transport::Error.
            if (transport_.load() == Transport::Error) {
                // Update the shared transport value atomically.
                transport_.store(Transport::Live);
            }
            // Build and write the complete mode-plus-recording mask from Main's acknowledged state.
            update_leds();
        }
        // Test the condition changed || message.result_code == WorkerResultCode::FILEIO_READY ||.
        if (changed || message.result_code == WorkerResultCode::FILEIO_READY ||
            message.kind == MessageKind::WORKER_ERROR || recovered) {
            // Queue capability and State snapshots for Network rather than writing a socket.
            broadcastStatus();
        }
        // Report success, readiness or an available result to the caller.
        return true;
    }
    // Test the condition message.result_code == WorkerResultCode::PLAYBACK_FINISHED &&.
    if (message.result_code == WorkerResultCode::PLAYBACK_FINISHED && !has_pending_operation_) {
        // Stop the consumer before FileIO closes/discards playback data.
        start_playback_cleanup(message.operation_id, false, message.error_code);
        // Report success, readiness or an available result to the caller.
        return true;
    }
    // Test the condition message.result_code == WorkerResultCode::RECORD_CLOSED &&.
    // Read the shared atomic value into this local snapshot.
    if (message.result_code == WorkerResultCode::RECORD_CLOSED &&
        !has_pending_operation_ &&
        transport_.load() == Transport::Recording) {
        // Update the shared recording value atomically.
        recording_.store(false);
        // Update the shared active session value atomically.
        active_session_.store(0);
        // Test the condition message.operation_id == 0.
        if (message.operation_id == 0) {
            // Declare close request for this operation.
            FileIoManager::Request close_request;
            // Set close request.kind to FileIoManager::RequestKind::CLOSE_RECORD.
            close_request.kind = FileIoManager::RequestKind::CLOSE_RECORD;
            // Attempt delivery to FileIO's one-slot control mailbox.
            request_file(close_request);
        }
        // Publish the new shared transport value atomically.
        transport_.store(message.error_code == 0 ? Transport::Live : Transport::Error);
        // Build and write the complete mode-plus-recording mask from Main's acknowledged state.
        update_leds();
        // Test the condition message.error_code != 0. If true, publish the current system error code atomically.
        if (message.error_code != 0) set_error(message.error_code);
        // Queue capability and State snapshots for Network rather than writing a socket.
        broadcastStatus();
        // Report success, readiness or an available result to the caller.
        return true;
    }
    // Report failure or no available item to the caller.
    return false;
}

// Failed operations still close files and restore capture where necessary.
// Keeping this separate makes the normal success path easier to follow.
// Fail the matching transition and coordinate any required cleanup.
void SystemController::handle_operation_error(const MainMessage& message) {
    // Allow the names in this namespace without repeating its prefix.
    using namespace phono::protocol;
    // Set pending .error code to message.error_code.
    pending_.error_code = message.error_code;
    // Test the condition pending_.kind == OperationKind::StartPlayback.
    if (pending_.kind == OperationKind::StartPlayback) {
        // Test the condition message.result_code == WorkerResultCode::CAPTURE_RESUMED.
        if (message.result_code == WorkerResultCode::CAPTURE_RESUMED) {
            // Set pending .audio done to true.
            pending_.audio_done = true;
            // Update the shared transport value atomically.
            transport_.store(phono::protocol::Transport::Error);
            // Test the condition pending_.file_done.
            if (pending_.file_done) {
                // Publish the final command result and clear Main's pending context.
                complete_operation(false, pending_.error_code);
            }
            return;
        }
        // Test the condition message.result_code == WorkerResultCode::PLAYBACK_CLOSED.
        if (message.result_code == WorkerResultCode::PLAYBACK_CLOSED) {
            // Set pending .file done to true.
            pending_.file_done = true;
            // Update the shared transport value atomically.
            transport_.store(Transport::Error);
            // Test the condition pending_.audio_done.
            if (pending_.audio_done) {
                // Publish the final command result and clear Main's pending context.
                complete_operation(false, pending_.error_code);
            }
            return;
        }
        // Undo partial playback preparation and report the failure.
        fail_start_playback(message.error_code);
        return;
    }
    // Test the condition pending_.kind == OperationKind::StartRecording ||.
    if (pending_.kind == OperationKind::StartRecording ||
        pending_.kind == OperationKind::StopRecording ||
        pending_.kind == OperationKind::ListArchive ||
        pending_.kind == OperationKind::DeleteRecording ||
        (pending_.kind == OperationKind::EjectStorage &&
         pending_.argument !=
             static_cast<uint32_t>(Transport::Playback))) {
        // Test the condition pending_.kind == OperationKind::StartRecording ||.
        if (pending_.kind == OperationKind::StartRecording ||
            pending_.kind == OperationKind::StopRecording ||
            pending_.kind == OperationKind::EjectStorage) {
            // Update the shared recording value atomically.
            recording_.store(false);
            // Update the shared active session value atomically.
            active_session_.store(0);
            // Update the shared transport value atomically.
            transport_.store(Transport::Live);
            // Build and write the complete mode-plus-recording mask from Main's acknowledged state.
            update_leds();
        }
        // Publish the final command result and clear Main's pending context.
        complete_operation(false, message.error_code);
        return;
    }
    // Test the condition pending_.kind == OperationKind::EjectStorage &&.
    if (pending_.kind == OperationKind::EjectStorage &&
        pending_.argument ==
            static_cast<uint32_t>(Transport::Playback)) {
        // Test the condition message.result_code == WorkerResultCode::PLAYBACK_CLOSED.
        if (message.result_code == WorkerResultCode::PLAYBACK_CLOSED) {
            // Set pending .file done to true.
            pending_.file_done = true;
        // Follow the alternative path when the previous condition is false.
        } else if (message.result_code == WorkerResultCode::PLAYBACK_STOPPED ||
                   message.result_code ==
                       WorkerResultCode::PLAYBACK_FINISHED) {
            // Set pending .audio done to true.
            pending_.audio_done = true;
        // Follow the alternative path when the previous condition is false.
        } else if (message.result_code == WorkerResultCode::CAPTURE_RESUMED) {
            // Set pending .audio done to true.
            pending_.audio_done = true;
        // Follow the alternative path when the previous condition is false.
        } else {
            // Update the shared transport value atomically.
            transport_.store(Transport::Error);
            // Publish the final command result and clear Main's pending context.
            complete_operation(false, message.error_code);
            return;
        }
        // Test the condition pending_.stage == WorkflowStage::WaitingForWorkers && pending_.file_done &&.
        if (pending_.stage == WorkflowStage::WaitingForWorkers && pending_.file_done && pending_.audio_done) {
            // Set pending .stage to WorkflowStage::ResumingCapture.
            pending_.stage = WorkflowStage::ResumingCapture;
            // Test the condition !request_audio({AudioEngine::RequestKind::RESUME_CAPTURE,.
            if (!request_audio({AudioEngine::RequestKind::RESUME_CAPTURE, pending_.operation_id})) {
                // Update the shared transport value atomically.
                transport_.store(Transport::Error);
                // Call complete_operation with the arguments shown here.
                complete_operation(false, static_cast<uint8_t>(Error::Busy));
            }
        // Follow the alternative path when the previous condition is false.
        } else if (pending_.stage == WorkflowStage::ResumingCapture && pending_.file_done &&
                   pending_.audio_done) {
            // Update the shared transport value atomically.
            transport_.store(Transport::Live);
            // Publish the final command result and clear Main's pending context.
            complete_operation(false, pending_.error_code);
        }
        return;
    }
    // Test the condition pending_.kind == OperationKind::StopPlayback.
    if (pending_.kind == OperationKind::StopPlayback) {
        // Test the condition pending_.stage == WorkflowStage::ResumingCapture.
        if (pending_.stage == WorkflowStage::ResumingCapture) {
            // Test the condition message.result_code == WorkerResultCode::PLAYBACK_CLOSED.
            if (message.result_code == WorkerResultCode::PLAYBACK_CLOSED) {
                // Set pending .file done to true.
                pending_.file_done = true;
            // Follow the alternative path when the previous condition is false.
            } else if (message.result_code == WorkerResultCode::CAPTURE_RESUMED) {
                // Set pending .audio done to true.
                pending_.audio_done = true;
            }
            // Test the condition pending_.file_done && pending_.audio_done.
            if (pending_.file_done && pending_.audio_done) {
                // Publish the new shared transport value atomically.
                transport_.store(Transport::Error);
                // Publish the final command result and clear Main's pending context.
                complete_operation(false, pending_.error_code);
            }
            return;
        }
        // Test the condition message.result_code == WorkerResultCode::PLAYBACK_CLOSED.
        if (message.result_code == WorkerResultCode::PLAYBACK_CLOSED) {
            // Set pending .file done to true.
            pending_.file_done = true;
        // Follow the alternative path when the previous condition is false.
        } else if (message.result_code == WorkerResultCode::PLAYBACK_STOPPED ||
                   message.result_code ==
                       WorkerResultCode::PLAYBACK_FINISHED) {
            // Set pending .audio done to true.
            pending_.audio_done = true;
        // Follow the alternative path when the previous condition is false.
        } else {
            // Update the shared transport value atomically.
            transport_.store(Transport::Error);
            // Publish the final command result and clear Main's pending context.
            complete_operation(false, message.error_code);
            return;
        }
        // Test the condition pending_.file_done && pending_.audio_done.
        if (pending_.file_done && pending_.audio_done) {
            // Set pending .stage to WorkflowStage::ResumingCapture.
            pending_.stage = WorkflowStage::ResumingCapture;
            // Set pending .commit requested to true.
            pending_.commit_requested = true;
            // Test the condition !request_audio({AudioEngine::RequestKind::RESUME_CAPTURE,.
            if (!request_audio({AudioEngine::RequestKind::RESUME_CAPTURE, pending_.operation_id})) {
                // Update the shared transport value atomically.
                transport_.store(Transport::Error);
                // Call complete_operation with the arguments shown here.
                complete_operation(false, static_cast<uint8_t>(Error::Busy));
            }
        }
        return;
    }
}

// FLOWCHART: FileIO opened/closed the WAV -> Main enables/stops recording.
// Advance recording open/close only after the matching FileIO result.
void SystemController::handle_recording_result(const MainMessage& message) {
    // Allow the names in this namespace without repeating its prefix.
    using namespace phono::protocol;
    // Choose one branch from the supplied command/state value.
    switch (message.result_code) {
        // Handle the WorkerResultCode::OPEN_READY choice in this switch.
        case WorkerResultCode::OPEN_READY:
            // Test the condition pending_.kind != OperationKind::StartRecording.
            if (pending_.kind != OperationKind::StartRecording) {
                return;
            }
            // Test the condition !recording_buffer_.begin_session().
            if (!recording_buffer_.begin_session()) {
                // Set pending .error code to static_cast<uint8_t>(Error::Busy).
                pending_.error_code = static_cast<uint8_t>(Error::Busy);
                // Declare close request for this operation.
                FileIoManager::Request close_request;
                // Set close request.kind to FileIoManager::RequestKind::CLOSE_RECORD.
                close_request.kind = FileIoManager::RequestKind::CLOSE_RECORD;
                // Set close request.operation id to pending_.operation_id.
                close_request.operation_id = pending_.operation_id;
                // Test the condition !request_file(close_request).
                if (!request_file(close_request)) {
                    // Update the shared transport value atomically.
                    transport_.store(Transport::Error);
                    // Publish the final command result and clear Main's pending context.
                    complete_operation(false, pending_.error_code);
                }
                return;
            }
            // Update the shared active session value atomically.
            active_session_.store(pending_.argument);
            // Update the shared recording value atomically.
            recording_.store(true);
            // Update the shared transport value atomically.
            transport_.store(Transport::Recording);
            // Build and write the complete mode-plus-recording mask from Main's acknowledged state.
            update_leds();
            // Publish the final command result and clear Main's pending context.
            complete_operation(true);
            return;
        // Handle the WorkerResultCode::RECORD_CLOSED choice in this switch.
        case WorkerResultCode::RECORD_CLOSED:
            // Test the condition pending_.kind == OperationKind::StartRecording.
            if (pending_.kind == OperationKind::StartRecording) {
                // Update the shared recording value atomically.
                recording_.store(false);
                // Update the shared active session value atomically.
                active_session_.store(0);
                // Update the shared transport value atomically.
                transport_.store(Transport::Live);
                // Build and write the complete mode-plus-recording mask from Main's acknowledged state.
                update_leds();
                // Call complete_operation with the arguments shown here.
                // Convert to the explicitly stated numeric type for this API or record.
                complete_operation(false,
                                   pending_.error_code == 0
                                       ? static_cast<uint8_t>(Error::Busy)
                                       : pending_.error_code);
                return;
            }
            // Test the condition pending_.kind == OperationKind::EjectStorage.
            if (pending_.kind == OperationKind::EjectStorage) {
                // Test the condition message.error_code != 0.
                if (message.error_code != 0) {
                    // Update the shared transport value atomically.
                    transport_.store(Transport::Live);
                    // Publish the final command result and clear Main's pending context.
                    complete_operation(false, message.error_code);
                    return;
                }
                // Update the shared recording value atomically.
                recording_.store(false);
                // Update the shared active session value atomically.
                active_session_.store(0);
                // Declare eject request for this operation.
                FileIoManager::Request eject_request;
                // Set eject request.kind to FileIoManager::RequestKind::EJECT.
                eject_request.kind = FileIoManager::RequestKind::EJECT;
                // Set eject request.operation id to pending_.operation_id.
                eject_request.operation_id = pending_.operation_id;
                // Set pending .stage to WorkflowStage::EjectingStorage.
                pending_.stage = WorkflowStage::EjectingStorage;
                // Test the condition !request_file(eject_request).
                if (!request_file(eject_request)) {
                    // Update the shared transport value atomically.
                    transport_.store(Transport::Live);
                    // Publish the final command result and clear Main's pending context.
                    complete_operation(false, static_cast<uint8_t>(Error::Busy));
                }
                return;
            }
            // Test the condition pending_.kind != OperationKind::StopRecording.
            if (pending_.kind != OperationKind::StopRecording) {
                return;
            }
            // Update the shared recording value atomically.
            recording_.store(false);
            // Update the shared active session value atomically.
            active_session_.store(0);
            // Update the shared transport value atomically.
            transport_.store(Transport::Live);
            // Build and write the complete mode-plus-recording mask from Main's acknowledged state.
            update_leds();
            // Publish the final command result and clear Main's pending context.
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
    // Allow the names in this namespace without repeating its prefix.
    using namespace phono::protocol;
    // Choose one branch from the supplied command/state value.
    switch (message.result_code) {
        // Handle the WorkerResultCode::PLAYBACK_READY choice in this switch.
        case WorkerResultCode::PLAYBACK_READY:
        // Handle the WorkerResultCode::CAPTURE_SUSPENDED choice in this switch.
        case WorkerResultCode::CAPTURE_SUSPENDED:
            // Test the condition pending_.kind != OperationKind::StartPlayback ||.
            // Complete this expression or declaration.
            if (pending_.kind != OperationKind::StartPlayback || pending_.error_code != 0) return;
            // Test the condition message.result_code == WorkerResultCode::PLAYBACK_READY.
            if (message.result_code == WorkerResultCode::PLAYBACK_READY) {
                // Set pending .file done to true.
                pending_.file_done = true;
            // Follow the alternative path when the previous condition is false.
            } else {
                // Set pending .audio done to true.
                pending_.audio_done = true;
            }
            // Both workers must be ready before AudioDSP can start playback.
            // Test the condition pending_.file_done && pending_.audio_done &&.
            if (pending_.file_done && pending_.audio_done && !pending_.commit_requested) {
                // Set pending .commit requested to true.
                pending_.commit_requested = true;
                // Test the condition !request_audio({AudioEngine::RequestKind::START_PLAYBACK,.
                if (!request_audio({AudioEngine::RequestKind::START_PLAYBACK, pending_.operation_id})) {
                    // Undo partial playback preparation and report the failure.
                    fail_start_playback(static_cast<uint8_t>(Error::Busy));
                }
            }
            return;
        // Handle the WorkerResultCode::PLAYBACK_STARTED choice in this switch.
        case WorkerResultCode::PLAYBACK_STARTED:
            // Test the condition pending_.kind != OperationKind::StartPlayback.
            if (pending_.kind != OperationKind::StartPlayback) {
                return;
            }
            // Update the shared transport value atomically.
            transport_.store(Transport::Playback);
            // Publish the final command result and clear Main's pending context.
            complete_operation(true);
            return;
        // Handle the WorkerResultCode::PLAYBACK_CLOSED choice in this switch.
        case WorkerResultCode::PLAYBACK_CLOSED:
            // Test the condition pending_.kind == OperationKind::StartPlayback &&.
            if (pending_.kind == OperationKind::StartPlayback && pending_.error_code != 0) {
                // Set pending .file done to true.
                pending_.file_done = true;
                // Test the condition pending_.audio_done.
                if (pending_.audio_done) {
                    // Test the condition transport_.load() != Transport::Error.
                    if (transport_.load() != Transport::Error) {
                        // Update the shared transport value atomically.
                        transport_.store(Transport::Live);
                    }
                    // Publish the final command result and clear Main's pending context.
                    complete_operation(false, pending_.error_code);
                }
                return;
            }
            // Test the condition pending_.kind == OperationKind::EjectStorage.
            if (pending_.kind == OperationKind::EjectStorage) {
                // Test the condition pending_.stage != WorkflowStage::WaitingForWorkers.
                if (pending_.stage != WorkflowStage::WaitingForWorkers) {
                    return;
                }
                // Set pending .file done to true.
                pending_.file_done = true;
                // Test the condition pending_.audio_done.
                if (pending_.audio_done) {
                    // Set pending .stage to WorkflowStage::ResumingCapture.
                    pending_.stage = WorkflowStage::ResumingCapture;
                    // Test the condition !request_audio({AudioEngine::RequestKind::RESUME_CAPTURE,.
                    if (!request_audio({AudioEngine::RequestKind::RESUME_CAPTURE, pending_.operation_id})) {
                        // Update the shared transport value atomically.
                        transport_.store(Transport::Live);
                        // Call complete_operation with the arguments shown here.
                        complete_operation(false, static_cast<uint8_t>(Error::Busy));
                    }
                }
                return;
            }
            // Test the condition pending_.kind != OperationKind::StopPlayback.
            if (pending_.kind != OperationKind::StopPlayback) {
                return;
            }
            // Set pending .file done to true.
            pending_.file_done = true;
            // Test the condition pending_.stage == WorkflowStage::ResumingCapture.
            if (pending_.stage == WorkflowStage::ResumingCapture) {
                // Test the condition pending_.audio_done.
                if (pending_.audio_done) {
                    // Publish the new shared transport value atomically.
                    transport_.store(pending_.error_code == 0 ? Transport::Live : Transport::Error);
                    // Call complete_operation with the arguments shown here.
                    complete_operation(pending_.error_code == 0, pending_.error_code);
                }
                return;
            }
            // Test the condition pending_.audio_done && !pending_.commit_requested.
            if (pending_.audio_done && !pending_.commit_requested) {
                // Set pending .commit requested to true.
                pending_.commit_requested = true;
                // Set pending .stage to WorkflowStage::ResumingCapture.
                pending_.stage = WorkflowStage::ResumingCapture;
                // Test the condition !request_audio({AudioEngine::RequestKind::RESUME_CAPTURE,.
                if (!request_audio({AudioEngine::RequestKind::RESUME_CAPTURE, pending_.operation_id})) {
                    // Update the shared transport value atomically.
                    transport_.store(Transport::Error);
                    // Call complete_operation with the arguments shown here.
                    complete_operation(false, static_cast<uint8_t>(Error::Busy));
                }
            }
            return;
        // Handle the WorkerResultCode::PLAYBACK_STOPPED choice in this switch.
        case WorkerResultCode::PLAYBACK_STOPPED:
            // Test the condition pending_.kind == OperationKind::EjectStorage.
            if (pending_.kind == OperationKind::EjectStorage) {
                // Test the condition pending_.stage != WorkflowStage::WaitingForWorkers.
                if (pending_.stage != WorkflowStage::WaitingForWorkers) {
                    return;
                }
                // Set pending .audio done to true.
                pending_.audio_done = true;
                // Test the condition pending_.file_done.
                if (pending_.file_done) {
                    // Set pending .stage to WorkflowStage::ResumingCapture.
                    pending_.stage = WorkflowStage::ResumingCapture;
                    // Test the condition !request_audio({AudioEngine::RequestKind::RESUME_CAPTURE,.
                    if (!request_audio({AudioEngine::RequestKind::RESUME_CAPTURE, pending_.operation_id})) {
                        // Update the shared transport value atomically.
                        transport_.store(Transport::Live);
                        // Call complete_operation with the arguments shown here.
                        complete_operation(false, static_cast<uint8_t>(Error::Busy));
                    }
                }
                return;
            }
            // Test the condition pending_.kind != OperationKind::StopPlayback.
            if (pending_.kind != OperationKind::StopPlayback) {
                return;
            }
            // Test the condition pending_.stage != WorkflowStage::WaitingForWorkers.
            if (pending_.stage != WorkflowStage::WaitingForWorkers) {
                return;
            }
            // Set pending .audio done to true.
            pending_.audio_done = true;
            // Test the condition pending_.file_done && !pending_.commit_requested.
            if (pending_.file_done && !pending_.commit_requested) {
                // Set pending .commit requested to true.
                pending_.commit_requested = true;
                // Set pending .stage to WorkflowStage::ResumingCapture.
                pending_.stage = WorkflowStage::ResumingCapture;
                // Test the condition !request_audio({AudioEngine::RequestKind::RESUME_CAPTURE,.
                if (!request_audio({AudioEngine::RequestKind::RESUME_CAPTURE, pending_.operation_id})) {
                    // Update the shared transport value atomically.
                    transport_.store(Transport::Error);
                    // Call complete_operation with the arguments shown here.
                    complete_operation(false, static_cast<uint8_t>(Error::Busy));
                }
            }
            return;
        // Handle the WorkerResultCode::PLAYBACK_FINISHED choice in this switch.
        case WorkerResultCode::PLAYBACK_FINISHED:
            // Test the condition pending_.kind == OperationKind::EjectStorage &&.
            if (pending_.kind == OperationKind::EjectStorage &&
                pending_.argument ==
                    static_cast<uint32_t>(Transport::Playback) &&
                pending_.stage == WorkflowStage::WaitingForWorkers) {
                // Set pending .audio done to true.
                pending_.audio_done = true;
                // Test the condition pending_.file_done.
                if (pending_.file_done) {
                    // Set pending .stage to WorkflowStage::ResumingCapture.
                    pending_.stage = WorkflowStage::ResumingCapture;
                    // Test the condition !request_audio({AudioEngine::RequestKind::RESUME_CAPTURE,.
                    if (!request_audio({AudioEngine::RequestKind::RESUME_CAPTURE, pending_.operation_id})) {
                        // Update the shared transport value atomically.
                        transport_.store(Transport::Error);
                        // Call complete_operation with the arguments shown here.
                        complete_operation(false, static_cast<uint8_t>(Error::Busy));
                    }
                }
                return;
            }
            // Test the condition pending_.kind == OperationKind::StopPlayback &&.
            if (pending_.kind == OperationKind::StopPlayback &&
                pending_.stage == WorkflowStage::WaitingForWorkers) {
                // Set pending .audio done to true.
                pending_.audio_done = true;
                // Test the condition pending_.file_done && !pending_.commit_requested.
                if (pending_.file_done && !pending_.commit_requested) {
                    // Set pending .commit requested to true.
                    pending_.commit_requested = true;
                    // Set pending .stage to WorkflowStage::ResumingCapture.
                    pending_.stage = WorkflowStage::ResumingCapture;
                    // Test the condition !request_audio({AudioEngine::RequestKind::RESUME_CAPTURE,.
                    if (!request_audio({AudioEngine::RequestKind::RESUME_CAPTURE, pending_.operation_id})) {
                        // Update the shared transport value atomically.
                        transport_.store(Transport::Error);
                        // Call complete_operation with the arguments shown here.
                        complete_operation(false, static_cast<uint8_t>(Error::Busy));
                    }
                }
                return;
            }
            return;
        // Handle the WorkerResultCode::CAPTURE_RESUMED choice in this switch.
        case WorkerResultCode::CAPTURE_RESUMED:
            // Test the condition pending_.kind == OperationKind::StartPlayback &&.
            if (pending_.kind == OperationKind::StartPlayback && pending_.error_code != 0) {
                // Set pending .audio done to true.
                pending_.audio_done = true;
                // Test the condition pending_.file_done.
                if (pending_.file_done) {
                    // Test the condition transport_.load() != Transport::Error.
                    if (transport_.load() != Transport::Error) {
                        // Update the shared transport value atomically.
                        transport_.store(Transport::Live);
                    }
                    // Publish the final command result and clear Main's pending context.
                    complete_operation(false, pending_.error_code);
                }
                return;
            }
            // Test the condition pending_.kind == OperationKind::EjectStorage.
            if (pending_.kind == OperationKind::EjectStorage) {
                // Test the condition pending_.error_code != 0.
                if (pending_.error_code != 0) {
                    // Update the shared transport value atomically.
                    transport_.store(Transport::Live);
                    // Publish the final command result and clear Main's pending context.
                    complete_operation(false, pending_.error_code);
                    return;
                }
                // Declare eject request for this operation.
                FileIoManager::Request eject_request;
                // Set eject request.kind to FileIoManager::RequestKind::EJECT.
                eject_request.kind = FileIoManager::RequestKind::EJECT;
                // Set eject request.operation id to pending_.operation_id.
                eject_request.operation_id = pending_.operation_id;
                // Set pending .stage to WorkflowStage::EjectingStorage.
                pending_.stage = WorkflowStage::EjectingStorage;
                // Test the condition !request_file(eject_request).
                if (!request_file(eject_request)) {
                    // Update the shared transport value atomically.
                    transport_.store(Transport::Live);
                    // Publish the final command result and clear Main's pending context.
                    complete_operation(false, static_cast<uint8_t>(Error::Busy));
                }
                return;
            }
            // Test the condition pending_.kind == OperationKind::StopPlayback.
            if (pending_.kind == OperationKind::StopPlayback) {
                // Test the condition pending_.stage != WorkflowStage::ResumingCapture.
                if (pending_.stage != WorkflowStage::ResumingCapture) {
                    return;
                }
                // Set pending .audio done to true.
                pending_.audio_done = true;
                // Test the condition pending_.file_done.
                if (pending_.file_done) {
                    // Publish the new shared transport value atomically.
                    transport_.store(pending_.error_code == 0 ? Transport::Live : Transport::Error);
                    // Call complete_operation with the arguments shown here.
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
// Publish the final command result and clear Main's pending context.
void SystemController::complete_operation(bool success, uint8_t error_code) {
    // Test the condition !has_pending_operation_.
    if (!has_pending_operation_) {
        return;
    }
    // Initialize operation to pending_.
    const auto operation = pending_;
    // Mark pending operation as empty.
    has_pending_operation_ = false;
    // Test the condition !success && error_code != 0. If true, publish the current system error code atomically.
    if (!success && error_code != 0) set_error(error_code);
    // Test the condition operation.report_result.
    if (operation.report_result) {
        // Test the condition success.
        if (success) {
            // Call publish_command_result with the arguments shown here.
            publish_command_result(operation.command, phono::protocol::Result::Completed, 0);
        // Follow the alternative path when the previous condition is false.
        } else {
            // Call publish_command_result with the arguments shown here.
            // Declare error code for this operation.
            publish_command_result(operation.command, phono::protocol::Result::Failed, error_code);
        }
    }
    // Queue capability and State snapshots for Network rather than writing a socket.
    broadcastStatus();
}

// EOF uses the same asynchronous close/resume coordination as an explicit stop.
// Declare report result for this operation.
// Declare error code for this operation.
void SystemController::start_playback_cleanup(uint32_t operation_id, bool report_result, uint8_t error_code) {
    // Test the condition has_pending_operation_.
    if (has_pending_operation_) {
        return;
    }
    // Set pending to PendingOperation{}.
    pending_ = PendingOperation{};
    // Set pending .kind to OperationKind::StopPlayback.
    pending_.kind = OperationKind::StopPlayback;
    // Set pending .command to phono::protocol::CommandType::STOP_PLAYBACK.
    pending_.command = phono::protocol::CommandType::STOP_PLAYBACK;
    // Set pending .operation id to operation_id.
    pending_.operation_id = operation_id;
    // Set pending .error code to error_code.
    pending_.error_code = error_code;
    // Set pending .report result to report_result.
    pending_.report_result = report_result;
    // Set pending .commit requested to true.
    pending_.commit_requested = true;
    // Set pending .stage to WorkflowStage::ResumingCapture.
    pending_.stage = WorkflowStage::ResumingCapture;
    // Mark pending operation as available.
    has_pending_operation_ = true;
    // Update the shared transport value atomically.
    transport_.store(phono::protocol::Transport::Stopping);
    // Declare file request for this operation.
    FileIoManager::Request file_request;
    // Set file request.kind to FileIoManager::RequestKind::STOP_PLAYBACK.
    file_request.kind = FileIoManager::RequestKind::STOP_PLAYBACK;
    // Set file request.operation id to operation_id.
    file_request.operation_id = operation_id;
    // Test the condition !request_file(file_request).
    if (!request_file(file_request)) {
        // Set pending .file done to true.
        pending_.file_done = true;
        // Set pending .error code to static_cast<uint8_t>(.
        pending_.error_code = static_cast<uint8_t>(phono::protocol::Error::Busy);
        // Update the shared transport value atomically.
        transport_.store(phono::protocol::Transport::Error);
    }
    // Test the condition !request_audio({AudioEngine::RequestKind::RESUME_CAPTURE,.
    if (!request_audio({AudioEngine::RequestKind::RESUME_CAPTURE, operation_id})) {
        // Set pending .audio done to true.
        pending_.audio_done = true;
        // Set pending .error code to static_cast<uint8_t>(.
        pending_.error_code = static_cast<uint8_t>(phono::protocol::Error::Busy);
        // Update the shared transport value atomically.
        transport_.store(phono::protocol::Transport::Error);
    }
    // Test the condition pending_.file_done && pending_.audio_done.
    if (pending_.file_done && pending_.audio_done) {
        // Publish the final command result and clear Main's pending context.
        complete_operation(false, pending_.error_code);
    }
}

// Undo partial playback preparation and report the failure.
void SystemController::fail_start_playback(uint8_t error_code) {
    // Test the condition !has_pending_operation_ ||.
    if (!has_pending_operation_ || pending_.kind != OperationKind::StartPlayback) {
        return;
    }
    // Set pending .error code to error_code.
    pending_.error_code = error_code;
    // Set pending .commit requested to true.
    pending_.commit_requested = true;
    // Set pending .file done to false.
    pending_.file_done = false;
    // Set pending .audio done to false.
    pending_.audio_done = false;

    // Declare stop request for this operation.
    FileIoManager::Request stop_request;
    // Set stop request.kind to FileIoManager::RequestKind::STOP_PLAYBACK.
    stop_request.kind = FileIoManager::RequestKind::STOP_PLAYBACK;
    // Set stop request.operation id to pending_.operation_id.
    stop_request.operation_id = pending_.operation_id;
    // Test the condition !request_file(stop_request).
    if (!request_file(stop_request)) {
        // Set pending .file done to true.
        pending_.file_done = true;
        // Update the shared transport value atomically.
        transport_.store(phono::protocol::Transport::Error);
    }
    // Test the condition !request_audio({AudioEngine::RequestKind::RESUME_CAPTURE,.
    if (!request_audio({AudioEngine::RequestKind::RESUME_CAPTURE, pending_.operation_id})) {
        // Set pending .audio done to true.
        pending_.audio_done = true;
        // Update the shared transport value atomically.
        transport_.store(phono::protocol::Transport::Error);
    }
    // Test the condition pending_.file_done && pending_.audio_done.
    if (pending_.file_done && pending_.audio_done) {
        // Publish the final command result and clear Main's pending context.
        complete_operation(false, pending_.error_code);
    }
}

// sort() needs a comparison function. This keeps the callback explicit and named.
// Declare second for this operation.
static bool compare_file_names(const phono::protocol::FileEntry& first,
                               const phono::protocol::FileEntry& second) {
    // Return first.basename < second.basename to the caller.
    return first.basename < second.basename;
}

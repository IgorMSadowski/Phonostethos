/**
 * SystemController.h - implements th_Main: validation, worker coordination, authoritative state and LED masks.
 *
 * CONNECTIONS: SystemController.h declares the coordinator and owned objects; SystemController.cpp implements it. main.cpp starts it. It owns both sample buffers, all three managers and the DSP/LED objects, and handles worker results without blocking on worker I/O.
 *
 * FUNCTIONS:
 * - SystemController(): connect the owned resources/references used by this class.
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
 * - processMessage(): route MainMessage by kind to command handling or worker-result handling.
 * - handle_notification(): handle unsolicited worker/connection events outside an active GUI transition.
 * - handle_operation_error(): fail the matching transition and coordinate any required cleanup.
 * - handle_recording_result(): advance recording open/close only after the matching FileIO result.
 * - handle_playback_result(): advance playback preparation/stop through worker acknowledgements.
 * - complete_operation(): publish the final command result and clear Main's pending context.
 * - publish_status(): derive the storage/button capability packet from current authoritative state.
 * - publish_state(): serialize transport, mode, gain, storage, session and diagnostic counters.
 * - publish_command_result(): queue a final or pending acknowledgement for the GUI command.
 * - update_leds(): build and write the complete mode-plus-recording mask from Main's acknowledged state.
 * - handle_archive_result(): update the stable connection-scoped file-ID registry from FileIO's scan.
 * - start_playback_cleanup(): stop the consumer before FileIO closes/discards playback data.
 * - fail_start_playback(): undo partial playback preparation and report the failure.
 * - queue_archive_page(): prepare a bounded page of IDs and names for the GUI archive.
 * - set_error(): publish the current system error code atomically.
 * - set_main_thread_policy(): request CPU 0 affinity and SCHED_OTHER priority 0 with nice 0.
 * - request_file(): attempt delivery to FileIO's one-slot control mailbox.
 * - queue_file_request(): deliver a FileIO request or retain it in Main for a later retry.
 * - request_audio(): attempt delivery to AudioDSP's one-slot control mailbox.
 * - dispatch_deferred_operation_request(): retry Main's retained operation when the FileIO mailbox becomes free.
 * - dispatch_deferred_mount(): retry Main's retained storage-device request when FileIO can accept it.
 */

// API DOCUMENTATION FOR THIS FILE:
// POSIX threads: creation, joining, mutexes and condition variables:
// https://man7.org/linux/man-pages/man7/pthreads.7.html
// pthread mutex lock, try-lock and unlock:
// https://man7.org/linux/man-pages/man3/pthread_mutex_lock.3p.html
// Linux scheduling policies and real-time priorities:
// https://man7.org/linux/man-pages/man7/sched.7.html
// libudev contexts, device properties, enumeration and hotplug monitoring:
// https://www.freedesktop.org/software/systemd/man/latest/libudev.html
// These links document external library/OS APIs; project class methods are
// implemented in the corresponding project headers and source files.


// Compile these declarations once per translation unit, even if included repeatedly.
#pragma once

// Include the AudioEngine class/types used here; implements th_AudioDSP: live capture, filtered/gained output, stored playback and FFT publication.
#include "phonostethos/AudioEngine.h"
// Include the CircularBuffer class/types used here; implements the shared PCM16 circular sample buffer.
#include "phonostethos/CircularBuffer.h"
// Include the shared message queues and their payload types.
#include "phonostethos/Queues.h"
// Include the FileIoManager class/types used here; implements th_FileIO: WAV recording/playback, archive management and FAT32 USB storage operations.
#include "phonostethos/FileIoManager.h"
// Include the LedDriver class/types used here; wraps the LED character-device descriptor in user space.
#include "phonostethos/LedDriver.h"
// Include the NetworkManager class/types used here; implements th_Network and its protected outgoing ControlReplyQueue.
#include "phonostethos/NetworkManager.h"
// Include the RuntimeTypes class/types used here; defines shared audio constants, runtime options, telemetry and archive identities.
#include "phonostethos/RuntimeTypes.h"

// Include stable file-ID/name lookup tables.
#include <map>
// Include POSIX mutex and condition-variable types and operations.
#include <pthread.h>
// Include typed durations and monotonic deadlines.
#include <chrono>
// Include owned filenames, device paths and diagnostic text.
#include <string>
// Include variable-size byte frames and archive entry lists.
#include <vector>

// Forward-declare the opaque libudev type; its API definitions are included in SystemController.cpp.
struct udev;
// Forward-declare the opaque libudev type; its API definitions are included in SystemController.cpp.
struct udev_monitor;

// Allow the names in this namespace without repeating its prefix.
using namespace std;

// Keep these declarations in the project namespace and avoid global name collisions.
namespace phono_app {
// Main owns the system state; workers report results instead of changing that state.
// Declare SystemController and its related operations/state.
class SystemController {
// The class operations callable by other code.
public:
    // Connect the owned resources/references used by this class.
    explicit SystemController(const Options& options);
    ~SystemController();

    // REPORT 3.4.2: design operations, in the same order as the report.
    // Prepare shared resources, create the three worker pthreads and check audio readiness.
    bool initSystem();
    // Execute this class's thread loop in the order shown in its flowchart.
    void run();
    // Validate a decoded GUI command and dispatch its named system operation.
    void processCommand(const phono::protocol::CommandPacket& request);
    // Match a worker result to the pending operation before committing system state.
    void handleWorkerResult(const MainMessage& message);
    // Publish the selected filter mode under the configuration mutex.
    void setMode(FilterMode mode);
    // Publish a validated gain code; AudioDSP converts it to a multiplier.
    void setGain(int gain);
    // Ask FileIO to open a new WAV and keep recording disabled until OPEN_READY.
    void startRecording();
    // Close the producer gate and let FileIO drain and finalize the recording.
    void stopRecording();
    // Resolve a file ID and coordinate capture suspension and WAV prefill.
    void startPlayback(uint32_t file_id);
    // Coordinate playback stop, file closure and return to microphone capture.
    void stopPlayback();
    // Resolve the selected file ID and request deletion in FileIO.
    void deleteRecording(uint32_t file_id);
    // Request an archive scan or queue the requested page of an existing scan.
    void listFiles(uint32_t cursor);
    // Synchronize and unmount storage in FileIO, or request that operation from Main.
    void ejectStorage();
    // Subscribe to Linux block-device events and obtain the monitor descriptor.
    bool initUdevMonitor();
    // Poll udev without blocking and retain storage requests for FileIO.
    void checkUsbEvents();
    // Queue capability and State snapshots for Network rather than writing a socket.
    void broadcastStatus();
    // Build a mode/date/time/counter WAV name without overwriting an existing file.
    string generateFilename(FilterMode mode);

    // Service teardown is separate from normal GUI operation.
    // Request teardown and join workers before destroying their shared resources.
    void stop();

// Internal helpers and state used by this class.
private:
    // Give the following named choices distinct typed values.
    enum class OperationKind {
        // Name this field, choice or argument: Start Recording.
        StartRecording,
        // Name this field, choice or argument: Stop Recording.
        StopRecording,
        // Name this field, choice or argument: Start Playback.
        StartPlayback,
        // Name this field, choice or argument: Stop Playback.
        StopPlayback,
        // Name this field, choice or argument: List Archive.
        ListArchive,
        // Name this field, choice or argument: Delete Recording.
        DeleteRecording,
        // Name this field, choice or argument: Eject Storage.
        EjectStorage,
    };

    // Give the following named choices distinct typed values.
    enum class WorkflowStage {
        // Name this field, choice or argument: Waiting For Workers.
        WaitingForWorkers,
        // Name this field, choice or argument: Resuming Capture.
        ResumingCapture,
        // Name this field, choice or argument: Ejecting Storage.
        EjectingStorage,
    };

    // Main keeps one unfinished GUI operation. Results arrive later through CommandQueue.
    // Group the related fields in one plain data record.
    struct PendingOperation {
        // Declare kind for this operation.
        OperationKind kind;
        // Declare command for this operation.
        phono::protocol::CommandType command;
        // Declare operation id for this operation.
        uint32_t operation_id;
        // Initialize argument to 0.
        uint32_t argument = 0;
        // FileIO has acknowledged its part.
        bool file_done = false;
        // AudioDSP has acknowledged its part.
        bool audio_done = false;
        // Initialize error code to 0.
        uint8_t error_code = 0;
        // Initialize report result to true.
        bool report_result = true;
        // Prevent duplicate transition requests.
        bool commit_requested = false;
        // Initialize stage to WorkflowStage::WaitingForWorkers.
        WorkflowStage stage = WorkflowStage::WaitingForWorkers;
    };


    // Declare options for this class instance.
    const Options& options_;
    // Selected filter code; Main writes it and AudioDSP reads a configuration snapshot.
    atomic<unsigned> mode_{static_cast<unsigned>(FilterMode::GENERAL)};
    // Selected gain CODE, not necessarily the numeric multiplier; convert 101/102/103 before DSP.
    atomic<unsigned> gain_{1};
    // Shared recording-enabled flag; the buffer gate is checked under its own mutex too.
    atomic<bool> recording_{false};
    // Current protocol error value sent in server status/state.
    atomic<unsigned> error_code_{0};
    // Remember a device-interface failure; this is not physical LED feedback.
    atomic<bool> led_error_{false};
    // One transport enum represents LIVE/RECORDING/PLAYBACK/transitions/error without conflicting booleans.
    atomic<phono::protocol::Transport> transport_{
        // Complete this expression or declaration.
        phono::protocol::Transport::Live};
    // Recording session number or active playback file ID, according to transport state.
    atomic<uint32_t> active_session_{0};
    // Count visualization updates skipped when the channel is busy or disconnected.
    atomic<uint32_t> dropped_telemetry_{0};
    // Count failed recording-buffer pushes; those failures must remain visible.
    atomic<uint32_t> recording_overruns_{0};
    // Main's acknowledged audio availability, updated from worker results.
    atomic<bool> audio_ready_{false};
    // Let startup distinguish a received audio result from the startup timeout.
    atomic<bool> audio_init_complete_{false};
    // Separate present/mounted/readable/writable/free-space bits used to derive GUI capabilities.
    uint8_t storage_flags_ = 0;
    // ================= THREAD COMMUNICATION MAP =================
    // QUEUE:   Network + FileIO + AudioDSP -> command_queue_ -> Main
    // QUEUE:   Main -> network_.control_replies_ -> Network -> GUI TCP socket
    // QUEUE:   AudioDSP -> data_queue_ -> Network (latest waveform/FFT only)
    // MAILBOX: Main -> writer_.mailbox_ -> FileIO (one unprocessed Request)
    // MAILBOX: Main -> audio_.request_ -> AudioDSP (one unprocessed Request)
    // BUFFER:  AudioDSP PUSH -> recording_buffer_ -> FileIO POP
    // BUFFER:  FileIO PUSH -> playback_buffer_ -> AudioDSP POP
    // The queues/buffers below are actual objects, shared by reference with workers.
    // The two request mailboxes are declared in FileIoManager.h and AudioEngine.h.
    // ============================================================
    // SHARED CONFIGURATION: Main writes mode/gain; AudioDSP reads a snapshot.
    // The mutex protects that snapshot; there is no configuration message queue.
    // Protect the mode/gain pair while Main publishes and AudioDSP copies it.
    pthread_mutex_t configuration_mutex_{};
    // Recording samples: AudioDSP -> FileIO.
    CircularBuffer recording_buffer_;
    // Playback samples: FileIO -> AudioDSP.
    CircularBuffer playback_buffer_;
    // Main's incoming commands/results.
    CommandQueue command_queue_;
    // Network's latest visualization snapshot.
    DataQueue data_queue_;
    // Main uses this user-space wrapper to write complete masks to the kernel driver.
    LedDriver led_driver_;
    // The FileIoManager object that owns th_FileIO, its mailbox and all WAV handles.
    FileIoManager writer_;
    // Destruction is in reverse order: AudioDSP joins before the FFT plan is destroyed.
    // Main-owned DSP/FFTW state; only AudioDSP processes audio with it.
    DspProcessor dsp_processor_;
    // The AudioEngine object that owns th_AudioDSP and its control mailbox.
    AudioEngine audio_;
    // The NetworkManager object that owns th_Network, TCP descriptors and ControlReplyQueue.
    NetworkManager network_;
    // Resolve a GUI file ID to the saved basename/metadata identity.
    map<uint32_t, ArchiveIdentity> archive_by_id_;
    // Keep a recording's ID stable when refreshing this connection's archive.
    map<string, uint32_t> archive_id_by_name_;
    // The sorted ID/name records used to build archive reply pages.
    vector<phono::protocol::FileEntry> archive_entries_;
    // Allocate connection-scoped file IDs without treating the current row index as identity.
    uint32_t next_file_id_ = 1;
    // Recording filename suffix counter; exclusive file creation prevents overwrite after reboot.
    uint32_t next_session_id_ = 1;
    // Correlation counter for worker results; unrelated to the filename or GUI file ID.
    uint32_t next_operation_id_ = 1;
    // MAIN'S OWN BOOKKEEPING: which GUI operation is awaiting worker results.
    // Main alone uses this record. Workers return MainMessage objects through
    // CommandQueue; they do not write directly into pending_.
    // Main-only record of the accepted operation and the worker acknowledgements still needed.
    PendingOperation pending_{};
    // True until that operation completes.
    bool has_pending_operation_ = false;
    // Initialize initialized to false.
    bool initialized_ = false;
    // Initialize stopping to false.
    bool stopping_ = false;
    // Next monotonic deadline for a periodic storage-capability refresh.
    chrono::steady_clock::time_point next_storage_check_{};
    // Initialize udev context to nullptr.
    udev* udev_context_ = nullptr;
    // Initialize udev monitor to nullptr.
    udev_monitor* udev_monitor_ = nullptr;
    // Monitor descriptor, or -1 when the monitor is unavailable/closed.
    int udev_fd_ = -1;
    // MAILBOX DELIVERY: all send/retry helpers are implemented together in the .cpp.
    // MAIN'S RETRY RECORDS: retain a FileIO request if its mailbox is occupied.
    // Only Main uses these local slots. dispatch_deferred_* retries delivery;
    // the shared FileIO mailbox itself is writer_.mailbox_ in FileIoManager.h.
    // Main-only retry record when FileIO's shared mailbox is temporarily occupied.
    FileIoManager::Request deferred_operation_request_{};
    // Mark deferred operation as empty.
    bool has_deferred_operation_ = false;
    // Main-only retry record for a udev mount/removal/capability request.
    FileIoManager::Request deferred_storage_request_{};
    // Mark deferred storage as empty.
    bool has_deferred_storage_ = false;
    // Declare command for this operation.
    // Declare argument for this operation.
    // ==================== PRIVATE HELPER METHODS ====================
    uint32_t begin_operation(OperationKind kind, phono::protocol::CommandType command, uint32_t argument);
    // Route MainMessage by kind to command handling or worker-result handling.
    void processMessage(const MainMessage& message);
    // Handle unsolicited worker/connection events outside an active GUI transition.
    bool handle_notification(const MainMessage& message);
    // Fail the matching transition and coordinate any required cleanup.
    void handle_operation_error(const MainMessage& message);
    // Advance recording open/close only after the matching FileIO result.
    void handle_recording_result(const MainMessage& message);
    // Advance playback preparation/stop through worker acknowledgements.
    void handle_playback_result(const MainMessage& message);
    // Publish the final command result and clear Main's pending context.
    void complete_operation(bool success, uint8_t error_code = 0);
    // Derive the storage/button capability packet from current authoritative state.
    void publish_status();
    // Serialize transport, mode, gain, storage, session and diagnostic counters.
    void publish_state();
    // Declare result for this operation.
    // Declare detail for this operation.
    void publish_command_result(phono::protocol::CommandType command,
                                phono::protocol::Result result,
                                uint32_t detail);
    // Build and write the complete mode-plus-recording mask from Main's acknowledged state.
    void update_leds();
    // Update the stable connection-scoped file-ID registry from FileIO's scan.
    void handle_archive_result(const MainMessage& message);
    // Declare report result for this operation.
    // Initialize error code to 0).
    void start_playback_cleanup(uint32_t operation_id, bool report_result, uint8_t error_code = 0);
    // Undo partial playback preparation and report the failure.
    void fail_start_playback(uint8_t error_code);
    // Prepare a bounded page of IDs and names for the GUI archive.
    void queue_archive_page(uint32_t cursor);
    // Publish the current system error code atomically.
    void set_error(uint8_t error_code);
    // Request CPU 0 affinity and SCHED_OTHER priority 0 with nice 0.
    void set_main_thread_policy();
    // Submit to FileIO's one slot.
    bool request_file(FileIoManager::Request request);
    // Submit or retain for retry.
    bool queue_file_request(FileIoManager::Request request);
    // Submit to AudioDSP's one slot.
    bool request_audio(AudioEngine::Request request);
    // Retry Main's retained storage operation.
    void dispatch_deferred_operation_request();
    // Retry Main's retained mount/device request.
    void dispatch_deferred_mount();

};
}

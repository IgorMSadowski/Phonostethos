/**
 * SystemController.h - Main thread: coordinates audio, storage, network and LED state.
 *
 * Connections:
 * SystemController.cpp implements the declared functions.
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
// Linux scheduling policies and real-time priorities:
// https://man7.org/linux/man-pages/man7/sched.7.html
// libudev contexts, device properties, enumeration and hotplug monitoring:
// https://www.freedesktop.org/software/systemd/man/latest/libudev.html

// Prevent repeated inclusion of this header.
#pragma once

// Implements th_AudioDSP: live capture, filtered/gained output, stored playback and FFT publication.
#include "phonostethos/AudioEngine.h"
// Implements the shared PCM16 circular sample buffer.
#include "phonostethos/CircularBuffer.h"
// The shared message queues and their payload types.
#include "phonostethos/Queues.h"
// Implements th_FileIO: WAV recording/playback, archive management and FAT32 USB storage operations.
#include "phonostethos/FileIoManager.h"
// Wraps the LED character-device descriptor in user space.
#include "phonostethos/LedDriver.h"
// Implements th_Network and its protected outgoing ControlReplyQueue.
#include "phonostethos/NetworkManager.h"
// Defines shared audio constants, runtime options, telemetry and archive identities.
#include "phonostethos/RuntimeTypes.h"

// Stable file-ID/name lookup tables.
#include <map>
// POSIX mutex and condition-variable APIs.
#include <pthread.h>
// Durations and monotonic deadlines.
#include <chrono>
// Strings for filenames, device paths and messages.
#include <string>
// Variable-size byte frames and archive entry lists.
#include <vector>

// Forward-declare the opaque libudev type; its API definitions are included in SystemController.cpp.
struct udev;
// Forward-declare the opaque libudev type; its API definitions are included in SystemController.cpp.
struct udev_monitor;

using namespace std;

// Main owns the system state; workers report results instead of changing that state.
class SystemController {
public:
    // Connect the owned resources/references used by this class.
    explicit SystemController(const Options& options);
    // Stop the workers and release controller resources.
    ~SystemController();

    // Prepare shared resources, create the three worker pthreads and check audio readiness.
    bool initSystem();
    // Run the worker thread.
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
    // Queue the updated state for Network.
    void broadcastStatus();
    // Build a mode/date/time/counter WAV name without overwriting an existing file.
    string generateFilename(FilterMode mode);

    // Service teardown is separate from normal GUI operation.
    // Stop the worker and join it before releasing resources.
    void stop();

private:
    // Operations tracked by Main until their worker results arrive.
    enum class OperationKind {
        // Start-recording workflow.
        StartRecording,
        // Stop-recording workflow.
        StopRecording,
        // Playback preparation workflow.
        StartPlayback,
        // Playback shutdown workflow.
        StopPlayback,
        // Archive listing operation.
        ListArchive,
        // Archive deletion operation.
        DeleteRecording,
        // Storage ejection workflow.
        EjectStorage,
    };

    // Stages of a multi-step operation.
    enum class WorkflowStage {
        // Wait for the requested worker results.
        WaitingForWorkers,
        // Wait for microphone capture to resume.
        ResumingCapture,
        // Wait for FileIO to eject storage.
        EjectingStorage,
    };

    // Main keeps one unfinished GUI operation. Results arrive later through CommandQueue.
    // Main's context for an operation awaiting worker results.
    struct PendingOperation {
        // Type of pending operation.
        OperationKind kind;
        // Original GUI command associated with the operation.
        phono::protocol::CommandType command;
        // Identifier used to match a worker result to the operation.
        uint32_t operation_id;
        // Command argument or active session/file ID.
        uint32_t argument = 0;
        // FileIO has acknowledged its part.
        bool file_done = false;
        // AudioDSP has acknowledged its part.
        bool audio_done = false;
        // Error retained until the operation completes.
        uint8_t error_code = 0;
        // Whether to send a final result to the GUI.
        bool report_result = true;
        // Prevent duplicate transition requests.
        bool commit_requested = false;
        // Current stage of the operation.
        WorkflowStage stage = WorkflowStage::WaitingForWorkers;
    };

    // Reference to the server startup settings.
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

    bool initialized_ = false;

    bool stopping_ = false;
    // Next monotonic deadline for a periodic storage-capability refresh.
    chrono::steady_clock::time_point next_storage_check_{};

    udev* udev_context_ = nullptr;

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

    // ==================== PRIVATE HELPERS ====================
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
    // Complete the pending command.
    void complete_operation(bool success, uint8_t error_code = 0);
    // Derive the storage/button capability packet from current authoritative state.
    void publish_status();
    // Serialize transport, mode, gain, storage, session and diagnostic counters.
    void publish_state();

    // Queue a result for the GUI command.
    void publish_command_result(phono::protocol::CommandType command,
                                phono::protocol::Result result,
                                uint32_t detail);
    // Write the current mode and recording LED mask.
    void update_leds();
    // Update the stable connection-scoped file-ID registry from FileIO's scan.
    void handle_archive_result(const MainMessage& message);

    // Coordinate stopping playback and closing the WAV.
    void start_playback_cleanup(uint32_t operation_id, bool report_result, uint8_t error_code = 0);
    // Undo partial playback preparation and report the failure.
    void fail_start_playback(uint8_t error_code);
    // Prepare a bounded page of IDs and names for the GUI archive.
    void queue_archive_page(uint32_t cursor);
    // Store the system error atomically.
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

/**
 * FileIoManager.h - implements th_FileIO: WAV recording/playback, archive management and FAT32 USB storage operations.
 *
 * CONNECTIONS: FileIoManager.h declares the class; FileIoManager.cpp implements it. SystemController posts one-slot mailbox requests. FileIO pops recording samples, pushes playback samples and reports completion through CommandQueue.
 *
 * FUNCTIONS:
 * - openRecordFile(): create a new WAV exclusively so an existing recording is never overwritten.
 * - openPlaybackFile(): open the resolved WAV and reject an unsupported channel count, rate or sample format.
 * - writeChunk(): write the requested PCM16 sample count through libsndfile and return the actual count.
 * - readChunk(): read at most the requested PCM16 sample count through libsndfile.
 * - deleteRecordFile(): check the server-resolved basename and remove that recording.
 * - closeFile(): check libsndfile flush/finalization and close any open WAV handles/descriptors.
 * - getFileList(): scan storage and return sorted WAV basenames.
 * - ejectStorage(): synchronize and unmount storage in FileIO, or request that operation from Main.
 * - start(): create this worker pthread once and retain its handle for joining.
 * - stop(): request teardown and join workers before destroying their shared resources.
 * - request(): put one control record into the worker mailbox if its slot is free.
 * - run(): execute this class's thread loop in the order shown in its flowchart.
 * - set_file_thread_policy(): request CPU 2 affinity and SCHED_FIFO priority 50.
 * - storage_available(): check whether the configured storage path is currently usable.
 * - post_result(): construct a MainMessage and enqueue completion or error through CommandQueue.
 * - post_storage_status(): derive storage capabilities in FileIO and report them to Main.
 * - write_recording(): pop recorded samples and write/check them outside the sample-buffer mutex.
 * - read_playback(): read WAV samples and push them into the playback buffer for AudioDSP.
 * - take_request(): copy a mailbox request locally and free its slot under the mailbox mutex.
 * - process_request(): dispatch a FileIO control request after releasing the mailbox mutex.
 * - finish_recording(): drain and finalize a recording, then send its worker result to Main.
 * - prepare_playback(): validate the selected file identity, open the WAV and prefill the playback buffer.
 * - list_archive(): scan files and attach their identities to an archive-ready result.
 * - mount_storage(): validate and mount a supported USB filesystem in FileIO.
 * - handle_removed_storage(): stop affected file activity and report unavailable storage.
 * - threadEntry(): recover the object pointer passed to pthread_create and call its worker loop.
 */

// API DOCUMENTATION FOR THIS FILE:
// libsndfile: SNDFILE/SF_INFO, WAV open, sample I/O, errors and checked close:
// https://libsndfile.github.io/libsndfile/api.html
// POSIX threads: creation, joining, mutexes and condition variables:
// https://man7.org/linux/man-pages/man7/pthreads.7.html
// pthread mutex lock, try-lock and unlock:
// https://man7.org/linux/man-pages/man3/pthread_mutex_lock.3p.html
// Condition waits: mutex release/reacquisition and absolute timeouts:
// https://man7.org/linux/man-pages/man3/pthread_cond_timedwait.3p.html
// Linux scheduling policies and real-time priorities:
// https://man7.org/linux/man-pages/man7/sched.7.html
// These links document external library/OS APIs; project class methods are
// implemented in the corresponding project headers and source files.


// Compile these declarations once per translation unit, even if included repeatedly.
#pragma once

// Include the CircularBuffer class/types used here; implements the shared PCM16 circular sample buffer.
#include "phonostethos/CircularBuffer.h"
// Include the shared message queues and their payload types.
#include "phonostethos/Queues.h"
// Include the RuntimeTypes class/types used here; defines shared audio constants, runtime options, telemetry and archive identities.
#include "phonostethos/RuntimeTypes.h"

// Include POSIX mutex and condition-variable types and operations.
#include <pthread.h>

// Include libsndfile WAV handles, format descriptors and PCM read/write APIs.
#include <sndfile.h>

// Allow the names in this namespace without repeating its prefix.
using namespace std;

// Keep these declarations in the project namespace and avoid global name collisions.
namespace phono_app {
// FileIO worker: owns WAV handles, storage checks, archive operations and eject.
// Declare FileIoManager and its related operations/state.
class FileIoManager {
// The class operations callable by other code.
public:
    // Give the following named choices distinct typed values.
    enum class RequestKind {
        // Name this field, choice or argument: Open Recording.
        OPEN_RECORD,
        // Name this field, choice or argument: Close Recording.
        CLOSE_RECORD,
        // Name this field, choice or argument: Prepare Playback.
        PREPARE_PLAYBACK,
        // Name this field, choice or argument: Stop Playback.
        STOP_PLAYBACK,
        // Name this field, choice or argument: LIST.
        LIST,
        // Name this field, choice or argument: DELETE.
        DELETE,
        // Name this field, choice or argument: EJECT.
        EJECT,
        // Name this field, choice or argument: MOUNT.
        MOUNT,
        // Name this field, choice or argument: Device Removed.
        DEVICE_REMOVED,
        // Name this field, choice or argument: Refresh Storage.
        REFRESH_STORAGE,
    };

    // The control mailbox stores one of these records plus has_mailbox_request_.
    // Main writes the record under mailbox_mutex_; FileIO takes it under that mutex.
    // Group the related fields in one plain data record.
    struct Request {
        // Which storage operation the worker must do.
        RequestKind kind = RequestKind::LIST;
        // Returned in the result so Main can match this request.
        uint32_t operation_id = 0;
        // Recording pathname or USB device node, depending on kind.
        filesystem::path path;
        // Mount request's Linux filesystem type, such as vfat.
        string filesystem_type;
        // Validated archive file to play or delete.
        ArchiveIdentity identity;
    };

    // Call FileIoManager with the arguments shown here.
    // Declare recording for this operation.
    FileIoManager(const Options& options, CommandQueue& messages,
                  CircularBuffer& recording, CircularBuffer& playback);
    ~FileIoManager();

    // REPORT 3.4.2: WAV/storage operations, executed only by th_FileIO.
    // Create a new WAV exclusively so an existing recording is never overwritten.
    bool openRecordFile(const string& filename);
    // Open the resolved WAV and reject an unsupported channel count, rate or sample format.
    bool openPlaybackFile(const string& filename);
    // Write the requested PCM16 sample count through libsndfile and return the actual count.
    sf_count_t writeChunk(const int16_t* data, sf_count_t count);
    // Read at most the requested PCM16 sample count through libsndfile.
    sf_count_t readChunk(int16_t* data, sf_count_t count);
    // Check the server-resolved basename and remove that recording.
    bool deleteRecordFile(const string& filename);
    // Check libsndfile flush/finalization and close any open WAV handles/descriptors.
    bool closeFile();
    // Scan storage and return sorted WAV basenames.
    vector<string> getFileList();
    // Synchronize and unmount storage in FileIO, or request that operation from Main.
    bool ejectStorage();

    // Lifecycle and one-slot mailbox API, called by Main.
    // Create this worker pthread once and retain its handle for joining.
    bool start();
    // Request teardown and join workers before destroying their shared resources.
    void stop();
    // Put one control record into the worker mailbox if its slot is free.
    bool request(Request request);

// Internal helpers and state used by this class.
private:
    // Worker loop follows the thread flowchart.
    // Execute this class's thread loop in the order shown in its flowchart.
    void run();

    // FileIO-only libsndfile recording handle; nullptr means no recording WAV is open.
    SNDFILE* recording_file_ = nullptr;
    // FileIO-only libsndfile playback handle; nullptr means no playback WAV is open.
    SNDFILE* playback_file_ = nullptr;
    // Recording descriptor retained separately so final synchronization/close can be checked.
    int recording_fd_ = -1;
    // Read-only playback descriptor; -1 means it has not been opened or is closed.
    int playback_fd_ = -1;
    // FileIO must continue consuming recording samples while this flag is true.
    bool recording_active_ = false;
    // This execution context is currently handling stored playback.
    bool playback_active_ = false;
    // Correlation ID returned with this recording's completion/error.
    uint32_t recording_operation_ = 0;
    // Correlation ID returned with this playback's completion/error.
    uint32_t playback_operation_ = 0;
    // Classified protocol error retained when a storage helper reports failure.
    uint8_t last_error_ = 0;

    // Declare options for this class instance.
    const Options& options_;
    // SHARED REFERENCES: SystemController passes these existing objects to FileIO.
    // RESULT QUEUE: both methods publish into Main's one shared CommandQueue.
    // FileIO enqueues results/errors -> Main.
    CommandQueue& messages_;
    // SAMPLE BUFFERS: transfer data in these methods; do disk I/O outside their locks.
    // Shared recording-enabled flag; the buffer gate is checked under its own mutex too.
    CircularBuffer& recording_;
    // FileIO PUSHES samples consumed by AudioDSP.
    CircularBuffer& playback_;

    // ================= MAILBOX: Main -> FileIO ===================
    // Storage is ONE Request struct + an occupied flag, protected by a mutex.
    // SEND: request() copies into the free slot and signals mailbox_ready_.
    // TAKE: take_request() copies it locally and clears the occupied flag under the mutex.
    // DO:   process_request() handles the local copy after releasing the mutex.
    // The condition variable wakes an idle FileIO worker; the actual request
    // remains in mailbox_. A signal itself does not contain or save a command.
    // Request handlers below run after take_request() has released the mailbox mutex.
    // Protect the FileIO request struct, occupied flag and stopping state.
    pthread_mutex_t mailbox_mutex_{};
    // Wake an idle FileIO worker; the request itself remains in mailbox_.
    pthread_cond_t mailbox_ready_{};
    // The one shared control-message slot.
    Request mailbox_{};
    // true = unprocessed request; false = free.
    bool has_mailbox_request_ = false;
    // Initialize stopping to false.
    // ============================================================
    bool stopping_ = false;
    // Remember a recording failure while remaining data is drained/finalized.
    atomic<uint8_t> recording_error_{0};
    // Device node currently associated with the configured storage mount point.
    string mounted_device_;
    // Remember surprise removal until the obsolete mount is released.
    bool storage_removed_ = false;
    // POSIX pthread handle created by start and later passed to pthread_join.
    pthread_t worker_{};
    // Track whether a pthread was actually created and must be joined.
    bool worker_started_ = false;
    // Request CPU 2 affinity and SCHED_FIFO priority 50.
    // ==================== PRIVATE HELPER METHODS ====================
    void set_file_thread_policy();
    // Check whether the configured storage path is currently usable.
    bool storage_available() const;
    // Construct a MainMessage and enqueue completion or error through CommandQueue.
    void post_result(WorkerResultCode code, uint32_t operation_id, uint8_t error = 0);
    // Derive storage capabilities in FileIO and report them to Main.
    void post_storage_status(WorkerResultCode code, uint32_t operation_id);
    // Pop recording samples and write the WAV.
    bool write_recording();
    // Read the WAV and push playback samples.
    void read_playback();
    // 1 = request, 0 = normal work, -1 = stop.
    int take_request(Request& request);
    // Dispatch a FileIO control request after releasing the mailbox mutex.
    void process_request(const Request& request);
    // Drain and finalize a recording, then send its worker result to Main.
    void finish_recording(const Request& request);
    // Validate the selected file identity, open the WAV and prefill the playback buffer.
    void prepare_playback(const Request& request);
    // Scan files and attach their identities to an archive-ready result.
    void list_archive(const Request& request);
    // Validate and mount a supported USB filesystem in FileIO.
    void mount_storage(const Request& request);
    // Stop affected file activity and report unavailable storage.
    void handle_removed_storage(const Request& request);
    // Recover the object pointer passed to pthread_create and call its worker loop.
    static void* threadEntry(void* context);

};
}

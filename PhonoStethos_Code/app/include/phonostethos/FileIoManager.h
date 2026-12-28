/**
 * FileIoManager.h - FileIO worker: WAV recording, playback, archive and USB storage.
 *
 * Connections:
 * FileIoManager.cpp implements the declared functions.
 * SystemController submits requests through the FileIO mailbox.
 * AudioDSP pushes recording samples and pops playback samples; FileIO does the reverse.
 * libsndfile handles WAV files. Worker results reach Main through CommandQueue.
 *
 * Functions and data:
 * - openRecordFile(), openPlaybackFile(), closeFile(): open, validate and close WAV files.
 * - writeChunk(), readChunk(): transfer a block of PCM samples via libsndfile.
 * - getFileList(), deleteRecordFile(), ejectStorage(): manage recordings and the USB drive.
 * - start(), stop(), run(): create, execute and join the FileIO worker.
 * - request(), take_request(), process_request(): submit, receive and dispatch mailbox requests.
 * - threadEntry(), set_file_thread_policy(): enter the worker and set CPU 2 / FIFO 50.
 * - write_recording(), finish_recording(): consume the recording buffer and finalize the WAV.
 * - prepare_playback(), read_playback(): open the selected WAV and fill the playback buffer.
 * - list_archive(): scan WAV files and attach their file identities.
 * - mount_storage(), handle_removed_storage(): manage USB insertion and removal.
 * - storage_available(), mounted_source(), same_file(): check storage and file identity.
 * - post_result(), post_storage_status(): return operation results and capabilities to Main.
 */

// API references:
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

// Prevent repeated inclusion of this header.
#pragma once

// Implements the shared PCM16 circular sample buffer.
#include "phonostethos/CircularBuffer.h"
// The shared message queues and their payload types.
#include "phonostethos/Queues.h"
// Defines shared audio constants, runtime options, telemetry and archive identities.
#include "phonostethos/RuntimeTypes.h"

// POSIX mutex and condition-variable APIs.
#include <pthread.h>

// Libsndfile WAV handles, format descriptors and PCM read/write APIs.
#include <sndfile.h>

using namespace std;

// FileIO worker: owns WAV handles, storage checks, archive operations and eject.
class FileIoManager {
public:
    // Control operations accepted by the worker mailbox.
    enum class RequestKind {
        // Open the recording WAV.
        OPEN_RECORD,
        // Drain and close the recording WAV.
        CLOSE_RECORD,
        // Validate and prefill the selected playback WAV.
        PREPARE_PLAYBACK,
        // Stop playback and return to live capture.
        STOP_PLAYBACK,
        // Scan the archive.
        LIST,
        // Delete the selected recording.
        DELETE,
        // Unmount USB storage.
        EJECT,
        // Mount the USB filesystem.
        MOUNT,
        // Handle physical USB removal.
        DEVICE_REMOVED,
        // Refresh storage information.
        REFRESH_STORAGE,
    };

    // The control mailbox stores one of these records plus has_mailbox_request_.
    // Main writes the record under mailbox_mutex_; FileIO takes it under that mutex.
    // One worker control request stored in the mailbox.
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

    // Connect the worker to shared queues and buffers.
    FileIoManager(const Options& options, CommandQueue& messages,
                  CircularBuffer& recording, CircularBuffer& playback);
    // Stop FileIO and release its resources.
    ~FileIoManager();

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
    // Create the worker and keep its pthread handle.
    bool start();
    // Stop the worker and join it before releasing resources.
    void stop();
    // Put one control record into the worker mailbox if its slot is free.
    bool request(Request request);

private:
    // Execute the worker loop.
    // Run the worker thread.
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

    // Server configuration.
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
    // ==================== PRIVATE HELPERS ====================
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
    // Recover the worker object passed to pthread_create().
    static void* threadEntry(void* context);
};

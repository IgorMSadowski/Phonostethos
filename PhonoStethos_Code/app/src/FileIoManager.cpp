/**
 * FileIoManager.cpp - FileIO worker: WAV recording, playback, archive and USB storage.
 *
 * Connections:
 * FileIoManager.h declares the interface.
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
// Linux pthread CPU affinity:
// https://man7.org/linux/man-pages/man3/pthread_setaffinity_np.3.html
// Linux scheduling policies and real-time priorities:
// https://man7.org/linux/man-pages/man7/sched.7.html
// POSIX descriptor open/flags; related read/write/close system calls:
// https://man7.org/linux/man-pages/man2/open.2.html

// Implements th_FileIO: WAV recording/playback, archive management and FAT32 USB storage operations.
#include "phonostethos/FileIoManager.h"
// Defines and validates the client/server binary protocol.
#include "phonostethos/protocol.h"

// Standard algorithms: min, max, copy and sort.
#include <algorithm>
// Fixed-size sample and byte arrays.
#include <array>
// Errno and named system-call error codes.
#include <cerrno>
// Diagnostics for a failed clock read or condition wait.
#include <cstdio>
// exit() and EXIT_FAILURE for unrecoverable thread errors.
#include <cstdlib>
// Byte copying/comparison and readable system-error strings.
#include <cstring>
// Descriptor open flags such as O_CLOEXEC and exclusive creation.
#include <fcntl.h>
// Read mount information through a C++ input stream.
#include <fstream>
// Console diagnostics.
#include <iostream>
// POSIX thread creation, mutexes and condition-variable APIs.
#include <pthread.h>
// CPU affinity masks and Linux scheduling policies/priorities.
#include <sched.h>
// Parse the fields of a mount-info record.
#include <sstream>
// Filesystem mount and unmount calls used only by FileIO.
#include <sys/mount.h>
// File type/identity metadata and permission bits.
#include <sys/stat.h>
// clock_gettime() and timespec for the mailbox deadline.
#include <time.h>
// Verify that transferring a mailbox request cannot throw.
#include <type_traits>
// POSIX descriptor read/write/close and synchronization calls.
#include <unistd.h>
// Move owned payloads into queues without copying their contents.
#include <utility>

using namespace std;

// Look up the device mounted on the storage folder, including mounts made before startup.
// Defined with the other filesystem helpers at the end of this file.
static string mounted_source(const filesystem::path& path);

// Check that a selected archive entry still refers to the same file.
static bool same_file(const ArchiveIdentity& identity, const struct stat& metadata);

static_assert(std::is_nothrow_move_assignable_v<FileIoManager::Request>,
              "A mailbox request must move without throwing while the mutex is held.");

// ==================== CONSTRUCTOR AND DESTRUCTOR ====================
FileIoManager::FileIoManager(
    const Options& options, CommandQueue& messages,
    CircularBuffer& recording,
    CircularBuffer& playback)
    : options_(options),
      // Keep the shared CommandQueue reference.
      messages_(messages),
      // Keep the shared recording buffer reference.
      recording_(recording),
      // Keep the shared playback buffer reference.
      playback_(playback) {
    // Initialize the queue mutex before starting workers.
    if (pthread_mutex_init(&mailbox_mutex_, nullptr) != 0) {
        std::fputs("FileIoManager: could not initialize mutex\n", stderr);
        std::exit(EXIT_FAILURE);
    }

    // Configure the condition to use the same monotonic clock as its deadline.
    pthread_condattr_t attributes;
    if (pthread_condattr_init(&attributes) != 0 ||
        pthread_condattr_setclock(&attributes, CLOCK_MONOTONIC) != 0 ||
        pthread_cond_init(&mailbox_ready_, &attributes) != 0) {
        std::fputs("FileIoManager: could not initialize condition variable\n", stderr);
        std::exit(EXIT_FAILURE);
    }
    pthread_condattr_destroy(&attributes);
}

// Stop FileIO and destroy its synchronization objects.
FileIoManager::~FileIoManager() {
    // Stop the worker and join it before releasing resources.
    stop();
    // Release this condition variable after its waiters have stopped.
    pthread_cond_destroy(&mailbox_ready_);
    // Destroy the mutex after its users have stopped.
    pthread_mutex_destroy(&mailbox_mutex_);
}

// ==================== MAIN METHODS ====================

// Called only by th_FileIO: no other thread touches these SNDFILE handles.
// Create a new WAV exclusively so an existing recording is never overwritten.
bool FileIoManager::openRecordFile(const string& filename) {
    using phono::protocol::Error;
    // Set the current operation error.
    last_error_ = static_cast<uint8_t>(Error::StorageLost);
    // Require usable storage and no open WAV files.
    if (!storage_available() || recording_file_ || playback_file_) {
        return false;
    }
    /* API: ::open
     * Documentation: https://man7.org/linux/man-pages/man2/open.2.html
     * Open the path with the requested flags. Returns a file descriptor or -1 with errno. O_EXCL with O_CREAT prevents overwriting an existing recording.
     */
    // Update the recording file descriptor.
    recording_fd_ = ::open(filename.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    // Check whether the recording descriptor was opened.
    if (recording_fd_ < 0) {
        last_error_ = static_cast<uint8_t>(errno == ENOSPC ? Error::DiskFull : Error::OpenError);
        return false;
    }

    SF_INFO info{};

    info.samplerate = kSampleRate;

    info.channels = 1;

    info.format = SF_FORMAT_WAV | SF_FORMAT_PCM_16;
    /* API: sf_open_fd
     * Documentation: https://libsndfile.github.io/libsndfile/api.html
     * Create a libsndfile handle around an open descriptor. Supply read/write mode, SF_INFO and whether libsndfile should close the descriptor. This project checks and closes its own descriptor separately.
     */
    // Update the recording file handle.
    recording_file_ = sf_open_fd(recording_fd_, SFM_WRITE, &info, SF_FALSE);
    // Check whether libsndfile opened the recording.
    if (!recording_file_) {
        const int open_error = errno;
        /* API: ::close
         * Documentation: https://man7.org/linux/man-pages/man2/close.2.html
         * Release a descriptor after its owner has finished using it. Set the stored descriptor to -1 so it cannot be reused accidentally.
         */
        // Close the file descriptor.
        ::close(recording_fd_);
        // Update the recording file descriptor.
        recording_fd_ = -1;

        error_code ignored;
        filesystem::remove(filename, ignored);
        last_error_ = static_cast<uint8_t>(open_error == ENOSPC ? Error::DiskFull : Error::OpenError);
        return false;
    }
    // Update FileIO's recording state.
    recording_active_ = true;
    // Update the shared recording error atomically.
    recording_error_.store(0);
    // Set the current operation error.
    last_error_ = 0;
    return true;
}

// Open the resolved WAV and reject an unsupported channel count, rate or sample format.
bool FileIoManager::openPlaybackFile(const string& filename) {
    using phono::protocol::Error;
    // Set the current operation error.
    last_error_ = static_cast<uint8_t>(Error::StorageLost);
    // Require usable storage and no open WAV files.
    if (!storage_available() || recording_file_ || playback_file_) {
        return false;
    }
    // Update the playback file descriptor.
    playback_fd_ = ::open(filename.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    // Check whether the playback descriptor was opened.
    if (playback_fd_ < 0) {
        // Set the current operation error.
        last_error_ = static_cast<uint8_t>(Error::ReadError);
        return false;
    }

    SF_INFO info{};
    // Update the playback file handle.
    playback_file_ = sf_open_fd(playback_fd_, SFM_READ, &info, SF_FALSE);
    // Set the current operation error.
    last_error_ = static_cast<uint8_t>(Error::ReadError);
    // Check whether libsndfile opened the playback file.
    if (!playback_file_) { closeFile(); return false; }

    if (info.channels != 1 || info.samplerate != kSampleRate ||
        (info.format & SF_FORMAT_TYPEMASK) != SF_FORMAT_WAV ||
        (info.format & SF_FORMAT_SUBMASK) != SF_FORMAT_PCM_16) {
        // Set the current operation error.
        last_error_ = static_cast<uint8_t>(Error::UnsupportedWav);
        // Check libsndfile flush/finalization and close any open WAV handles/descriptors.
        closeFile();
        return false;
    }
    // Set the current operation error.
    last_error_ = 0;
    return true;
}

// Write the requested PCM16 sample count through libsndfile and return the actual count.
sf_count_t FileIoManager::writeChunk(const int16_t* data, sf_count_t count) {
    /* API: sf_write_short
     * Documentation: https://libsndfile.github.io/libsndfile/api.html
     * Write the requested number of PCM16 sample items. Check that the returned count equals the requested count before accepting a successful recording write.
     */
    // Check whether the recording WAV is open.
    if (recording_file_ == nullptr) {
        return 0;
    }
    return sf_write_short(recording_file_, data, count);
}

// Read at most the requested PCM16 sample count through libsndfile.
sf_count_t FileIoManager::readChunk(int16_t* data, sf_count_t count) {
    /* API: sf_read_short
     * Documentation: https://libsndfile.github.io/libsndfile/api.html
     * Read PCM16 sample items. A short count can be the final block, zero can be EOF, and sf_error distinguishes a file error.
     */
    // Check whether the playback WAV is open.
    if (playback_file_ == nullptr) {
        return 0;
    }
    return sf_read_short(playback_file_, data, count);
}

// Check the server-resolved basename and remove that recording.
bool FileIoManager::deleteRecordFile(const string& filename) {
    using phono::protocol::Error;
    // Set the current operation error.
    last_error_ = static_cast<uint8_t>(Error::StorageLost);
    // Require usable storage and no open WAV files.
    if (!storage_available() || recording_file_ || playback_file_) {
        return false;
    }
    // A basename is a name, never a path supplied by the GUI.
    if (filename.empty() || filename.find_first_of("/\\") != string::npos || filename == "." || filename == "..") {
        // Set the current operation error.
        last_error_ = static_cast<uint8_t>(Error::InvalidArgument);
        return false;
    }

    error_code error;

    if (!filesystem::remove(options_.storage / filename, error) || error) {
        // Set the current operation error.
        last_error_ = static_cast<uint8_t>(Error::WriteError);
        return false;
    }
    // Set the current operation error.
    last_error_ = 0;
    return true;
}

// The caller drains recording samples first; this method checks WAV finalization.
// Check libsndfile flush/finalization and close any open WAV handles/descriptors.
bool FileIoManager::closeFile() {
    using phono::protocol::Error;

    bool success = true;

    if (recording_file_) {
        /* API: sf_write_sync
         * Documentation: https://libsndfile.github.io/libsndfile/api.html
         * Flush libsndfile buffered recording data. Check sf_error and the final sf_close result as well.
         */

        sf_write_sync(recording_file_);
        /* API: sf_error
         * Documentation: https://libsndfile.github.io/libsndfile/api.html
         * Read the libsndfile error associated with a handle. Compare with SF_ERR_NO_ERROR before claiming a write/finalization succeeded.
         */
        // Check the error reported by libsndfile.
        if (sf_error(recording_file_) != SF_ERR_NO_ERROR) {
            // Update the shared recording error atomically.
            recording_error_.store(static_cast<uint8_t>(Error::WriteError));

            success = false;
        }
        /* API: sf_close
         * Documentation: https://libsndfile.github.io/libsndfile/api.html
         * Finalize the WAV header and release the libsndfile handle. Zero means success. FileIO owns this handle.
         */
        // Check whether closing the WAV failed.
        if (sf_close(recording_file_) != 0) {
            if (recording_error_.load() == 0) recording_error_.store(static_cast<uint8_t>(Error::FinalizeError));

            success = false;
        }
        // Update the recording file handle.
        recording_file_ = nullptr;
    }
    // Check whether the recording descriptor is open.
    if (recording_fd_ >= 0) {
        // Check whether closing the descriptor failed.
        if (::close(recording_fd_) != 0) success = false;
        // Update the recording file descriptor.
        recording_fd_ = -1;
    }

    if (playback_file_) {
        // Check whether closing the WAV failed.
        if (sf_close(playback_file_) != 0) success = false;
        // Update the playback file handle.
        playback_file_ = nullptr;
    }
    // Check whether the playback descriptor is open.
    if (playback_fd_ >= 0) {
        // Check whether closing the descriptor failed.
        if (::close(playback_fd_) != 0) success = false;
        // Update the playback file descriptor.
        playback_fd_ = -1;
    }
    return success;
}

// Scan storage and return sorted WAV basenames.
vector<string> FileIoManager::getFileList() {
    vector<string> names;
    // Set the current operation error.
    last_error_ = static_cast<uint8_t>(phono::protocol::Error::StorageLost);
    // Check whether USB storage is usable.
    if (!storage_available()) {
        return names;
    }

    error_code error;
    for (filesystem::directory_iterator it(options_.storage, error), end;
         !error && it != end; it.increment(error)) {
        if (it->path().extension() == ".wav") names.push_back(it->path().filename().string());
    }

    if (error) {
        // Set the current operation error.
        last_error_ = static_cast<uint8_t>(phono::protocol::Error::ReadError);
        return {};
    }
    // Sort the archive entries.
    sort(names.begin(), names.end());
    // Set the current operation error.
    last_error_ = 0;
    return names;
}

// Synchronize and unmount storage in FileIO, or request that operation from Main.
bool FileIoManager::ejectStorage() {
    using phono::protocol::Error;
    // Set the current operation error.
    last_error_ = static_cast<uint8_t>(Error::Busy);

    if (recording_file_ || playback_file_) {
        return false;
    }
    // Check whether USB storage is usable.
    if (!storage_available()) {
        // Set the current operation error.
        last_error_ = static_cast<uint8_t>(Error::StorageLost);
        return false;
    }
    // Set the current operation error.
    last_error_ = static_cast<uint8_t>(Error::UnmountError);

    const int fd = ::open(options_.storage.c_str(), O_RDONLY | O_DIRECTORY);

    if (fd < 0) {
        return false;
    }
    /* API: ::syncfs
     * Documentation: https://man7.org/linux/man-pages/man2/syncfs.2.html
     * Synchronize the filesystem containing this open descriptor. Check its result before allowing safe USB removal.
     */

    const bool synced = ::syncfs(fd) == 0;

    const bool closed = ::close(fd) == 0;
    /* API: ::umount2
     * Documentation: https://man7.org/linux/man-pages/man2/umount2.2.html
     * Unmount the FAT32 mount point. Zero means success. Failure must not produce a safe-to-remove acknowledgement.
     */
    // Check whether unmounting storage failed.
    if (!synced || !closed || ::umount2(options_.storage.c_str(), 0) != 0) {
        return false;
    }
    // Set the current operation error.
    last_error_ = 0;
    return true;
}

// Create the worker and keep its pthread handle.
bool FileIoManager::start() {
    // Check whether the worker has been started.
    if (worker_started_) {
        return true;
    }
    /* API: pthread_create
     * Documentation: https://man7.org/linux/man-pages/man7/pthreads.7.html
     * Start a POSIX worker. Pass its pthread_t address, attributes (NULL for defaults), entry callback and context pointer. Returns 0 or an error number.
     */
    // Store the API return code.
    const int result = pthread_create(&worker_, nullptr, &FileIoManager::threadEntry, this);
    if (result != 0) {
        cerr << "Cannot start FileIoManager: " << strerror(result) << '\n';
        return false;
    }

    worker_started_ = true;
    return true;
}

// Stop the worker and join it before releasing resources.
void FileIoManager::stop() {
    // Protect the stop flag.
    if (pthread_mutex_lock(&mailbox_mutex_) != 0) std::exit(EXIT_FAILURE);
    // Remember whether another call has requested stop.
    const bool already_stopping = stopping_;
    // Publish the stop request while the mailbox is locked.
    stopping_ = true;
    // Release before returning or joining.
    if (pthread_mutex_unlock(&mailbox_mutex_) != 0) std::exit(EXIT_FAILURE);
    if (already_stopping) {
        // The first stop call handles the wake-up and join.
        return;
    }
    // Stop accepting samples; keep queued samples available for draining.
    recording_.stop_producing();
    // Stop accepting samples; keep queued samples available for draining.
    playback_.stop_producing();
    /* API: pthread_cond_broadcast
     * Documentation: https://man7.org/linux/man-pages/man7/pthreads.7.html
     * Wake all waiters so each can recheck the protected stop/data condition.
     */
    // Wake all threads waiting on the condition.
    pthread_cond_broadcast(&mailbox_ready_);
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

// Publish one request under the mailbox mutex; file I/O happens after unlocking.
// CONTROL: Main deposits one request here. run() takes it and calls process_request().
// Put one control record into the worker mailbox if its slot is free.
bool FileIoManager::request(Request request) {
    // Protect the request and its occupied flag.
    if (pthread_mutex_lock(&mailbox_mutex_) != 0) std::exit(EXIT_FAILURE);
    // Leave a pending request untouched.
    const bool accepted = !stopping_ && !has_mailbox_request_;
    if (accepted) {
        // Transfer the caller's local copy without allocating.
        mailbox_ = std::move(request);
        // Mark the slot occupied.
        has_mailbox_request_ = true;
    }
    // Both accepted and rejected paths unlock here.
    if (pthread_mutex_unlock(&mailbox_mutex_) != 0) std::exit(EXIT_FAILURE);
    // Refuse the request after releasing the mutex.
    if (!accepted) return false;

    /* API: pthread_cond_signal
     * Documentation: https://man7.org/linux/man-pages/man7/pthreads.7.html
     * Wake one thread waiting on this condition variable. Change the protected condition under its mutex first. The signal itself does not store data.
     */
    // Wake FileIO if it is in its idle condition wait. The request is in mailbox_,
    // not in this signal. If FileIO is doing work, it checks the slot next loop.
    // Wake one waiting thread.
    pthread_cond_signal(&mailbox_ready_);
    // Accepted into the slot; the operation will complete later.
    return true;
}

// ==================== THREAD FLOW ====================

// This pthread owns all WAV handles and filesystem operations.
// Run the worker thread.
void FileIoManager::run() {
    // Request CPU 2 affinity and SCHED_FIFO priority 50.
    set_file_thread_policy();
    // Check whether USB storage is available.
    if (storage_available()) mounted_device_ = mounted_source(options_.storage);
    // Derive storage capabilities in FileIO and report them to Main.
    post_storage_status(WorkerResultCode::FILEIO_READY, 0);
    while (true) {
        // Local control record; shared mailbox data stays protected.
        Request request{};
        // 1 = request, 0 = no request, -1 = stop.
        int mailbox_result = take_request(request);
        // Worker is stopping and has no pending mailbox item.
        if (mailbox_result < 0) break;
        // A positive result means a mailbox request is available.
        if (mailbox_result > 0) {
            // Identify a recording-open request.
            if (request.kind == RequestKind::OPEN_RECORD) {
                // Track the recording operation ID.
                recording_operation_ = request.operation_id;
            }
            // Mailbox mutex is already released. Slow file calls must not hold it.
            // Dispatch a FileIO control request after releasing the mailbox mutex.
            process_request(request);
        }

        // Service the active recording.
        if (recording_active_ && recording_file_ != nullptr) {
            // Check whether USB storage is usable.
            if (!storage_available()) {
                // Stop accepting samples; keep queued samples available for draining.
                recording_.stop_producing();
                // Clear the previous contents.
                recording_.clear();
                // Close the libsndfile handle.
                sf_close(recording_file_);
                // Update the recording file handle.
                recording_file_ = nullptr;
                // Check whether the recording descriptor is open.
                if (recording_fd_ >= 0) ::close(recording_fd_);
                // Update the recording file descriptor.
                recording_fd_ = -1;
                // Update FileIO's recording state.
                recording_active_ = false;
                // Store the recording error atomically.
                recording_error_.store(static_cast<uint8_t>(phono::protocol::Error::StorageLost));
                // Send the worker result to Main through CommandQueue.
                post_result(WorkerResultCode::RECORD_CLOSED,
                            recording_operation_,
                            static_cast<uint8_t>(phono::protocol::Error::StorageLost));

            } else {
                // Check whether the WAV write failed.
                if (!write_recording()) {
                    Request close_request;

                    close_request.kind = RequestKind::CLOSE_RECORD;

                    close_request.operation_id = recording_operation_;
                    // Dispatch a FileIO control request after releasing the mailbox mutex.
                    process_request(close_request);
                }
            }
        }
        // Refill the playback buffer while playback is active.
        if (playback_active_) {
            // Read WAV samples and push them into the playback buffer for AudioDSP.
            read_playback();
        }
    }
    // Check whether the recording handle needs attention.
    if (recording_file_ != nullptr) {
        while (!recording_.isEmpty() && write_recording()) {}

        sf_write_sync(recording_file_);
        // Close the libsndfile handle.
        sf_close(recording_file_);
    }
    // Check whether the recording descriptor is open.
    if (recording_fd_ >= 0) ::close(recording_fd_);
    // Check whether the playback handle needs attention.
    if (playback_file_ != nullptr) sf_close(playback_file_);
    // Check whether the playback descriptor is open.
    if (playback_fd_ >= 0) ::close(playback_fd_);
}

// Recover the worker object passed to pthread_create().
// ==================== PRIVATE HELPERS ====================
void* FileIoManager::threadEntry(void* context) {
    static_cast<FileIoManager*>(context)->run();
    return nullptr;
}

// Request CPU 2 affinity and SCHED_FIFO priority 50.
void FileIoManager::set_file_thread_policy() {
    cpu_set_t cpus;

    CPU_ZERO(&cpus);

    CPU_SET(2, &cpus);
    const int affinity_result =
        /* API: pthread_setaffinity_np
         * Documentation: https://man7.org/linux/man-pages/man3/pthread_setaffinity_np.3.html
         * Ask Linux to run this pthread on the CPUs in cpu_set_t. pthread_self identifies the current worker. Check the returned error number.
         */
        /* API: pthread_self
         * Documentation: https://man7.org/linux/man-pages/man7/pthreads.7.html
         * Return the calling pthread handle, used when setting this worker's affinity or scheduling policy.
         */

        pthread_setaffinity_np(pthread_self(), sizeof(cpus), &cpus);
    // Check whether CPU affinity was applied.
    if (affinity_result != 0) {
        cerr << "FileIO thread CPU affinity not set: "
                  << strerror(affinity_result) << '\n';
    }

    sched_param priority{};

    priority.sched_priority = 50;
    const int scheduling_result =
        /* API: pthread_setschedparam
         * Documentation: https://man7.org/linux/man-pages/man7/pthreads.7.html
         * Request the scheduling policy and sched_priority stored in sched_param. FIFO 80 is AudioDSP and FIFO 50 is FileIO. SCHED_OTHER requires priority 0.
         */

        pthread_setschedparam(pthread_self(), SCHED_FIFO, &priority);
    // Check whether the scheduling policy was applied.
    if (scheduling_result != 0) {
        cerr << "FileIO thread SCHED_FIFO unavailable: "
                  << strerror(scheduling_result) << '\n';
    }
}

// MAILBOX RECEIVE: Check for control work before servicing the audio buffers.
// Return 1 for a copied request, 0 to continue normal work, or -1 to stop.
int FileIoManager::take_request(Request& request) {
    // Protect the request and its flags.
    if (pthread_mutex_lock(&mailbox_mutex_) != 0) std::exit(EXIT_FAILURE);
    // Read the same monotonic clock used by mailbox_ready_.
    timespec deadline{};
    if (clock_gettime(CLOCK_MONOTONIC, &deadline) != 0) {
        std::perror("clock_gettime");
        std::exit(EXIT_FAILURE);
    }

    // Add 10 ms once and carry excess nanoseconds into seconds.
    deadline.tv_nsec += 10'000'000;
    if (deadline.tv_nsec >= 1'000'000'000) {
        ++deadline.tv_sec;
        deadline.tv_nsec -= 1'000'000'000;
    }

    // Wait only while FileIO has no control request, stop request or audio work.
    while (!stopping_ && !has_mailbox_request_ &&
           !recording_active_ && (!playback_active_ || playback_.isFull())) {
        // Release the mutex while waiting and reacquire it before checking again.
        // Keep the original deadline even after an early wake-up.
        const int wait_result = pthread_cond_timedwait(&mailbox_ready_, &mailbox_mutex_, &deadline);
        if (wait_result == ETIMEDOUT) {
            break;
        }
        if (wait_result != 0) {
            std::fprintf(stderr, "pthread_cond_timedwait: %s\n", std::strerror(wait_result));
            std::exit(EXIT_FAILURE);
        }
    }
    // Default: no request, so the worker continues its normal work.
    int result = 0;
    // A posted request still takes precedence over stopping.
    if (has_mailbox_request_) {
        // Transfer the record to the worker before unlocking.
        request = std::move(mailbox_);
        // Make the slot available to Main again.
        has_mailbox_request_ = false;
        // run() can process the request after the unlock.
        result = 1;
    } else if (stopping_) {
        // No request remains and the worker should finish.
        result = -1;
    }
    // Every result uses this unlock.
    if (pthread_mutex_unlock(&mailbox_mutex_) != 0) std::exit(EXIT_FAILURE);
    return result;
}

// Dispatch control independently of recording data: LIST/EJECT also work while idle.
// Dispatch a FileIO control request after releasing the mailbox mutex.
void FileIoManager::process_request(const Request& request) {
    using phono::protocol::Error;
    switch (request.kind) {
        // Handle OPEN_RECORD.
        case RequestKind::OPEN_RECORD: {
            const bool opened = openRecordFile(request.path.string());
            // Send the worker result to Main through CommandQueue.
            post_result(WorkerResultCode::OPEN_READY, request.operation_id, opened ? 0 : last_error_);
            return;
        }
        // Handle CLOSE_RECORD.
        case RequestKind::CLOSE_RECORD:
            // Drain and finalize a recording, then send its worker result to Main.
            finish_recording(request);
            return;
        // Handle PREPARE_PLAYBACK.
        case RequestKind::PREPARE_PLAYBACK:
            // Validate the selected file identity, open the WAV and prefill the playback buffer.
            prepare_playback(request);
            return;
        // Handle STOP_PLAYBACK.
        case RequestKind::STOP_PLAYBACK: {
            // Stop accepting samples; keep queued samples available for draining.
            playback_.stop_producing();
            // Clear the previous contents.
            playback_.clear();

            const bool success = closeFile();
            // Update the playback state.
            playback_active_ = false;
            // Send the worker result to Main through CommandQueue.
            post_result(WorkerResultCode::PLAYBACK_CLOSED,
                        request.operation_id,
                        success ? 0
                                : static_cast<uint8_t>(Error::FinalizeError));
            return;
        }
        // Handle LIST.
        case RequestKind::LIST:
            // Scan files and attach their identities to an archive-ready result.
            list_archive(request);
            return;
        // Handle DELETE.
        case RequestKind::DELETE: {
            // Allocate file metadata storage for the checked stat/fstat call.
            struct stat metadata {};

            const auto path = options_.storage / request.identity.basename;
            /* API: lstat
             * Documentation: https://man7.org/linux/man-pages/man2/lstat.2.html
             * Read path metadata without following its final symbolic link. Check the return and expected regular-file identity before file operations.
             */
            // Verify the current file metadata.
            if (::lstat(path.c_str(), &metadata) != 0 || !same_file(request.identity, metadata)) {
                // Send the worker result to Main through CommandQueue.
                post_result(WorkerResultCode::RECORDING_DELETED, request.operation_id,
                            static_cast<uint8_t>(Error::StaleFileId));
                return;
            }
            // Delete only the validated selected recording and retain the returned success/failure.
            const bool deleted = deleteRecordFile(request.identity.basename);
            // Send the worker result to Main through CommandQueue.
            post_result(WorkerResultCode::RECORDING_DELETED, request.operation_id, deleted ? 0 : last_error_);
            return;
        }

        // Handle EJECT.
        case RequestKind::EJECT: {
            const bool ejected = ejectStorage();
            // Send the worker result to Main through CommandQueue.
            post_result(WorkerResultCode::STORAGE_EJECTED, request.operation_id, ejected ? 0 : last_error_);
            return;
        }
        // Handle MOUNT.
        case RequestKind::MOUNT:
            // Validate and mount a supported USB filesystem in FileIO.
            mount_storage(request);
            return;
        // Handle DEVICE_REMOVED.
        case RequestKind::DEVICE_REMOVED:
            // Stop affected file activity and report unavailable storage.
            handle_removed_storage(request);
            return;
        // Handle REFRESH_STORAGE.
        case RequestKind::REFRESH_STORAGE:
            // Send updated storage status to Main.
            post_storage_status(WorkerResultCode::STORAGE_CHANGED, request.operation_id);
            return;
    }
}

// Stop path: drain accepted samples, close WAV, then report the result to Main.
// Drain and finalize a recording, then send its worker result to Main.
void FileIoManager::finish_recording(const Request& request) {
    using phono::protocol::Error;

    bool success = true;
    while (!recording_.isEmpty() && success) {
        success = write_recording();
    }
    // Check whether recorded samples remain in the buffer.
    if (!recording_.isEmpty()) recording_.clear();

    if (!closeFile()) success = false;
    // Update FileIO's recording state.
    recording_active_ = false;
    // Read an atomic snapshot.
    uint8_t final_error = recording_error_.load();
    // Record a finalization error if no earlier error was reported.
    if (final_error == 0 && !success) {
        final_error = static_cast<uint8_t>(Error::FinalizeError);
    }
    // Send the worker result to Main through CommandQueue.
    post_result(WorkerResultCode::RECORD_CLOSED, request.operation_id, final_error);
    // Track the recording operation ID.
    recording_operation_ = 0;
    return;
}

// Playback path: validate the selected file, open it and fill playbackBuffer.
// Validate the selected file identity, open the WAV and prefill the playback buffer.
void FileIoManager::prepare_playback(const Request& request) {
    using phono::protocol::Error;

    if (!storage_available() || recording_file_ != nullptr || playback_file_ != nullptr) {
        // Send the worker result to Main through CommandQueue.
        post_result(WorkerResultCode::PLAYBACK_READY,
                    request.operation_id,
                    static_cast<uint8_t>(Error::StorageLost));
        return;
    }

    const auto path = options_.storage / request.identity.basename;
    // Allocate file metadata storage for the checked stat/fstat call.
    struct stat metadata {};
    // Verify the current file metadata.
    if (::lstat(path.c_str(), &metadata) != 0 || !same_file(request.identity, metadata)) {
        // Send the worker result to Main through CommandQueue.
        post_result(WorkerResultCode::PLAYBACK_READY,
                    request.operation_id,
                    static_cast<uint8_t>(Error::StaleFileId));
        return;
    }
    // Check whether the requested WAV could be opened.
    if (!openPlaybackFile(path.string())) {
        // Construct a MainMessage and enqueue completion or error through CommandQueue.
        post_result(WorkerResultCode::PLAYBACK_READY, request.operation_id, last_error_);
        return;
    }
    // Allocate file metadata storage for the checked stat/fstat call.
    struct stat opened_metadata {};
    /* API: fstat
     * Documentation: https://man7.org/linux/man-pages/man2/fstat.2.html
     * Read metadata for an open descriptor. Compare the saved archive identity before using a GUI file ID; a changed file must not be silently substituted.
     */
    // Verify the current file metadata.
    if (::fstat(playback_fd_, &opened_metadata) != 0 || !same_file(request.identity, opened_metadata)) {
        // Check libsndfile flush/finalization and close any open WAV handles/descriptors.
        closeFile();
        // Send the worker result to Main through CommandQueue.
        post_result(WorkerResultCode::PLAYBACK_READY, request.operation_id,
                    static_cast<uint8_t>(Error::StaleFileId));
        return;
    }
    // Clear the previous contents.
    playback_.clear();
    // Check whether the playback buffer accepted the new session.
    if (!playback_.begin_session()) {
        // Close the libsndfile handle.
        sf_close(playback_file_);
        // Update the playback file handle.
        playback_file_ = nullptr;
        // Close the file descriptor.
        ::close(playback_fd_);
        // Update the playback file descriptor.
        playback_fd_ = -1;
        // Send the worker result to Main through CommandQueue.
        post_result(WorkerResultCode::PLAYBACK_READY,
                    request.operation_id,
                    static_cast<uint8_t>(Error::Busy));
        return;
    }
    // Update the playback state.
    playback_active_ = true;
    // Track the playback operation ID.
    playback_operation_ = request.operation_id;
    // Read WAV samples and push them into the playback buffer for AudioDSP.
    read_playback();
    // Send the worker result to Main through CommandQueue.
    post_result(WorkerResultCode::PLAYBACK_READY, request.operation_id);
    return;
}

// Build an archive reply with the identity of each current WAV file.
// Scan files and attach their identities to an archive-ready result.
void FileIoManager::list_archive(const Request& request) {
    using phono::protocol::Error;
    // Message to send through CommandQueue.
    MainMessage message;
    // Set the internal message type.
    message.kind = MessageKind::WORKER_RESULT;
    // Attach the operation ID.
    message.operation_id = request.operation_id;
    // Identify the worker event or result.
    message.result_code = WorkerResultCode::ARCHIVE_READY;

    const auto filenames = getFileList();

    if (last_error_ != 0) {
        // Set the internal message type.
        message.kind = MessageKind::WORKER_ERROR;
        // Attach the worker error code.
        message.error_code = last_error_;

    } else {
        for (const auto& filename : filenames) {
            // Allocate file metadata storage for the checked stat/fstat call.
            struct stat metadata {};

            const auto path = options_.storage / filename;
            // Verify the current file metadata.
            if (::lstat(path.c_str(), &metadata) == 0 && S_ISREG(metadata.st_mode)) {
                // Append the item.
                message.archive.push_back({filename, metadata.st_dev, metadata.st_ino,
                                           // Keep the full modification timestamp.
                                           metadata.st_size, metadata.st_mtim.tv_sec, metadata.st_mtim.tv_nsec});
            }
        }
    }
    // Enqueue the message for the receiving thread.
    messages_.enqueue(move(message));
    return;
}

// Mount/check the USB device in FileIO, keeping filesystem calls out of Main.
// Validate and mount a supported USB filesystem in FileIO.
void FileIoManager::mount_storage(const Request& request) {
    using phono::protocol::Error;
    // Allow the configured path for standalone testing.
    if (!options_.require_mounted_storage) {
        error_code mount_error;

        if (filesystem::is_directory(options_.storage, mount_error) && !mount_error) {
            // Update the mounted USB device path.
            mounted_device_ = request.path.string();

            storage_removed_ = false;
            // Send updated storage status to Main.
            post_storage_status(WorkerResultCode::STORAGE_CHANGED, request.operation_id);
            return;
        }
    }
    // Check whether USB storage is available.
    if (storage_available()) {
        if (mounted_device_.empty()) {
            // Update the mounted USB device path.
            mounted_device_ = mounted_source(options_.storage);

            if (mounted_device_.empty()) {
                // Update the mounted USB device path.
                mounted_device_ = request.path.string();
            }
        }
        // Send updated storage status to Main.
        post_storage_status(WorkerResultCode::STORAGE_CHANGED, request.operation_id);
        return;
    }
    // Check whether unmounting storage failed.
    if (storage_removed_ && ::umount2(options_.storage.c_str(), 0) != 0 &&
        errno != EINVAL && errno != ENOENT) {
        cerr << "Cannot release removed storage mount: "
                  << strerror(errno) << '\n';
        // Send the worker result to Main through CommandQueue.
        post_result(WorkerResultCode::STORAGE_CHANGED,
                    request.operation_id,
                    static_cast<uint8_t>(Error::StorageLost));
        return;
    }

    if (request.path.empty() || request.filesystem_type.empty()) {
        // Send the worker result to Main through CommandQueue.
        post_result(WorkerResultCode::STORAGE_CHANGED,
                    request.operation_id,
                    static_cast<uint8_t>(Error::InvalidArgument));
        return;
    }
    /* API: mount
     * Documentation: https://man7.org/linux/man-pages/man2/mount.2.html
     * Mount the device on the configured directory with the selected filesystem/flags. Returns 0 or -1 with errno. FileIO performs this work outside audio/queue locks.
     */
    // Check whether mounting the USB filesystem failed.
    if (::mount(request.path.c_str(), options_.storage.c_str(),
                request.filesystem_type.c_str(),
                MS_NODEV | MS_NOSUID | MS_NOEXEC, nullptr) != 0) {
        cerr << "Cannot mount " << request.path << " on "
                  << options_.storage << ": " << strerror(errno)
                  << '\n';
        // Send the worker result to Main through CommandQueue.
        post_result(WorkerResultCode::STORAGE_CHANGED,
                    request.operation_id,
                    static_cast<uint8_t>(Error::StorageLost));
        return;
    }
    // Update the mounted USB device path.
    mounted_device_ = request.path.string();

    storage_removed_ = false;
    // Send updated storage status to Main.
    post_storage_status(WorkerResultCode::STORAGE_CHANGED, request.operation_id);
    return;
}

// USB removal: stop producers, release open files and notify Main.
// Stop affected file activity and report unavailable storage.
void FileIoManager::handle_removed_storage(const Request& request) {
    using phono::protocol::Error;
    // Ignore events for a different USB device.
    if (request.path.string() != mounted_device_) {
        // Send updated storage status to Main.
        post_storage_status(WorkerResultCode::STORAGE_CHANGED, request.operation_id);
        return;
    }

    storage_removed_ = true;
    // Stop accepting samples; keep queued samples available for draining.
    recording_.stop_producing();

    const bool had_recording = recording_file_ != nullptr;
    // Read an atomic snapshot.
    uint8_t close_error = recording_error_.load();
    // Check whether the recording handle needs attention.
    if (recording_file_ != nullptr) {
        while (!recording_.isEmpty() && write_recording()) {}
        // Check whether recorded samples remain in the buffer.
        if (!recording_.isEmpty()) recording_.clear();

        if (recording_error_.load() != 0) {
            // Read an atomic snapshot.
            close_error = recording_error_.load();
        }

        sf_write_sync(recording_file_);
        // Check the error reported by libsndfile.
        if (sf_error(recording_file_) != SF_ERR_NO_ERROR && close_error == 0) {
            close_error = static_cast<uint8_t>(Error::WriteError);
        }
        // Check whether closing the WAV failed.
        if (sf_close(recording_file_) != 0 && close_error == 0) {
            close_error = static_cast<uint8_t>(Error::FinalizeError);
        }
        // Update the recording file handle.
        recording_file_ = nullptr;
    }
    // Check whether the recording descriptor is open.
    if (recording_fd_ >= 0) {
        // Check whether closing the descriptor failed.
        if (::close(recording_fd_) != 0 && close_error == 0) {
            close_error = static_cast<uint8_t>(Error::FinalizeError);
        }
        // Update the recording file descriptor.
        recording_fd_ = -1;
    }
    // Update FileIO's recording state.
    recording_active_ = false;

    if (had_recording) {
        // Send the worker result to Main through CommandQueue.
        post_result(WorkerResultCode::RECORD_CLOSED, recording_operation_, close_error);
        // Track the recording operation ID.
        recording_operation_ = 0;
    }
    // Stop accepting samples; keep queued samples available for draining.
    playback_.stop_producing();
    // Clear the previous contents.
    playback_.clear();

    const bool had_playback = playback_file_ != nullptr;

    uint8_t playback_close_error = 0;
    // Check whether the playback handle needs attention.
    if (playback_file_ != nullptr) {
        // Check whether closing the WAV failed.
        if (sf_close(playback_file_) != 0) {
            playback_close_error =
                static_cast<uint8_t>(Error::FinalizeError);
        }
        // Update the playback file handle.
        playback_file_ = nullptr;
    }
    // Check whether the playback descriptor is open.
    if (playback_fd_ >= 0) {
        // Check whether closing the descriptor failed.
        if (::close(playback_fd_) != 0 && playback_close_error == 0) {
            playback_close_error =
                static_cast<uint8_t>(Error::FinalizeError);
        }
        // Update the playback file descriptor.
        playback_fd_ = -1;
    }
    // Update the playback state.
    playback_active_ = false;

    if (had_playback) {
        // Send the worker result to Main through CommandQueue.
        post_result(WorkerResultCode::PLAYBACK_CLOSED, playback_operation_, playback_close_error);
    }
    // Track the playback operation ID.
    playback_operation_ = 0;
    // Clear the previous contents.
    mounted_device_.clear();
    // Check whether unmounting storage failed.
    if (::umount2(options_.storage.c_str(), 0) != 0 && errno != EINVAL && errno != ENOENT) {
        cerr << "Cannot unmount removed storage: " << strerror(errno)
                  << '\n';
    }
    // Keep the variables in this block local.
    {
        // Message to send through CommandQueue.
        MainMessage message;
        // Set the internal message type.
        message.kind = MessageKind::WORKER_RESULT;
        // Attach the operation ID.
        message.operation_id = request.operation_id;
        // Identify the worker event or result.
        message.result_code = WorkerResultCode::STORAGE_CHANGED;
        // Enqueue the message for the receiving thread.
        messages_.enqueue(move(message));
    }
    return;
}

// Send the operation result and ID to Main through CommandQueue.
void FileIoManager::post_result(WorkerResultCode code, uint32_t operation_id, uint8_t error) {
    // Message to send through CommandQueue.
    MainMessage message;
    // Set the internal message type.
    message.kind = MessageKind::WORKER_RESULT;

    if (error != 0) {
        // Set the internal message type.
        message.kind = MessageKind::WORKER_ERROR;
    }
    // Attach the operation ID.
    message.operation_id = operation_id;
    // Identify the worker event or result.
    message.result_code = code;
    // Attach the worker error code.
    message.error_code = error;
    // QUEUE SEND: messages_ is the SAME command_queue_ that Main dequeues.
    // This reports completion/failure; it does not write into Main's pending_ record.
    // Enqueue the message for the receiving thread.
    messages_.enqueue(move(message));
}

// Check storage capabilities and send the resulting status to Main.
void FileIoManager::post_storage_status(WorkerResultCode code, uint32_t operation_id) {
    // Message to send through CommandQueue.
    MainMessage message;
    // Set the internal message type.
    message.kind = MessageKind::WORKER_RESULT;
    // Attach the operation ID.
    message.operation_id = operation_id;
    // Identify the worker event or result.
    message.result_code = code;

    error_code error;

    if (!mounted_device_.empty() && !storage_removed_) {
        // Update message.storage flags using |= phono::protocol::StoragePresent.
        message.storage_flags |= phono::protocol::StoragePresent;
    }
    // Check whether USB storage is available.
    if (storage_available()) {
        // Update message.storage flags using |= phono::protocol::StorageMounted.
        message.storage_flags |= phono::protocol::StorageMounted;

        if (::access(options_.storage.c_str(), R_OK) == 0) {
            // Update message.storage flags using |= phono::protocol::StorageReadable.
            message.storage_flags |= phono::protocol::StorageReadable;
        }

        if (::access(options_.storage.c_str(), W_OK) == 0) {
            // Update message.storage flags using |= phono::protocol::StorageWritable.
            message.storage_flags |= phono::protocol::StorageWritable;
        }
        // Clear the previous contents.
        error.clear();

        const auto space = filesystem::space(options_.storage, error);
        // Require at least one MiB of free space.
        if (!error && space.available >= 1024 * 1024) {
            // Update message.storage flags using |= phono::protocol::StorageSpaceOk.
            message.storage_flags |= phono::protocol::StorageSpaceOk;
        }
    }
    // Enqueue the message for the receiving thread.
    messages_.enqueue(move(message));
}

// pop() releases its buffer mutex before the potentially slow disk write.
// Pop recorded samples and write/check them outside the sample-buffer mutex.
bool FileIoManager::write_recording() {
    auto* file = recording_file_;
    // Check whether a WAV handle is available.
    if (file == nullptr) {
        return false;
    }
    // Check whether USB storage is usable.
    if (!storage_available()) {
        // Store the recording error atomically.
        recording_error_.store(static_cast<uint8_t>(phono::protocol::Error::StorageLost));
        // Stop accepting samples; keep queued samples available for draining.
        recording_.stop_producing();
        return false;
    }

    array<int16_t, kPeriodFrames> samples{};
    // BUFFER RECEIVE: recording_ aliases SystemController::recording_buffer_.
    // AudioDSP pushed the samples; pop unlocks before the disk write below.
    // Track the transfer progress.
    const auto count = recording_.pop(samples.data(), samples.size());
    // Check whether any data was transferred.
    if (count == 0) {
        return true;
    }

    const auto written = writeChunk(samples.data(), static_cast<sf_count_t>(count));
    // Detect a short WAV write.
    if (written != static_cast<sf_count_t>(count)) {
        // Store the API return code.
        const auto error = errno == ENOSPC
                               ? phono::protocol::Error::DiskFull
                               : phono::protocol::Error::WriteError;
        cerr << "Audio recording write failed: " << sf_strerror(file) << '\n';
        // Update the shared recording error atomically.
        recording_error_.store(static_cast<uint8_t>(error));
        // Stop accepting samples; keep queued samples available for draining.
        recording_.stop_producing();
        return false;
    }
    return true;
}

// Read only what fits: FileIO produces playback; AudioDSP consumes it.
// Read WAV samples and push them into the playback buffer for AudioDSP.
void FileIoManager::read_playback() {
    auto* file = playback_file_;
    // Identifier used to match a worker result to the operation.
    const auto operation_id = playback_operation_;
    // Skip playback reads when there is no active WAV.
    if (file == nullptr || !playback_active_) {
        return;
    }

    const auto available = playback_.available_capacity();
    // Skip the read when the buffer has no free space.
    if (available == 0) {
        return;
    }

    array<int16_t, kPeriodFrames> samples{};

    const auto requested = min(available, samples.size());
    // Track the transfer progress.
    const auto count = readChunk(samples.data(), static_cast<sf_count_t>(requested));
    // Detect a WAV read error.
    if (count < 0 || sf_error(file) != SF_ERR_NO_ERROR) {
        cerr << "Playback WAV read failed: " << sf_strerror(file) << '\n';
        // Stop accepting samples; keep queued samples available for draining.
        playback_.stop_producing();
        // Update the playback state.
        playback_active_ = false;
        // Send the worker result to Main through CommandQueue.
        post_result(WorkerResultCode::PLAYBACK_FINISHED, operation_id,
                    static_cast<uint8_t>(phono::protocol::Error::ReadError));
        return;
    }
    // Check whether any data was transferred.
    if (count == 0) {
        // Stop accepting samples; keep queued samples available for draining.
        playback_.stop_producing();
        // Update the playback state.
        playback_active_ = false;
        return;
    }
    // BUFFER SEND: playback_ aliases SystemController::playback_buffer_.
    // AudioDSP will pop these samples; the buffer condition signals availability.
    // Check whether the playback buffer accepted the samples.
    if (!playback_.push(samples.data(), static_cast<size_t>(count))) {
        cerr << "Playback buffer changed while FileIO was producing samples\n";
    }
}

// Check whether the configured storage path is currently usable.
bool FileIoManager::storage_available() const {
    // A drive flagged as removed is unavailable even if its mount folder still exists.
    if (storage_removed_) return false;

    // A real directory is required in both test and production.
    error_code error;
    if (!filesystem::is_directory(options_.storage, error) || error) return false;

    // Tests can use a temporary directory. The Raspberry Pi requires a mounted drive.
    if (!options_.require_mounted_storage) return true;
    return !mounted_source(options_.storage).empty();
}

// Find the device mounted at the configured storage path.
static string mounted_source(const filesystem::path& path) {
    // Let a missing or inaccessible mount path fail the lookup.
    error_code error;
    // Resolve any symlinks in the configured path.
    const auto canonical_path = filesystem::canonical(path, error);
    if (error) return {};

    // Linux escapes these four characters in mountinfo paths. Encode our path once
    // so the comparison uses the same spelling as the file, even for paths with spaces.
    string target;
    for (const char character : canonical_path.native()) {
        switch (character) {
            case ' ':  target += "\\040"; break;
            case '\t': target += "\\011"; break;
            case '\n': target += "\\012"; break;
            case '\\': target += "\\134"; break;
            default:   target += character; break;
        }
    }

    // Linux lists the mounts visible to this process.
    ifstream mounts("/proc/self/mountinfo");
    for (string line; getline(mounts, line);) {
        // Read one mount entry at a time.
        istringstream fields(line);
        // Mount point is the fifth field.
        string mount_id, parent_id, device_number, root, mount_point;
        // Skip mounts on other folders.
        if (!(fields >> mount_id >> parent_id >> device_number >> root >> mount_point)
            || mount_point != target) continue;

        // Optional mount fields end at a standalone '-'.
        string field;
        while (fields >> field && field != "-") {}
        // A complete entry has a separator.
        if (field != "-") continue;

        // After '-', Linux gives the type and source device.
        string filesystem_type, source;
        // Example: vfat /dev/sda1.
        if (fields >> filesystem_type >> source) return source;
    }
    // No mount was found for this exact path.
    return {};
}

// Compare the stored archive identity with the current file metadata.
static bool same_file(const ArchiveIdentity& identity, const struct stat& metadata) {
    // Match the file type, device, inode, size and full modification timestamp.
    return S_ISREG(metadata.st_mode) && identity.device == metadata.st_dev &&
           identity.inode == metadata.st_ino && identity.size == metadata.st_size &&
           identity.modified_seconds == metadata.st_mtim.tv_sec &&
           identity.modified_nanoseconds == metadata.st_mtim.tv_nsec;
}

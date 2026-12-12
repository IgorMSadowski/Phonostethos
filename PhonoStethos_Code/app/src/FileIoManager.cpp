/**
 * FileIoManager.cpp - implements th_FileIO: WAV recording/playback, archive management and FAT32 USB storage operations.
 *
 * CONNECTIONS: FileIoManager.h declares the class; FileIoManager.cpp implements it. SystemController posts one-slot mailbox requests. FileIO pops recording samples, pushes playback samples and reports completion through CommandQueue.
 *
 * FUNCTIONS:
 * Main methods are listed first; private helpers are implemented at the end.
 * - FileIoManager(): connect the owned resources/references used by this class.
 * - ~FileIoManager(): release this object's resources after its users have stopped.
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
 * - threadEntry(): recover the object pointer passed to pthread_create and call its worker loop.
 * - set_file_thread_policy(): request CPU 2 affinity and SCHED_FIFO priority 50.
 * - take_request(): copy a mailbox request locally and free its slot under the mailbox mutex.
 * - process_request(): dispatch a FileIO control request after releasing the mailbox mutex.
 * - finish_recording(): drain and finalize a recording, then send its worker result to Main.
 * - prepare_playback(): validate the selected file identity, open the WAV and prefill the playback buffer.
 * - list_archive(): scan files and attach their identities to an archive-ready result.
 * - mount_storage(): validate and mount a supported USB filesystem in FileIO.
 * - handle_removed_storage(): stop affected file activity and report unavailable storage.
 * - post_result(): construct a MainMessage and enqueue completion or error through CommandQueue.
 * - post_storage_status(): derive storage capabilities in FileIO and report them to Main.
 * - write_recording(): pop recorded samples and write/check them outside the sample-buffer mutex.
 * - read_playback(): read WAV samples and push them into the playback buffer for AudioDSP.
 * - storage_available(): check whether the configured storage path is currently usable.
 * - mounted_source(): look up the device mounted on the configured folder.
 * - same_file(): compare the archive entry with current file metadata before playback or deletion.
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
// Linux pthread CPU affinity:
// https://man7.org/linux/man-pages/man3/pthread_setaffinity_np.3.html
// Linux scheduling policies and real-time priorities:
// https://man7.org/linux/man-pages/man7/sched.7.html
// POSIX descriptor open/flags; related read/write/close system calls:
// https://man7.org/linux/man-pages/man2/open.2.html
// These links document external library/OS APIs; project class methods are
// implemented in the corresponding project headers and source files.


// Include the FileIoManager class/types used here; implements th_FileIO: WAV recording/playback, archive management and FAT32 USB storage operations.
#include "phonostethos/FileIoManager.h"
// Include the protocol class/types used here; defines and validates the client/server binary protocol.
#include "phonostethos/protocol.h"

// Include min/max, copying, sorting and other standard algorithms used in this file.
#include <algorithm>
// Include fixed-size sample and byte arrays whose capacity is known at compile time.
#include <array>
// Include errno and named system-call error codes.
#include <cerrno>
// Include diagnostics for a failed clock read or condition wait.
#include <cstdio>
// Include exit() and EXIT_FAILURE for unrecoverable thread errors.
#include <cstdlib>
// Include byte copying/comparison and readable system-error strings.
#include <cstring>
// Include descriptor open flags such as O_CLOEXEC and exclusive creation.
#include <fcntl.h>
// Include read mount information through a C++ input stream.
#include <fstream>
// Include console diagnostics and test results.
#include <iostream>
// Include POSIX thread creation, mutexes and condition-variable APIs.
#include <pthread.h>
// Include CPU affinity masks and Linux scheduling policies/priorities.
#include <sched.h>
// Include parse the fields of a mount-info record.
#include <sstream>
// Include filesystem mount and unmount calls used only by FileIO.
#include <sys/mount.h>
// Include file type/identity metadata and permission bits.
#include <sys/stat.h>
// Include clock_gettime() and timespec for the mailbox deadline.
#include <time.h>
// Verify that transferring a mailbox request cannot throw.
#include <type_traits>
// Include POSIX descriptor read/write/close and synchronization calls.
#include <unistd.h>
// Include move owned payloads into queues without copying their contents.
#include <utility>

// Allow the names in this namespace without repeating its prefix.
using namespace std;

// Keep these declarations in the project namespace and avoid global name collisions.
namespace phono_app {
// Look up the device mounted on the storage folder, including mounts made before startup.
// Defined with the other filesystem helpers at the end of this file.
static string mounted_source(const filesystem::path& path);

// Check that a selected archive entry still refers to the same file.
static bool same_file(const ArchiveIdentity& identity, const struct stat& metadata);

static_assert(std::is_nothrow_move_assignable_v<FileIoManager::Request>,
              "A mailbox request must move without throwing while the mutex is held.");
// Declare options for this operation.
// Declare recording for this operation.
// Declare playback for this operation.
// ==================== OBJECT SETUP ====================
FileIoManager::FileIoManager(
    const Options& options, CommandQueue& messages,
    CircularBuffer& recording,
    CircularBuffer& playback)
    : options_(options),
      // Call messages_ with the arguments shown here.
      messages_(messages),
      // Call recording_ with the arguments shown here.
      recording_(recording),
      // Call playback_ with the arguments shown here.
      playback_(playback) {
    // Initialize the mutex before sharing it with the other thread.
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

FileIoManager::~FileIoManager() {
    // Request teardown and join workers before destroying their shared resources.
    stop();
    // Release this condition variable after its waiters have stopped.
    pthread_cond_destroy(&mailbox_ready_);
    // Release this initialized mutex after its users have stopped.
    pthread_mutex_destroy(&mailbox_mutex_);
}

// ==================== MAIN METHODS - REPORT ORDER ====================

// Called only by th_FileIO: no other thread touches these SNDFILE handles.
// Create a new WAV exclusively so an existing recording is never overwritten.
bool FileIoManager::openRecordFile(const string& filename) {
    // Bring this named type or value into the current scope.
    using phono::protocol::Error;
    // Set last error to static_cast<uint8_t>(Error::StorageLost).
    last_error_ = static_cast<uint8_t>(Error::StorageLost);
    // Test the condition !storage_available() || recording_file_ || playback_file_.
    if (!storage_available() || recording_file_ || playback_file_) {
        // Report failure or no available item to the caller.
        return false;
    }
    /* API: ::open
     * Documentation: https://man7.org/linux/man-pages/man2/open.2.html
     * Open the path with the requested flags. Returns a file descriptor or -1 with errno. O_EXCL with O_CREAT prevents overwriting an existing recording.
     */
    // Set recording fd to ::open(filename.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600).
    recording_fd_ = ::open(filename.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    // Test the condition recording_fd_ < 0.
    if (recording_fd_ < 0) {
        last_error_ = static_cast<uint8_t>(errno == ENOSPC ? Error::DiskFull : Error::OpenError);
        // Report failure or no available item to the caller.
        return false;
    }
    // Declare info for this operation.
    SF_INFO info{};
    // Set info.samplerate to kSampleRate.
    info.samplerate = kSampleRate;
    // Set info.channels to 1.
    info.channels = 1;
    // Set info.format to SF_FORMAT_WAV | SF_FORMAT_PCM_16.
    info.format = SF_FORMAT_WAV | SF_FORMAT_PCM_16;
    /* API: sf_open_fd
     * Documentation: https://libsndfile.github.io/libsndfile/api.html
     * Create a libsndfile handle around an open descriptor. Supply read/write mode, SF_INFO and whether libsndfile should close the descriptor. This project checks and closes its own descriptor separately.
     */
    // Set recording file to sf_open_fd(recording_fd_, SFM_WRITE, &info, SF_FALSE).
    recording_file_ = sf_open_fd(recording_fd_, SFM_WRITE, &info, SF_FALSE);
    // Test the condition !recording_file_.
    if (!recording_file_) {
        // Initialize open error to errno.
        const int open_error = errno;
        /* API: ::close
         * Documentation: https://man7.org/linux/man-pages/man2/close.2.html
         * Release a descriptor after its owner has finished using it. Set the stored descriptor to -1 so it cannot be reused accidentally.
         */
        // Release this POSIX descriptor; the owner resets its stored descriptor to -1.
        ::close(recording_fd_);
        // Set recording fd to -1.
        recording_fd_ = -1;
        // Declare ignored for this operation.
        error_code ignored;
        filesystem::remove(filename, ignored);
        last_error_ = static_cast<uint8_t>(open_error == ENOSPC ? Error::DiskFull : Error::OpenError);
        // Report failure or no available item to the caller.
        return false;
    }
    // Set recording active to true.
    recording_active_ = true;
    // Update the shared recording error value atomically.
    recording_error_.store(0);
    // Set last error to 0.
    last_error_ = 0;
    // Report success, readiness or an available result to the caller.
    return true;
}

// Open the resolved WAV and reject an unsupported channel count, rate or sample format.
bool FileIoManager::openPlaybackFile(const string& filename) {
    // Bring this named type or value into the current scope.
    using phono::protocol::Error;
    // Set last error to static_cast<uint8_t>(Error::StorageLost).
    last_error_ = static_cast<uint8_t>(Error::StorageLost);
    // Test the condition !storage_available() || recording_file_ || playback_file_.
    if (!storage_available() || recording_file_ || playback_file_) {
        // Report failure or no available item to the caller.
        return false;
    }
    // Set playback fd to ::open(filename.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW).
    playback_fd_ = ::open(filename.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    // Test the condition playback_fd_ < 0.
    if (playback_fd_ < 0) {
        // Set last error to static_cast<uint8_t>(Error::ReadError).
        last_error_ = static_cast<uint8_t>(Error::ReadError);
        // Report failure or no available item to the caller.
        return false;
    }
    // Declare info for this operation.
    SF_INFO info{};
    // Set playback file to sf_open_fd(playback_fd_, SFM_READ, &info, SF_FALSE).
    playback_file_ = sf_open_fd(playback_fd_, SFM_READ, &info, SF_FALSE);
    // Set last error to static_cast<uint8_t>(Error::ReadError).
    last_error_ = static_cast<uint8_t>(Error::ReadError);
    // Test the condition !playback_file_.
    if (!playback_file_) { closeFile(); return false; }
    // Test the condition info.channels != 1 || info.samplerate != kSampleRate ||.
    if (info.channels != 1 || info.samplerate != kSampleRate ||
        (info.format & SF_FORMAT_TYPEMASK) != SF_FORMAT_WAV ||
        (info.format & SF_FORMAT_SUBMASK) != SF_FORMAT_PCM_16) {
        // Set last error to static_cast<uint8_t>(Error::UnsupportedWav).
        last_error_ = static_cast<uint8_t>(Error::UnsupportedWav);
        // Check libsndfile flush/finalization and close any open WAV handles/descriptors.
        closeFile();
        // Report failure or no available item to the caller.
        return false;
    }
    // Set last error to 0.
    last_error_ = 0;
    // Report success, readiness or an available result to the caller.
    return true;
}

// Write the requested PCM16 sample count through libsndfile and return the actual count.
sf_count_t FileIoManager::writeChunk(const int16_t* data, sf_count_t count) {
    /* API: sf_write_short
     * Documentation: https://libsndfile.github.io/libsndfile/api.html
     * Write the requested number of PCM16 sample items. Check that the returned count equals the requested count before accepting a successful recording write.
     */
    // Test the condition recording_file_ == nullptr.
    if (recording_file_ == nullptr) {
        // Return 0 to the caller.
        return 0;
    }
    // Return sf_write_short(recording_file_, data, count) to the caller.
    return sf_write_short(recording_file_, data, count);
}

// Read at most the requested PCM16 sample count through libsndfile.
sf_count_t FileIoManager::readChunk(int16_t* data, sf_count_t count) {
    /* API: sf_read_short
     * Documentation: https://libsndfile.github.io/libsndfile/api.html
     * Read PCM16 sample items. A short count can be the final block, zero can be EOF, and sf_error distinguishes a file error.
     */
    // Test the condition playback_file_ == nullptr.
    if (playback_file_ == nullptr) {
        // Return 0 to the caller.
        return 0;
    }
    // Return sf_read_short(playback_file_, data, count) to the caller.
    return sf_read_short(playback_file_, data, count);
}

// Check the server-resolved basename and remove that recording.
bool FileIoManager::deleteRecordFile(const string& filename) {
    // Bring this named type or value into the current scope.
    using phono::protocol::Error;
    // Set last error to static_cast<uint8_t>(Error::StorageLost).
    last_error_ = static_cast<uint8_t>(Error::StorageLost);
    // Test the condition !storage_available() || recording_file_ || playback_file_.
    if (!storage_available() || recording_file_ || playback_file_) {
        // Report failure or no available item to the caller.
        return false;
    }
    // A basename is a name, never a path supplied by the GUI.
    // Test the condition filename.empty() || filename.find_first_of("/\\") != string::npos || filename == "." || filename == "..".
    if (filename.empty() || filename.find_first_of("/\\") != string::npos || filename == "." || filename == "..") {
        // Set last error to static_cast<uint8_t>(Error::InvalidArgument).
        last_error_ = static_cast<uint8_t>(Error::InvalidArgument);
        // Report failure or no available item to the caller.
        return false;
    }
    // Declare error for this operation.
    error_code error;
    // Test the condition !filesystem::remove(options_.storage / filename, error) || error.
    if (!filesystem::remove(options_.storage / filename, error) || error) {
        // Set last error to static_cast<uint8_t>(Error::WriteError).
        last_error_ = static_cast<uint8_t>(Error::WriteError);
        // Report failure or no available item to the caller.
        return false;
    }
    // Set last error to 0.
    last_error_ = 0;
    // Report success, readiness or an available result to the caller.
    return true;
}

// The caller drains recording samples first; this method checks WAV finalization.
// Check libsndfile flush/finalization and close any open WAV handles/descriptors.
bool FileIoManager::closeFile() {
    // Bring this named type or value into the current scope.
    using phono::protocol::Error;
    // Initialize success to true.
    bool success = true;
    // Test the condition recording_file_.
    if (recording_file_) {
        /* API: sf_write_sync
         * Documentation: https://libsndfile.github.io/libsndfile/api.html
         * Flush libsndfile buffered recording data. Check sf_error and the final sf_close result as well.
         */
        // Call sf_write_sync with the arguments shown here.
        sf_write_sync(recording_file_);
        /* API: sf_error
         * Documentation: https://libsndfile.github.io/libsndfile/api.html
         * Read the libsndfile error associated with a handle. Compare with SF_ERR_NO_ERROR before claiming a write/finalization succeeded.
         */
        // Test the condition sf_error(recording_file_) != SF_ERR_NO_ERROR.
        if (sf_error(recording_file_) != SF_ERR_NO_ERROR) {
            // Update the shared recording error value atomically.
            recording_error_.store(static_cast<uint8_t>(Error::WriteError));
            // Set success to false.
            success = false;
        }
        /* API: sf_close
         * Documentation: https://libsndfile.github.io/libsndfile/api.html
         * Finalize the WAV header and release the libsndfile handle. Zero means success. FileIO owns this handle.
         */
        // Test the condition sf_close(recording_file_) != 0.
        if (sf_close(recording_file_) != 0) {
            // Test the condition recording_error_.load() == 0. If true, publish the new shared recording error value atomically.
            if (recording_error_.load() == 0) recording_error_.store(static_cast<uint8_t>(Error::FinalizeError));
            // Set success to false.
            success = false;
        }
        // Set recording file to nullptr.
        recording_file_ = nullptr;
    }
    // Test the condition recording_fd_ >= 0.
    if (recording_fd_ >= 0) {
        // Test the condition ::close(recording_fd_) != 0. If true, set success to false.
        if (::close(recording_fd_) != 0) success = false;
        // Set recording fd to -1.
        recording_fd_ = -1;
    }
    // Test the condition playback_file_.
    if (playback_file_) {
        // Test the condition sf_close(playback_file_) != 0. If true, set success to false.
        if (sf_close(playback_file_) != 0) success = false;
        // Set playback file to nullptr.
        playback_file_ = nullptr;
    }
    // Test the condition playback_fd_ >= 0.
    if (playback_fd_ >= 0) {
        // Test the condition ::close(playback_fd_) != 0. If true, set success to false.
        if (::close(playback_fd_) != 0) success = false;
        // Set playback fd to -1.
        playback_fd_ = -1;
    }
    // Return success to the caller.
    return success;
}

// Scan storage and return sorted WAV basenames.
vector<string> FileIoManager::getFileList() {
    // Declare names for this operation.
    vector<string> names;
    // Set last error to static_cast<uint8_t>(phono::protocol::Error::StorageLost).
    last_error_ = static_cast<uint8_t>(phono::protocol::Error::StorageLost);
    // Test the condition !storage_available().
    if (!storage_available()) {
        // Return names to the caller.
        return names;
    }
    // Declare error for this operation.
    error_code error;
    // Visit the specified items/indexes in order.
    for (filesystem::directory_iterator it(options_.storage, error), end;
         !error && it != end; it.increment(error)) {
        // Test the condition it->path().extension() == ".wav". If true, append the owned item at the back of this container.
        if (it->path().extension() == ".wav") names.push_back(it->path().filename().string());
    }
    // Test the condition error.
    if (error) {
        // Set last error to static_cast<uint8_t>(phono::protocol::Error::ReadError).
        last_error_ = static_cast<uint8_t>(phono::protocol::Error::ReadError);
        // Return {} to the caller.
        return {};
    }
    // Call sort with the arguments shown here.
    sort(names.begin(), names.end());
    // Set last error to 0.
    last_error_ = 0;
    // Return names to the caller.
    return names;
}

// Synchronize and unmount storage in FileIO, or request that operation from Main.
bool FileIoManager::ejectStorage() {
    // Bring this named type or value into the current scope.
    using phono::protocol::Error;
    // Set last error to static_cast<uint8_t>(Error::Busy).
    last_error_ = static_cast<uint8_t>(Error::Busy);
    // Test the condition recording_file_ || playback_file_.
    if (recording_file_ || playback_file_) {
        // Report failure or no available item to the caller.
        return false;
    }
    // Test the condition !storage_available().
    if (!storage_available()) {
        // Set last error to static_cast<uint8_t>(Error::StorageLost).
        last_error_ = static_cast<uint8_t>(Error::StorageLost);
        // Report failure or no available item to the caller.
        return false;
    }
    // Set last error to static_cast<uint8_t>(Error::UnmountError).
    last_error_ = static_cast<uint8_t>(Error::UnmountError);
    // Initialize fd to ::open(options_.storage.c_str(), O_RDONLY | O_DIRECTORY).
    const int fd = ::open(options_.storage.c_str(), O_RDONLY | O_DIRECTORY);
    // Test the condition fd < 0.
    if (fd < 0) {
        // Report failure or no available item to the caller.
        return false;
    }
    /* API: ::syncfs
     * Documentation: https://man7.org/linux/man-pages/man2/syncfs.2.html
     * Synchronize the filesystem containing this open descriptor. Check its result before allowing safe USB removal.
     */
    // Initialize synced to ::syncfs(fd) == 0.
    const bool synced = ::syncfs(fd) == 0;
    // Initialize closed to ::close(fd) == 0.
    const bool closed = ::close(fd) == 0;
    /* API: ::umount2
     * Documentation: https://man7.org/linux/man-pages/man2/umount2.2.html
     * Unmount the FAT32 mount point. Zero means success. Failure must not produce a safe-to-remove acknowledgement.
     */
    // Test the condition !synced || !closed || ::umount2(options_.storage.c_str(), 0) != 0.
    if (!synced || !closed || ::umount2(options_.storage.c_str(), 0) != 0) {
        // Report failure or no available item to the caller.
        return false;
    }
    // Set last error to 0.
    last_error_ = 0;
    // Report success, readiness or an available result to the caller.
    return true;
}

// Create this worker pthread once and retain its handle for joining.
bool FileIoManager::start() {
    // Test the condition worker_started_.
    if (worker_started_) {
        // Report success, readiness or an available result to the caller.
        return true;
    }
    /* API: pthread_create
     * Documentation: https://man7.org/linux/man-pages/man7/pthreads.7.html
     * Start a POSIX worker. Pass its pthread_t address, attributes (NULL for defaults), entry callback and context pointer. Returns 0 or an error number.
     */
    // Initialize result to pthread_create(&worker_, nullptr, &FileIoManager::threadEntry, this).
    const int result = pthread_create(&worker_, nullptr, &FileIoManager::threadEntry, this);
    // Test the condition result != 0.
    if (result != 0) {
        // Print the diagnostic or test result for the operator.
        cerr << "Cannot start FileIoManager: " << strerror(result) << '\n';
        // Report failure or no available item to the caller.
        return false;
    }
    // Set worker started to true.
    worker_started_ = true;
    // Report success, readiness or an available result to the caller.
    return true;
}

// Request teardown and join workers before destroying their shared resources.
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
    // Close this sample buffer's production gate while preserving accepted samples for draining.
    recording_.stop_producing();
    // Close this sample buffer's production gate while preserving accepted samples for draining.
    playback_.stop_producing();
    /* API: pthread_cond_broadcast
     * Documentation: https://man7.org/linux/man-pages/man7/pthreads.7.html
     * Wake all waiters so each can recheck the protected stop/data condition.
     */
    // Wake all waiters so each can recheck its protected data/stop predicate.
    pthread_cond_broadcast(&mailbox_ready_);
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
    // Wake one waiter; the protected record or sample buffer stores the actual data.
    pthread_cond_signal(&mailbox_ready_);
    // Accepted into the slot; the operation will complete later.
    return true;
}

// ==================== THREAD FLOW ====================

// This pthread owns all WAV handles and filesystem operations.
// FLOWCHART: th_FileIO -> take control request -> pop recording / push playback.
// Execute this class's thread loop in the order shown in its flowchart.
void FileIoManager::run() {
    // Request CPU 2 affinity and SCHED_FIFO priority 50.
    set_file_thread_policy();
    // Test the condition storage_available(). If true, set mounted device to mounted_source(options_.storage).
    if (storage_available()) mounted_device_ = mounted_source(options_.storage);
    // Derive storage capabilities in FileIO and report them to Main.
    post_storage_status(WorkerResultCode::FILEIO_READY, 0);
    // Repeat this block while its condition remains true; recheck shared state on each pass.
    while (true) {
        // Local control record; shared mailbox data stays protected.
        Request request{};
        // 1 = request, 0 = no request, -1 = stop.
        int mailbox_result = take_request(request);
        // Worker is stopping and has no pending mailbox item.
        if (mailbox_result < 0) break;
        // Test the condition mailbox_result > 0.
        if (mailbox_result > 0) {
            // Test the condition request.kind == RequestKind::OPEN_RECORD.
            if (request.kind == RequestKind::OPEN_RECORD) {
                // Set recording operation to request.operation_id.
                recording_operation_ = request.operation_id;
            }
            // Mailbox mutex is already released. Slow file calls must not hold it.
            // Dispatch a FileIO control request after releasing the mailbox mutex.
            process_request(request);
        }

        // Test the condition recording_active_ && recording_file_ != nullptr.
        if (recording_active_ && recording_file_ != nullptr) {
            // Test the condition !storage_available().
            if (!storage_available()) {
                // Close this sample buffer's production gate while preserving accepted samples for draining.
                recording_.stop_producing();
                // Discard the previous contents/state of this object.
                recording_.clear();
                // Call sf_close with the arguments shown here.
                sf_close(recording_file_);
                // Set recording file to nullptr.
                recording_file_ = nullptr;
                // Test the condition recording_fd_ >= 0.
                if (recording_fd_ >= 0) ::close(recording_fd_);
                // Set recording fd to -1.
                recording_fd_ = -1;
                // Set recording active to false.
                recording_active_ = false;
                // Publish the new shared recording error value atomically.
                recording_error_.store(static_cast<uint8_t>(phono::protocol::Error::StorageLost));
                // Call post_result with the arguments shown here.
                // Name this field, choice or argument: recording operation.
                post_result(WorkerResultCode::RECORD_CLOSED,
                            recording_operation_,
                            static_cast<uint8_t>(phono::protocol::Error::StorageLost));
            // Follow the alternative path when the previous condition is false.
            } else {
                // Test the condition !write_recording().
                if (!write_recording()) {
                    // Declare close request for this operation.
                    Request close_request;
                    // Set close request.kind to RequestKind::CLOSE_RECORD.
                    close_request.kind = RequestKind::CLOSE_RECORD;
                    // Set close request.operation id to recording_operation_.
                    close_request.operation_id = recording_operation_;
                    // Dispatch a FileIO control request after releasing the mailbox mutex.
                    process_request(close_request);
                }
            }
        }
        // Test the condition playback_active_.
        if (playback_active_) {
            // Read WAV samples and push them into the playback buffer for AudioDSP.
            read_playback();
        }
    }
    // Test the condition recording_file_ != nullptr.
    if (recording_file_ != nullptr) {
        // Repeat this block while its condition remains true; recheck shared state on each pass.
        // Call write_recording with the arguments shown here.
        while (!recording_.isEmpty() && write_recording()) {}
        // Call sf_write_sync with the arguments shown here.
        sf_write_sync(recording_file_);
        // Call sf_close with the arguments shown here.
        sf_close(recording_file_);
    }
    // Test the condition recording_fd_ >= 0.
    if (recording_fd_ >= 0) ::close(recording_fd_);
    // Test the condition playback_file_ != nullptr. If true, call sf_close with the arguments shown here.
    if (playback_file_ != nullptr) sf_close(playback_file_);
    // Test the condition playback_fd_ >= 0.
    if (playback_fd_ >= 0) ::close(playback_fd_);
}

// Recover the object pointer passed to pthread_create and call its worker loop.
// ==================== PRIVATE HELPERS ====================

void* FileIoManager::threadEntry(void* context) {
    static_cast<FileIoManager*>(context)->run();
    // Return nullptr to the caller.
    return nullptr;
}

// Request CPU 2 affinity and SCHED_FIFO priority 50.
void FileIoManager::set_file_thread_policy() {
    // Declare cpus for this operation.
    cpu_set_t cpus;
    // Call CPU_ZERO with the arguments shown here.
    CPU_ZERO(&cpus);
    // Call CPU_SET with the arguments shown here.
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
        // Call pthread_setaffinity_np with the arguments shown here.
        pthread_setaffinity_np(pthread_self(), sizeof(cpus), &cpus);
    // Test the condition affinity_result != 0.
    if (affinity_result != 0) {
        // Print the diagnostic or test result for the operator.
        cerr << "FileIO thread CPU affinity not set: "
                  << strerror(affinity_result) << '\n';
    }
    // Declare priority for this operation.
    sched_param priority{};
    // Set priority.sched priority to 50.
    priority.sched_priority = 50;
    const int scheduling_result =
        /* API: pthread_setschedparam
         * Documentation: https://man7.org/linux/man-pages/man7/pthreads.7.html
         * Request the scheduling policy and sched_priority stored in sched_param. FIFO 80 is AudioDSP and FIFO 50 is FileIO. SCHED_OTHER requires priority 0.
         */
        // Call pthread_setschedparam with the arguments shown here.
        pthread_setschedparam(pthread_self(), SCHED_FIFO, &priority);
    // Test the condition scheduling_result != 0.
    if (scheduling_result != 0) {
        // Print the diagnostic or test result for the operator.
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
// FLOWCHART: "Check/process pending FileIO control request" dispatches here.
// Dispatch a FileIO control request after releasing the mailbox mutex.
void FileIoManager::process_request(const Request& request) {
    // Bring this named type or value into the current scope.
    using phono::protocol::Error;
    // Choose one branch from the supplied command/state value.
    switch (request.kind) {
        // Handle the RequestKind::OPEN_RECORD choice in this switch.
        case RequestKind::OPEN_RECORD: {
            // Initialize opened to openRecordFile(request.path.string()).
            const bool opened = openRecordFile(request.path.string());
            // Call post_result with the arguments shown here.
            post_result(WorkerResultCode::OPEN_READY, request.operation_id, opened ? 0 : last_error_);
            return;
        }
        // Handle the RequestKind::CLOSE_RECORD choice in this switch.
        case RequestKind::CLOSE_RECORD:
            // Drain and finalize a recording, then send its worker result to Main.
            finish_recording(request);
            return;
        // Handle the RequestKind::PREPARE_PLAYBACK choice in this switch.
        case RequestKind::PREPARE_PLAYBACK:
            // Validate the selected file identity, open the WAV and prefill the playback buffer.
            prepare_playback(request);
            return;
        // Handle the RequestKind::STOP_PLAYBACK choice in this switch.
        case RequestKind::STOP_PLAYBACK: {
            // Close this sample buffer's production gate while preserving accepted samples for draining.
            playback_.stop_producing();
            // Discard the previous contents/state of this object.
            playback_.clear();
            // Initialize success to closeFile().
            const bool success = closeFile();
            // Set playback active to false.
            playback_active_ = false;
            // Call post_result with the arguments shown here.
            post_result(WorkerResultCode::PLAYBACK_CLOSED,
                        request.operation_id,
                        success ? 0
                                : static_cast<uint8_t>(Error::FinalizeError));
            return;
        }
        // Handle the RequestKind::LIST choice in this switch.
        case RequestKind::LIST:
            // Scan files and attach their identities to an archive-ready result.
            list_archive(request);
            return;
        // Handle the RequestKind::DELETE choice in this switch.
        case RequestKind::DELETE: {
            // Allocate file metadata storage for the checked stat/fstat call.
            struct stat metadata {};
            // Initialize path to options_.storage / request.identity.basename.
            const auto path = options_.storage / request.identity.basename;
            /* API: lstat
             * Documentation: https://man7.org/linux/man-pages/man2/lstat.2.html
             * Read path metadata without following its final symbolic link. Check the return and expected regular-file identity before file operations.
             */
            // Test the condition ::lstat(path.c_str(), &metadata) != 0 || !same_file(request.identity, metadata).
            if (::lstat(path.c_str(), &metadata) != 0 || !same_file(request.identity, metadata)) {
                // Call post_result with the arguments shown here.
                post_result(WorkerResultCode::RECORDING_DELETED, request.operation_id,
                            static_cast<uint8_t>(Error::StaleFileId));
                return;
            }
            // Delete only the validated selected recording and retain the returned success/failure.
            const bool deleted = deleteRecordFile(request.identity.basename);
            // Call post_result with the arguments shown here.
            post_result(WorkerResultCode::RECORDING_DELETED, request.operation_id, deleted ? 0 : last_error_);
            return;
        }

        // Handle the RequestKind::EJECT choice in this switch.
        case RequestKind::EJECT: {
            // Initialize ejected to ejectStorage().
            const bool ejected = ejectStorage();
            // Call post_result with the arguments shown here.
            post_result(WorkerResultCode::STORAGE_EJECTED, request.operation_id, ejected ? 0 : last_error_);
            return;
        }
        // Handle the RequestKind::MOUNT choice in this switch.
        case RequestKind::MOUNT:
            // Validate and mount a supported USB filesystem in FileIO.
            mount_storage(request);
            return;
        // Handle the RequestKind::DEVICE_REMOVED choice in this switch.
        case RequestKind::DEVICE_REMOVED:
            // Stop affected file activity and report unavailable storage.
            handle_removed_storage(request);
            return;
        // Handle the RequestKind::REFRESH_STORAGE choice in this switch.
        case RequestKind::REFRESH_STORAGE:
            // Call post_storage_status with the arguments shown here.
            post_storage_status(WorkerResultCode::STORAGE_CHANGED, request.operation_id);
            return;
    }
}

// Stop path: drain accepted samples, close WAV, then report the result to Main.
// Drain and finalize a recording, then send its worker result to Main.
void FileIoManager::finish_recording(const Request& request) {
    // Bring this named type or value into the current scope.
    using phono::protocol::Error;
    // Initialize success to true.
    bool success = true;
    // Repeat this block while its condition remains true; recheck shared state on each pass.
    while (!recording_.isEmpty() && success) {
        // Set success to write_recording().
        success = write_recording();
    }
    // Test the condition !recording_.isEmpty(). If true, discard the previous contents/state of this object.
    if (!recording_.isEmpty()) recording_.clear();
    // Test the condition !closeFile(). If true, set success to false.
    if (!closeFile()) success = false;
    // Set recording active to false.
    recording_active_ = false;
    // Read the shared atomic value into this local snapshot.
    uint8_t final_error = recording_error_.load();
    // Test the condition final_error == 0 && !success.
    if (final_error == 0 && !success) {
        // Set final error to static_cast<uint8_t>(Error::FinalizeError).
        final_error = static_cast<uint8_t>(Error::FinalizeError);
    }
    // Call post_result with the arguments shown here.
    post_result(WorkerResultCode::RECORD_CLOSED, request.operation_id, final_error);
    // Set recording operation to 0.
    recording_operation_ = 0;
    return;
}

// Playback path: validate the selected file, open it and fill playbackBuffer.
// Validate the selected file identity, open the WAV and prefill the playback buffer.
void FileIoManager::prepare_playback(const Request& request) {
    // Bring this named type or value into the current scope.
    using phono::protocol::Error;
    // Test the condition !storage_available() || recording_file_ != nullptr ||.
    if (!storage_available() || recording_file_ != nullptr || playback_file_ != nullptr) {
        // Call post_result with the arguments shown here.
        post_result(WorkerResultCode::PLAYBACK_READY,
                    request.operation_id,
                    static_cast<uint8_t>(Error::StorageLost));
        return;
    }
    // Initialize path to options_.storage / request.identity.basename.
    const auto path = options_.storage / request.identity.basename;
    // Allocate file metadata storage for the checked stat/fstat call.
    struct stat metadata {};
    // Test the condition ::lstat(path.c_str(), &metadata) != 0 ||.
    if (::lstat(path.c_str(), &metadata) != 0 || !same_file(request.identity, metadata)) {
        // Call post_result with the arguments shown here.
        post_result(WorkerResultCode::PLAYBACK_READY,
                    request.operation_id,
                    static_cast<uint8_t>(Error::StaleFileId));
        return;
    }
    // Test the condition !openPlaybackFile(path.string()).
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
    // Test the condition ::fstat(playback_fd_, &opened_metadata) != 0 || !same_file(request.identity, opened_metadata).
    if (::fstat(playback_fd_, &opened_metadata) != 0 || !same_file(request.identity, opened_metadata)) {
        // Check libsndfile flush/finalization and close any open WAV handles/descriptors.
        closeFile();
        // Call post_result with the arguments shown here.
        post_result(WorkerResultCode::PLAYBACK_READY, request.operation_id,
                    static_cast<uint8_t>(Error::StaleFileId));
        return;
    }
    // Discard the previous contents/state of this object.
    playback_.clear();
    // Test the condition !playback_.begin_session().
    if (!playback_.begin_session()) {
        // Call sf_close with the arguments shown here.
        sf_close(playback_file_);
        // Set playback file to nullptr.
        playback_file_ = nullptr;
        // Release this POSIX descriptor; the owner resets its stored descriptor to -1.
        ::close(playback_fd_);
        // Set playback fd to -1.
        playback_fd_ = -1;
        // Call post_result with the arguments shown here.
        post_result(WorkerResultCode::PLAYBACK_READY,
                    request.operation_id,
                    static_cast<uint8_t>(Error::Busy));
        return;
    }
    // Set playback active to true.
    playback_active_ = true;
    // Set playback operation to request.operation_id.
    playback_operation_ = request.operation_id;
    // Read WAV samples and push them into the playback buffer for AudioDSP.
    read_playback();
    // Call post_result with the arguments shown here.
    post_result(WorkerResultCode::PLAYBACK_READY, request.operation_id);
    return;
}

// Build an archive reply with the identity of each current WAV file.
// Scan files and attach their identities to an archive-ready result.
void FileIoManager::list_archive(const Request& request) {
    // Bring this named type or value into the current scope.
    using phono::protocol::Error;
    // Declare message for this operation.
    MainMessage message;
    // Set message.kind to MessageKind::WORKER_RESULT.
    message.kind = MessageKind::WORKER_RESULT;
    // Set message.operation id to request.operation_id.
    message.operation_id = request.operation_id;
    // Set message.result code to WorkerResultCode::ARCHIVE_READY.
    message.result_code = WorkerResultCode::ARCHIVE_READY;
    // Initialize filenames to getFileList().
    const auto filenames = getFileList();
    // Test the condition last_error_ != 0.
    if (last_error_ != 0) {
        // Set message.kind to MessageKind::WORKER_ERROR.
        message.kind = MessageKind::WORKER_ERROR;
        // Set message.error code to last_error_.
        message.error_code = last_error_;
    // Follow the alternative path when the previous condition is false.
    } else {
        // Visit the specified items/indexes in order.
        for (const auto& filename : filenames) {
            // Allocate file metadata storage for the checked stat/fstat call.
            struct stat metadata {};
            // Initialize path to options_.storage / filename.
            const auto path = options_.storage / filename;
            // Test the condition ::lstat(path.c_str(), &metadata) == 0 && S_ISREG(metadata.st_mode).
            if (::lstat(path.c_str(), &metadata) == 0 && S_ISREG(metadata.st_mode)) {
                // Append the owned item at the back of this container.
                message.archive.push_back({filename, metadata.st_dev, metadata.st_ino,
                                           // Keep the full modification timestamp.
                                           metadata.st_size, metadata.st_mtim.tv_sec, metadata.st_mtim.tv_nsec});
            }
        }
    }
    // Send this record through the named protected queue; the receiver handles it later.
    messages_.enqueue(move(message));
    return;
}

// Mount/check the USB device in FileIO, keeping filesystem calls out of Main.
// Validate and mount a supported USB filesystem in FileIO.
void FileIoManager::mount_storage(const Request& request) {
    // Bring this named type or value into the current scope.
    using phono::protocol::Error;
    // Test the condition !options_.require_mounted_storage.
    if (!options_.require_mounted_storage) {
        // Declare mount error for this operation.
        error_code mount_error;
        // Test the condition filesystem::is_directory(options_.storage, mount_error) &&.
        if (filesystem::is_directory(options_.storage, mount_error) && !mount_error) {
            // Set mounted device to request.path.string().
            mounted_device_ = request.path.string();
            // Set storage removed to false.
            storage_removed_ = false;
            // Call post_storage_status with the arguments shown here.
            post_storage_status(WorkerResultCode::STORAGE_CHANGED, request.operation_id);
            return;
        }
    }
    // Test the condition storage_available().
    if (storage_available()) {
        // Test the condition mounted_device_.empty().
        if (mounted_device_.empty()) {
            // Set mounted device to mounted_source(options_.storage).
            mounted_device_ = mounted_source(options_.storage);
            // Test the condition mounted_device_.empty().
            if (mounted_device_.empty()) {
                // Set mounted device to request.path.string().
                mounted_device_ = request.path.string();
            }
        }
        // Call post_storage_status with the arguments shown here.
        post_storage_status(WorkerResultCode::STORAGE_CHANGED, request.operation_id);
        return;
    }
    // Test the condition storage_removed_ && ::umount2(options_.storage.c_str(), 0) != 0 &&.
    if (storage_removed_ && ::umount2(options_.storage.c_str(), 0) != 0 &&
        errno != EINVAL && errno != ENOENT) {
        // Print the diagnostic or test result for the operator.
        cerr << "Cannot release removed storage mount: "
                  << strerror(errno) << '\n';
        // Call post_result with the arguments shown here.
        post_result(WorkerResultCode::STORAGE_CHANGED,
                    request.operation_id,
                    static_cast<uint8_t>(Error::StorageLost));
        return;
    }
    // Test the condition request.path.empty() || request.filesystem_type.empty().
    if (request.path.empty() || request.filesystem_type.empty()) {
        // Call post_result with the arguments shown here.
        post_result(WorkerResultCode::STORAGE_CHANGED,
                    request.operation_id,
                    static_cast<uint8_t>(Error::InvalidArgument));
        return;
    }
    /* API: mount
     * Documentation: https://man7.org/linux/man-pages/man2/mount.2.html
     * Mount the device on the configured directory with the selected filesystem/flags. Returns 0 or -1 with errno. FileIO performs this work outside audio/queue locks.
     */
    // Test the condition ::mount(request.path.c_str(), options_.storage.c_str(),.
    if (::mount(request.path.c_str(), options_.storage.c_str(),
                request.filesystem_type.c_str(),
                MS_NODEV | MS_NOSUID | MS_NOEXEC, nullptr) != 0) {
        // Print the diagnostic or test result for the operator.
        cerr << "Cannot mount " << request.path << " on "
                  << options_.storage << ": " << strerror(errno)
                  << '\n';
        // Call post_result with the arguments shown here.
        post_result(WorkerResultCode::STORAGE_CHANGED,
                    request.operation_id,
                    static_cast<uint8_t>(Error::StorageLost));
        return;
    }
    // Set mounted device to request.path.string().
    mounted_device_ = request.path.string();
    // Set storage removed to false.
    storage_removed_ = false;
    // Call post_storage_status with the arguments shown here.
    post_storage_status(WorkerResultCode::STORAGE_CHANGED, request.operation_id);
    return;
}

// USB removal: stop producers, release open files and notify Main.
// Stop affected file activity and report unavailable storage.
void FileIoManager::handle_removed_storage(const Request& request) {
    // Bring this named type or value into the current scope.
    using phono::protocol::Error;
    // Test the condition request.path.string() != mounted_device_.
    if (request.path.string() != mounted_device_) {
        // Call post_storage_status with the arguments shown here.
        post_storage_status(WorkerResultCode::STORAGE_CHANGED, request.operation_id);
        return;
    }
    // Set storage removed to true.
    storage_removed_ = true;
    // Close this sample buffer's production gate while preserving accepted samples for draining.
    recording_.stop_producing();
    // Initialize had recording to recording_file_ != nullptr.
    const bool had_recording = recording_file_ != nullptr;
    // Read the shared atomic value into this local snapshot.
    uint8_t close_error = recording_error_.load();
    // Test the condition recording_file_ != nullptr.
    if (recording_file_ != nullptr) {
        // Repeat this block while its condition remains true; recheck shared state on each pass.
        // Call write_recording with the arguments shown here.
        while (!recording_.isEmpty() && write_recording()) {}
        // Test the condition !recording_.isEmpty(). If true, discard the previous contents/state of this object.
        if (!recording_.isEmpty()) recording_.clear();
        // Test the condition recording_error_.load() != 0.
        if (recording_error_.load() != 0) {
            // Read the shared atomic value into this local snapshot.
            close_error = recording_error_.load();
        }
        // Call sf_write_sync with the arguments shown here.
        sf_write_sync(recording_file_);
        // Test the condition sf_error(recording_file_) != SF_ERR_NO_ERROR &&.
        if (sf_error(recording_file_) != SF_ERR_NO_ERROR && close_error == 0) {
            // Set close error to static_cast<uint8_t>(Error::WriteError).
            close_error = static_cast<uint8_t>(Error::WriteError);
        }
        // Test the condition sf_close(recording_file_) != 0 && close_error == 0.
        if (sf_close(recording_file_) != 0 && close_error == 0) {
            // Set close error to static_cast<uint8_t>(Error::FinalizeError).
            close_error = static_cast<uint8_t>(Error::FinalizeError);
        }
        // Set recording file to nullptr.
        recording_file_ = nullptr;
    }
    // Test the condition recording_fd_ >= 0.
    if (recording_fd_ >= 0) {
        // Test the condition ::close(recording_fd_) != 0 && close_error == 0.
        if (::close(recording_fd_) != 0 && close_error == 0) {
            // Set close error to static_cast<uint8_t>(Error::FinalizeError).
            close_error = static_cast<uint8_t>(Error::FinalizeError);
        }
        // Set recording fd to -1.
        recording_fd_ = -1;
    }
    // Set recording active to false.
    recording_active_ = false;
    // Test the condition had_recording.
    if (had_recording) {
        // Call post_result with the arguments shown here.
        // Declare close error for this operation.
        post_result(WorkerResultCode::RECORD_CLOSED, recording_operation_, close_error);
        // Set recording operation to 0.
        recording_operation_ = 0;
    }
    // Close this sample buffer's production gate while preserving accepted samples for draining.
    playback_.stop_producing();
    // Discard the previous contents/state of this object.
    playback_.clear();
    // Initialize had playback to playback_file_ != nullptr.
    const bool had_playback = playback_file_ != nullptr;
    // Initialize playback close error to 0.
    uint8_t playback_close_error = 0;
    // Test the condition playback_file_ != nullptr.
    if (playback_file_ != nullptr) {
        // Test the condition sf_close(playback_file_) != 0.
        if (sf_close(playback_file_) != 0) {
            playback_close_error =
                static_cast<uint8_t>(Error::FinalizeError);
        }
        // Set playback file to nullptr.
        playback_file_ = nullptr;
    }
    // Test the condition playback_fd_ >= 0.
    if (playback_fd_ >= 0) {
        // Test the condition ::close(playback_fd_) != 0 && playback_close_error == 0.
        if (::close(playback_fd_) != 0 && playback_close_error == 0) {
            playback_close_error =
                static_cast<uint8_t>(Error::FinalizeError);
        }
        // Set playback fd to -1.
        playback_fd_ = -1;
    }
    // Set playback active to false.
    playback_active_ = false;
    // Test the condition had_playback.
    if (had_playback) {
        // Call post_result with the arguments shown here.
        // Declare playback close error for this operation.
        post_result(WorkerResultCode::PLAYBACK_CLOSED, playback_operation_, playback_close_error);
    }
    // Set playback operation to 0.
    playback_operation_ = 0;
    // Discard the previous contents/state of this object.
    mounted_device_.clear();
    // Test the condition ::umount2(options_.storage.c_str(), 0) != 0 && errno != EINVAL &&.
    if (::umount2(options_.storage.c_str(), 0) != 0 && errno != EINVAL && errno != ENOENT) {
        // Print the diagnostic or test result for the operator.
        cerr << "Cannot unmount removed storage: " << strerror(errno)
                  << '\n';
    }
    // Keep the variables in this block local.
    {
        // Declare message for this operation.
        MainMessage message;
        // Set message.kind to MessageKind::WORKER_RESULT.
        message.kind = MessageKind::WORKER_RESULT;
        // Set message.operation id to request.operation_id.
        message.operation_id = request.operation_id;
        // Set message.result code to WorkerResultCode::STORAGE_CHANGED.
        message.result_code = WorkerResultCode::STORAGE_CHANGED;
        // Send this record through the named protected queue; the receiver handles it later.
        messages_.enqueue(move(message));
    }
    return;
}

// Declare error for this operation.
void FileIoManager::post_result(WorkerResultCode code, uint32_t operation_id, uint8_t error) {
    // Declare message for this operation.
    MainMessage message;
    // Set message.kind to MessageKind::WORKER_RESULT.
    message.kind = MessageKind::WORKER_RESULT;
    // Test the condition error != 0.
    if (error != 0) {
        // Set message.kind to MessageKind::WORKER_ERROR.
        message.kind = MessageKind::WORKER_ERROR;
    }
    // Set message.operation id to operation_id.
    message.operation_id = operation_id;
    // Set message.result code to code.
    message.result_code = code;
    // Set message.error code to error.
    message.error_code = error;
    // QUEUE SEND: messages_ is the SAME command_queue_ that Main dequeues.
    // This reports completion/failure; it does not write into Main's pending_ record.
    // Send this record through the named protected queue; the receiver handles it later.
    messages_.enqueue(move(message));
}

// Declare operation id for this operation.
void FileIoManager::post_storage_status(WorkerResultCode code, uint32_t operation_id) {
    // Declare message for this operation.
    MainMessage message;
    // Set message.kind to MessageKind::WORKER_RESULT.
    message.kind = MessageKind::WORKER_RESULT;
    // Set message.operation id to operation_id.
    message.operation_id = operation_id;
    // Set message.result code to code.
    message.result_code = code;
    // Declare error for this operation.
    error_code error;
    // Test the condition !mounted_device_.empty() && !storage_removed_.
    if (!mounted_device_.empty() && !storage_removed_) {
        // Update message.storage flags using |= phono::protocol::StoragePresent.
        message.storage_flags |= phono::protocol::StoragePresent;
    }
    // Test the condition storage_available().
    if (storage_available()) {
        // Update message.storage flags using |= phono::protocol::StorageMounted.
        message.storage_flags |= phono::protocol::StorageMounted;
        // Test the condition ::access(options_.storage.c_str(), R_OK) == 0.
        if (::access(options_.storage.c_str(), R_OK) == 0) {
            // Update message.storage flags using |= phono::protocol::StorageReadable.
            message.storage_flags |= phono::protocol::StorageReadable;
        }
        // Test the condition ::access(options_.storage.c_str(), W_OK) == 0.
        if (::access(options_.storage.c_str(), W_OK) == 0) {
            // Update message.storage flags using |= phono::protocol::StorageWritable.
            message.storage_flags |= phono::protocol::StorageWritable;
        }
        // Discard the previous contents/state of this object.
        error.clear();
        // Initialize space to filesystem::space(options_.storage, error).
        const auto space = filesystem::space(options_.storage, error);
        // Test the condition !error && space.available >= 1024 * 1024.
        if (!error && space.available >= 1024 * 1024) {
            // Update message.storage flags using |= phono::protocol::StorageSpaceOk.
            message.storage_flags |= phono::protocol::StorageSpaceOk;
        }
    }
    // Send this record through the named protected queue; the receiver handles it later.
    messages_.enqueue(move(message));
}

// pop() releases its buffer mutex before the potentially slow disk write.
// Pop recorded samples and write/check them outside the sample-buffer mutex.
bool FileIoManager::write_recording() {
    // Initialize file to recording_file_.
    auto* file = recording_file_;
    // Test the condition file == nullptr.
    if (file == nullptr) {
        // Report failure or no available item to the caller.
        return false;
    }
    // Test the condition !storage_available().
    if (!storage_available()) {
        // Publish the new shared recording error value atomically.
        recording_error_.store(static_cast<uint8_t>(phono::protocol::Error::StorageLost));
        // Close this sample buffer's production gate while preserving accepted samples for draining.
        recording_.stop_producing();
        // Report failure or no available item to the caller.
        return false;
    }
    // Complete this expression or declaration.
    array<int16_t, kPeriodFrames> samples{};
    // BUFFER RECEIVE: recording_ aliases SystemController::recording_buffer_.
    // AudioDSP pushed the samples; pop unlocks before the disk write below.
    // Initialize count to recording_.pop(samples.data(), samples.size()).
    const auto count = recording_.pop(samples.data(), samples.size());
    // Test the condition count == 0.
    if (count == 0) {
        // Report success, readiness or an available result to the caller.
        return true;
    }
    // Initialize written to writeChunk(samples.data(), static_cast<sf_count_t>(count)).
    const auto written = writeChunk(samples.data(), static_cast<sf_count_t>(count));
    // Test the condition written != static_cast<sf_count_t>(count).
    if (written != static_cast<sf_count_t>(count)) {
        // Initialize error to errno == ENOSPC.
        const auto error = errno == ENOSPC
                               ? phono::protocol::Error::DiskFull
                               : phono::protocol::Error::WriteError;
        // Print the diagnostic or test result for the operator.
        cerr << "Audio recording write failed: " << sf_strerror(file) << '\n';
        // Update the shared recording error value atomically.
        recording_error_.store(static_cast<uint8_t>(error));
        // Close this sample buffer's production gate while preserving accepted samples for draining.
        recording_.stop_producing();
        // Report failure or no available item to the caller.
        return false;
    }
    // Report success, readiness or an available result to the caller.
    return true;
}

// Read only what fits: FileIO produces playback; AudioDSP consumes it.
// Read WAV samples and push them into the playback buffer for AudioDSP.
void FileIoManager::read_playback() {
    // Initialize file to playback_file_.
    auto* file = playback_file_;
    // Initialize operation id to playback_operation_.
    const auto operation_id = playback_operation_;
    // Test the condition file == nullptr || !playback_active_.
    if (file == nullptr || !playback_active_) {
        return;
    }
    // Initialize available to playback_.available_capacity().
    const auto available = playback_.available_capacity();
    // Test the condition available == 0.
    if (available == 0) {
        return;
    }
    // Complete this expression or declaration.
    array<int16_t, kPeriodFrames> samples{};
    // Initialize requested to min(available, samples.size()).
    const auto requested = min(available, samples.size());
    // Initialize count to readChunk(samples.data(), static_cast<sf_count_t>(requested)).
    const auto count = readChunk(samples.data(), static_cast<sf_count_t>(requested));
    // Test the condition count < 0 || sf_error(file) != SF_ERR_NO_ERROR.
    if (count < 0 || sf_error(file) != SF_ERR_NO_ERROR) {
        // Print the diagnostic or test result for the operator.
        cerr << "Playback WAV read failed: " << sf_strerror(file) << '\n';
        // Close this sample buffer's production gate while preserving accepted samples for draining.
        playback_.stop_producing();
        // Set playback active to false.
        playback_active_ = false;
        // Call post_result with the arguments shown here.
        post_result(WorkerResultCode::PLAYBACK_FINISHED, operation_id,
                    static_cast<uint8_t>(phono::protocol::Error::ReadError));
        return;
    }
    // Test the condition count == 0.
    if (count == 0) {
        // Close this sample buffer's production gate while preserving accepted samples for draining.
        playback_.stop_producing();
        // Set playback active to false.
        playback_active_ = false;
        return;
    }
    // BUFFER SEND: playback_ aliases SystemController::playback_buffer_.
    // AudioDSP will pop these samples; the buffer condition signals availability.
    // Test the condition !playback_.push(samples.data(), static_cast<size_t>(count)).
    if (!playback_.push(samples.data(), static_cast<size_t>(count))) {
        // Print the diagnostic or test result for the operator.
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

static bool same_file(const ArchiveIdentity& identity, const struct stat& metadata) {
    // Match the file type, device, inode, size and full modification timestamp.
    return S_ISREG(metadata.st_mode) && identity.device == metadata.st_dev &&
           identity.inode == metadata.st_ino && identity.size == metadata.st_size &&
           identity.modified_seconds == metadata.st_mtim.tv_sec &&
           identity.modified_nanoseconds == metadata.st_mtim.tv_nsec;
}


}

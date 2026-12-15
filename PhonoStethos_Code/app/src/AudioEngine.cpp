/**
 * AudioEngine.cpp - implements th_AudioDSP: live capture, filtered/gained output, stored playback and FFT publication.
 *
 * CONNECTIONS: 
 * AudioEngine.h declares the class; 
 * AudioEngine.cpp implements it. 
 * SystemController owns this object and passes DspProcessor, CommandQueue, DataQueue and both CircularBuffers by reference. 
 * Main posts mailbox requests; AudioDSP returns results through CommandQueue.
 *
 * FUNCTIONS:
 * Main methods are listed first; private helpers are implemented at the end.
 * - AudioEngine(): connect the owned resources/references used by this class.
 * - ~AudioEngine(): release this object's resources after its users have stopped.
 * - initAlsa(): open and configure microphone capture and headphone output for mono PCM16 at 8 kHz.
 * - readFrames(): read capture frames with ALSA and return the actual count or negative error.
 * - writeFrames(): write headphone frames with ALSA, accounting for partial transfers.
 * - suspendCapture(): drop pending microphone capture before stored playback begins.
 * - resumeCapture(): reopen and configure microphone capture after stored playback finishes.
 * - ready(): read the atomic audio-initialization readiness flag.
 * - start(): create this worker pthread once and retain its handle for joining.
 * - stop(): request teardown and join workers before destroying their shared resources.
 * - request(): put one control record into the worker mailbox if its slot is free.
 * - run(): execute this class's thread loop in the order shown in its flowchart.
 * - threadEntry(): recover the object pointer passed to pthread_create and call its worker loop.
 * - set_audio_thread_policy(): request CPU 1 affinity and SCHED_FIFO priority 80.
 * - take_request(): copy a mailbox request locally and free its slot under the mailbox mutex.
 * - apply_request(): apply an AudioDSP control transition after releasing the mailbox mutex.
 * - post_result(): construct a MainMessage and enqueue completion or error through CommandQueue.
 * - configure_pcm(): negotiate ALSA format, sample rate, period and buffer parameters.
 * - recover_pcm(): recover an ALSA xrun/suspend error before processing more frames.
 * - write_output_block(): send processed samples to the headphones and report unrecoverable output failure.
 * - apply_output_gain(): ramp gain changes, then call the PCM16 gain/limiter operation.
 * - store_recording_block(): push processed samples into the recording buffer and report an overrun.
 * - publish_visualization(): compute a new FFT and offer its waveform/spectrum to DataQueue without waiting.
 */

// API DOCUMENTATION FOR THIS FILE:
// ALSA PCM: stream setup, capture, output and recovery:
// https://www.alsa-project.org/alsa-doc/alsa-lib/pcm.html
// POSIX threads: creation, joining, mutexes and condition variables:
// https://man7.org/linux/man-pages/man7/pthreads.7.html
// pthread mutex lock, try-lock and unlock:
// https://man7.org/linux/man-pages/man3/pthread_mutex_lock.3p.html
// Linux pthread CPU affinity:
// https://man7.org/linux/man-pages/man3/pthread_setaffinity_np.3.html
// Linux scheduling policies and real-time priorities:
// https://man7.org/linux/man-pages/man7/sched.7.html
// These links document external library/OS APIs; project class methods are
// implemented in the corresponding project headers and source files.


// Include the AudioEngine class declaration and related types
#include "phonostethos/AudioEngine.h"

// Include protocol definitions (error codes, gain helpers, etc.)
#include "phonostethos/protocol.h"

// Provide standard algorithms such as std::min
#include <algorithm>
// Provide fixed-size std::array containers
#include <array>
// Provide errno constants such as -EINVAL, -EPIPE, and -EIO
#include <cerrno>
// Provide math functions
#include <cmath>
// Include exit() and EXIT_FAILURE for an unrecoverable lock error.
#include <cstdlib>
// Provide strerror for converting error numbers into messages
#include <cstring>
// Provide std::cerr for logging errors to standard error
#include <iostream>
// Provide POSIX threads, mutexes, CPU affinity, and scheduling APIs
#include <pthread.h>
// Provide scheduling policies and structures such as SCHED_FIFO
#include <sched.h>
// Include nanosleep() for a short pause while audio is unavailable.
#include <time.h>

// Bring standard library identifiers into the current scope
using namespace std;

// Open the main PhonoStethos application namespace
namespace phono_app {

// Construct AudioEngine with configuration, DSP, atomics, queues, and ring buffers
// Options, DSP processor, filter mode, and gain
// Recording flag and global error code
// Control message queue and telemetry queue
// Mutex protecting shared mode/gain configuration
// Ring buffer for recorded samples
// Ring buffer for playback samples
// Atomic counter for dropped telemetry packets
// Atomic counter for recording buffer overruns
// ==================== OBJECT SETUP ====================

AudioEngine::AudioEngine(
    const Options& options, DspProcessor& dsp, atomic<unsigned>& mode, atomic<unsigned>& gain,
    atomic<bool>& recording, atomic<unsigned>& error_code,
    CommandQueue& messages, DataQueue& telemetry,
    pthread_mutex_t& configuration_mutex,
    CircularBuffer& recording_buffer,
    CircularBuffer& playback_buffer,
    atomic<uint32_t>& dropped_telemetry,
    atomic<uint32_t>& recording_overruns)
    // Store reference to runtime options
    : options_(options),
      // Store reference to atomic filter mode
      mode_(mode),
      // Store reference to atomic gain code
      gain_(gain),
      // Store reference to atomic recording flag
      recording_(recording),
      // Store reference to atomic error code
      error_code_(error_code),
      // Store reference to main control queue
      messages_(messages),
      // Store reference to telemetry queue
      telemetry_(telemetry),
      // Store reference to configuration mutex
      configuration_mutex_(configuration_mutex),
      // Store reference to recording ring buffer
      recording_buffer_(recording_buffer),
      // Store reference to playback ring buffer
      playback_buffer_(playback_buffer),
      // Store reference to dropped telemetry counter
      dropped_telemetry_(dropped_telemetry),
      // Store reference to recording overrun counter
      recording_overruns_(recording_overruns),
      // Store reference to DspProcessor
      dsp_(dsp) {
    // Initialize mutex guarding the single-slot request mailbox
    if (pthread_mutex_init(&request_mutex_, nullptr) != 0) std::exit(EXIT_FAILURE);
    // Initialize mutex guarding capture PCM teardown/reopen
    if (pthread_mutex_init(&capture_mutex_, nullptr) != 0) std::exit(EXIT_FAILURE);
}

// Destroy AudioEngine instance
AudioEngine::~AudioEngine() {
    // Stop worker thread and wait for completion before cleanup
    stop();
    /*
     * pthread_mutex_destroy:
     * Releases resources associated with an initialized, unlocked mutex.
     */
    // Destroy the request mailbox mutex
    pthread_mutex_destroy(&request_mutex_);
    // Destroy the capture PCM mutex
    pthread_mutex_destroy(&capture_mutex_);
}

// ==================== MAIN METHODS - REPORT ORDER ====================

// Open/configure capture and headphones inside the audio worker.
// Open and configure capture and playback PCM devices
bool AudioEngine::initAlsa() {
    // Bring protocol Error enum into local scope
    using phono::protocol::Error;
    /*
     * snd_pcm_open (ALSA):
     * Opens a PCM device by name for either SND_PCM_STREAM_CAPTURE or SND_PCM_STREAM_PLAYBACK.
     * Mode 0 selects default blocking behavior.
     */
    /* API: snd_pcm_open
     * Documentation: https://www.alsa-project.org/alsa-doc/alsa-lib/pcm.html
     * Open a named ALSA PCM stream. Supply a handle address, device name, capture/playback direction and flags. A negative return is an ALSA error.
     */
    // Open capture PCM device
    // Capture stream, blocking mode
    int err = snd_pcm_open(&capture_handle_, options_.capture_pcm.c_str(), SND_PCM_STREAM_CAPTURE, 0);
    // Check if opening capture PCM failed
    if (err < 0) {
        // Print device name
        cerr << "Cannot open capture PCM '" << options_.capture_pcm
                  // Print ALSA error string
                  << "': " << snd_strerror(err) << '\n';
        // Record MicLost error
        error_code_.store(static_cast<unsigned>(Error::MicLost));
        // Notify audio initialization failure
        // Set MicLost error code
        post_result(WorkerResultCode::AUDIO_READY, 0, static_cast<uint8_t>(Error::MicLost));
        // Initialization failed
        return false;
    }
    // Configure hardware and software parameters for capture
    if ((err = configure_pcm(capture_handle_)) < 0) {
        // Log configuration error
        cerr << "Cannot configure capture PCM: " << snd_strerror(err) << '\n';
        /*
         * snd_pcm_close (ALSA):
         * Closes an open PCM handle and frees resources associated with it.
         */
        /* API: snd_pcm_close
         * Documentation: https://www.alsa-project.org/alsa-doc/alsa-lib/pcm.html
         * Release the ALSA stream handle after it is no longer in use.
         */
        // Close capture handle
        snd_pcm_close(capture_handle_);
        // Clear pointer
        capture_handle_ = nullptr;
        // Record MicLost error
        error_code_.store(static_cast<unsigned>(Error::MicLost));
        // Notify audio initialization failure
        // Set MicLost error code
        post_result(WorkerResultCode::AUDIO_READY, 0, static_cast<uint8_t>(Error::MicLost));
        // Initialization failed
        return false;
    }
    // Publish capture handle atomically for stop()
    capture_pcm_.store(capture_handle_);

    // Open playback PCM device
    // Playback stream, blocking mode
    err = snd_pcm_open(&playback_handle_, options_.playback_pcm.c_str(), SND_PCM_STREAM_PLAYBACK, 0);
    // Fail if open or configure fails
    if (err < 0 || (err = configure_pcm(playback_handle_)) < 0) {
        // Log playback error prefix
        cerr << "Cannot open/configure playback PCM '"
                  // Print device name and ALSA error
                  << options_.playback_pcm << "': " << snd_strerror(err)
                  // End line
                  << '\n';
        // Close playback handle if opened
        if (playback_handle_ != nullptr) snd_pcm_close(playback_handle_);
        // Clear playback pointer
        playback_handle_ = nullptr;
        // Clear atomic capture pointer before closing
        capture_pcm_.store(nullptr);
        // Close capture handle since audio setup is incomplete
        snd_pcm_close(capture_handle_);
        // Clear capture pointer
        capture_handle_ = nullptr;
        // Record OutputError
        error_code_.store(static_cast<unsigned>(Error::OutputError));
        // Notify audio initialization failure
        // Set OutputError code
        post_result(WorkerResultCode::AUDIO_READY, 0, static_cast<uint8_t>(Error::OutputError));
        // Initialization failed
        return false;
    }
    // Both capture and playback devices are ready
    return true;
}

// Read interleaved PCM frames from capture
 /*
     * snd_pcm_readi (ALSA):
     * Reads `frames` interleaved samples from the capture PCM device into `buffer`.
     * Returns the number of frames read, or a negative ALSA error code.
     */
    /* API: snd_pcm_readi
     * Documentation: https://www.alsa-project.org/alsa-doc/alsa-lib/pcm.html
     * Read interleaved PCM frames into the supplied buffer. Mono has one sample per frame. The returned frame count may be short or negative on error.
     */
    // Read frames and cast count to int
// Write interleaved PCM frames to playback
int AudioEngine::readFrames(int16_t* buffer, int frames) {
    return static_cast<int>(snd_pcm_readi(capture_handle_, buffer, frames));
}

int AudioEngine::writeFrames(const int16_t* buffer, int frames) {
    /*
     * snd_pcm_writei (ALSA):
     * Writes `frames` interleaved samples from `buffer` to the playback PCM device.
     * Returns the number of frames written, or a negative ALSA error code.
     */
    /* API: snd_pcm_writei
     * Documentation: https://www.alsa-project.org/alsa-doc/alsa-lib/pcm.html
     * Write interleaved PCM frames to the output. Advance by the actual returned count. A negative result requires error handling or recovery.
     */
    // Write frames and cast count to int
    return static_cast<int>(snd_pcm_writei(playback_handle_, buffer, frames));
}

// Drop buffered capture frames and stop capture stream
bool AudioEngine::suspendCapture() {
    // Return true if dropped cleanly
    return capture_handle_ != nullptr && snd_pcm_drop(capture_handle_) >= 0;
}

// Reopening capture also recovers a device that was suspended or reconnected.
// Close and reopen capture PCM device
bool AudioEngine::resumeCapture() {
    // Serialize against stop() accessing capture_pcm_
    if (pthread_mutex_lock(&capture_mutex_) != 0) std::exit(EXIT_FAILURE);
    // Clear atomic handle while reopening
    capture_pcm_.store(nullptr);
    // Close existing capture handle if open
    if (capture_handle_ != nullptr) {
        // Close old capture PCM handle
        const int closed = snd_pcm_close(capture_handle_);
        // Reset pointer
        capture_handle_ = nullptr;
        // Test the condition closed < 0.
        if (closed < 0) {
            pthread_mutex_unlock(&capture_mutex_);
            return false;
        }
    }
    // Reopen capture PCM device
    // Capture stream, blocking mode
    int result = snd_pcm_open(&capture_handle_, options_.capture_pcm.c_str(), SND_PCM_STREAM_CAPTURE, 0);
    // Reapply hw/sw PCM configuration
    if (result >= 0) result = configure_pcm(capture_handle_);
    // Clean up handle if configuration failed
    if (result < 0 && capture_handle_ != nullptr) {
        // Close partially opened handle
        snd_pcm_close(capture_handle_);
        // Reset pointer
        capture_handle_ = nullptr;
    }
    // Store new handle (or nullptr on failure)
    capture_pcm_.store(capture_handle_);
    pthread_mutex_unlock(&capture_mutex_);
    // Return true if reopen and configuration succeeded
    return result >= 0;
}

// Read whether ALSA initialization completed successfully.
bool AudioEngine::ready() const { return ready_.load(); }

// Spawn the audio worker thread
bool AudioEngine::start() {
    // Test the condition worker_started_.
    if (worker_started_) {
        // Avoid creating a second thread if already started
        return true;
    }
    /*
     * pthread_create:
     * Starts a new thread in the current process executing threadEntry with `this` as argument.
     * Returns 0 on success or a non-zero error number on failure.
     */
    /* API: pthread_create
     * Documentation: https://man7.org/linux/man-pages/man7/pthreads.7.html
     * Start a POSIX worker. Pass its pthread_t address, attributes (NULL for defaults), entry callback and context pointer. Returns 0 or an error number.
     */
    // Create worker thread
    const int result = pthread_create(&worker_, nullptr, &AudioEngine::threadEntry, this);
    // Check if thread creation failed
    if (result != 0) {
        // Report error to stderr
        cerr << "Cannot start AudioEngine: " << strerror(result) << '\n';
        // Indicate startup failure
        return false;
    }
    // Mark worker thread as running
    worker_started_ = true;
    // Indicate startup success
    return true;
}

// Request worker shutdown and join the thread
void AudioEngine::stop() {
    // Signal worker loops to stop
    stop_requested_.store(true);
    // Limit lock lifetime to the capture PCM drop check
    {
        // Lock capture_mutex_ while reading capture_pcm_
        if (pthread_mutex_lock(&capture_mutex_) != 0) std::exit(EXIT_FAILURE);
        // Read the shared atomic value into this local snapshot.
        snd_pcm_t* capture = capture_pcm_.load();
        // Check if capture PCM handle is active
        if (capture != nullptr) {
            /*
             * snd_pcm_drop (ALSA):
             * Immediately stops the PCM stream and discards buffered frames without waiting for drain,
             * unblocking any active read/write call on the device.
             */
            /* API: snd_pcm_drop
             * Documentation: https://www.alsa-project.org/alsa-doc/alsa-lib/pcm.html
             * Stop this ALSA stream immediately and discard queued frames. This also helps unblock capture during maintenance shutdown.
             */
            // Drop capture PCM to unblock any pending read
            (void)snd_pcm_drop(capture);
        }
        pthread_mutex_unlock(&capture_mutex_);
    }
    // Join only if the thread was started
    if (worker_started_) {
        /*
         * pthread_join:
         * Blocks the calling thread until the target thread (`worker_`) terminates.
         */
        /* API: pthread_join
         * Documentation: https://man7.org/linux/man-pages/man7/pthreads.7.html
         * Wait for this worker to return before releasing the objects it uses. Pass the pthread handle and NULL when its return value is unused.
         */
        // Wait for audio worker thread to exit
        pthread_join(worker_, nullptr);
        // Reset started flag
        worker_started_ = false;
    }
}

// A mailbox holds one unprocessed control request; Main never changes ALSA directly.
// CONTROL: Main deposits one request here; run() takes it before the next block.
// Queue a single control request for the audio thread
bool AudioEngine::request(Request request) {
    // MAILBOX SEND (called by Main): hold the mutex while checking the slot
    // AND copying the request, so AudioDSP cannot take a half-written record.
    // Protect the request and its occupied flag.
    if (pthread_mutex_lock(&request_mutex_) != 0) std::exit(EXIT_FAILURE);
    // Test the condition stop_requested_.load() || has_request_.
    if (stop_requested_.load() || has_request_) {
        pthread_mutex_unlock(&request_mutex_);
        return false;
    }
    // Copy the complete control record into the shared slot.
    request_ = request;
    // Occupied until AudioDSP takes it in run().
    has_request_ = true;
    pthread_mutex_unlock(&request_mutex_);
    // Request accepted
    return true;
}

// ==================== THREAD FLOW ====================

// FLOWCHART: th_AudioDSP parts 1-3, read in processing order.
// Main processing loop for the audio worker thread
void AudioEngine::run() {
    // Bring protocol Error enum into local scope
    using phono::protocol::Error;
    // Set CPU affinity and scheduling policy
    set_audio_thread_policy();
    // Test the condition !initAlsa().
    if (!initAlsa()) {
        // Exit thread if ALSA initialization fails
        return;
    }
    // Mark audio engine as ready
    ready_.store(true);
    // Clear initial error state
    error_code_.store(0);
    // Inform SystemController that audio is ready
    post_result(WorkerResultCode::AUDIO_READY, 0);

    // Input PCM frame buffer for one period
    array<int16_t, kPeriodFrames> input{};
    // Output PCM frame buffer for one period
    array<int16_t, kPeriodFrames> output{};
    // Float conversion buffer for input samples
    array<float, kPeriodFrames> floating_input{};
    // Bandpass-filtered float sample buffer
    array<float, kPeriodFrames> filtered{};
    // Current smoothed gain multiplier
    float applied_gain = phono::protocol::gain_multiplier(gain_.load());
    // Whether capture is currently suspended
    bool capture_suspended = false;
    // Whether playing from file instead of live capture
    bool playback_active = false;
    // Tracks whether PLAYBACK_FINISHED was already posted
    bool playback_completion_sent = false;
    // Operation ID of the active playback session
    uint32_t playback_operation = 0;
    // Run until stop requested or global shutdown
    while (!stop_requested_.load() && running.load()) {
        // Local copy of the control record for this loop pass.
        Request request{};
        // Read/free the shared mailbox slot.
        bool has_request = take_request(request);
        // Process request if one was present
        if (has_request) {
            // Mark capture suspended
            if (request.kind == RequestKind::SUSPEND_CAPTURE) {
                // Set suspended state
                capture_suspended = true;
            // Mark capture active
            } else if (request.kind == RequestKind::RESUME_CAPTURE) {
                // Clear suspended state
                capture_suspended = false;
            // Track playback operation ID
            } else if (request.kind == RequestKind::START_PLAYBACK) {
                // Store operation ID
                playback_operation = request.operation_id;
                // Reset completion notification flag
                playback_completion_sent = false;
            }
            // Execute state transition
            apply_request(request, playback_active);
        }

        // Number of valid frames produced in this iteration
        snd_pcm_sframes_t count = 0;
        // Snapshot current gain code
        unsigned gain_code = gain_.load();
        // Playback path reading from playback_buffer_
        if (playback_active) {
            // BUFFER RECEIVE: FileIO produced these WAV samples in playback_buffer_.
            // Pop samples from playback ring buffer
            // Wait up to 10 ms for data
            const auto samples = playback_buffer_.pop(output.data(), output.size(), chrono::milliseconds(10));
            // Convert sample count to PCM frames
            count = static_cast<snd_pcm_sframes_t>(samples);
            // Handle empty pop / timeout
            if (samples == 0) {
                // Normal end of stream
                if (playback_buffer_.stopped() && playback_buffer_.isEmpty()) {
                    // Post completion only once
                    if (!playback_completion_sent) {
                        /*
                         * snd_pcm_drain (ALSA):
                         * Blocks until all pending playback frames in the hardware buffer have finished playing.
                         */
                        /* API: snd_pcm_drain
                         * Documentation: https://www.alsa-project.org/alsa-doc/alsa-lib/pcm.html
                         * Wait for queued playback frames to finish. Used at normal playback EOF so the last samples can be heard.
                         */
                        // Initialize output result to snd_pcm_drain(playback_handle_).
                        int output_result = snd_pcm_drain(playback_handle_);
                        // Test the condition output_result >= 0.
                        if (output_result >= 0) {
                            /* API: snd_pcm_prepare
                             * Documentation: https://www.alsa-project.org/alsa-doc/alsa-lib/pcm.html
                             * drain() finishes the WAV and leaves the output in SETUP.
                             * Prepare it again before live audio writes its next block.
                             * Otherwise snd_pcm_writei returns -EBADFD after normal EOF.
                             */
                            // Set output result to snd_pcm_prepare(playback_handle_).
                            output_result = snd_pcm_prepare(playback_handle_);
                        }
                        // Check both drain and preparation
                        if (output_result < 0) {
                            // Record OutputError
                            // OutputError enum value
                            error_code_.store(static_cast<unsigned>(Error::OutputError));
                            // Post PLAYBACK_FINISHED with error
                            // Playback operation ID
                            // OutputError code
                            post_result(WorkerResultCode::PLAYBACK_FINISHED,
                                        playback_operation,
                                        static_cast<uint8_t>(Error::OutputError));
                        // Drain succeeded
                        } else {
                            // Post normal PLAYBACK_FINISHED
                            // Playback operation ID
                            post_result(WorkerResultCode::PLAYBACK_FINISHED, playback_operation);
                        }
                        // Mark completion sent
                        playback_completion_sent = true;
                        // Exit playback mode
                        playback_active = false;
                    }
                    // Proceed to next loop iteration
                    continue;
                }
                // Fill silence if buffer is not cleanly finished
                output.fill(0);
                // Output one full period of silence
                count = static_cast<snd_pcm_sframes_t>(output.size());
                // Post completion with ReadError if not yet sent
                if (!playback_completion_sent) {
                    // Post PLAYBACK_FINISHED
                    // Playback operation ID
                    // Indicate read/buffer error
                    post_result(WorkerResultCode::PLAYBACK_FINISHED,
                                playback_operation,
                                static_cast<uint8_t>(Error::ReadError));
                    // Mark completion sent
                    playback_completion_sent = true;
                    // Exit playback mode
                    playback_active = false;
                }
            }
            // Copy playback samples into float buffer
            for (size_t i = 0; i < static_cast<size_t>(count); ++i) {
                // Convert int16_t to float
                filtered[i] = static_cast<float>(output[i]);
            }
        // Live capture path when capture is active
        } else if (!capture_suspended) {
            // Accumulate a full period of frames
            // Stop early if requested or suspended
            while (count < static_cast<snd_pcm_sframes_t>(input.size()) &&
                   !stop_requested_.load() && !capture_suspended) {
                // Read into remaining space of input
                // Request remaining frame count
                const auto received = readFrames(input.data() + count,
                    static_cast<int>(input.size() - count));
                // Handle capture error
                if (received < 0) {
                    // Try recovering capture PCM
                    if (!recover_pcm(capture_handle_, received)) {
                        // Mark microphone as lost
                        error_code_.store(static_cast<unsigned>(Error::MicLost));
                        // Notify fatal audio error
                        // MicLost error code
                        post_result(WorkerResultCode::AUDIO_READY, 0, static_cast<uint8_t>(Error::MicLost));
                        // Request thread termination
                        stop_requested_.store(true);
                        // Break out of capture read loop
                        break;
                    }
                // Frames read successfully
                } else {
                    // Advance frame counter
                    count += received;
                }
            }
            // Exit main loop if stop requested
            if (stop_requested_.load()) break;
            // Skip processing if suspended or no frames
            if (capture_suspended || count == 0) continue;

            // Local copy of active filter mode
            unsigned mode;
            // Synchronized read of shared mode and gain
            {
                // Lock configuration_mutex_
                if (pthread_mutex_lock(&configuration_mutex_) != 0) std::exit(EXIT_FAILURE);
                // Load filter mode
                mode = mode_.load();
                // Load gain code
                gain_code = gain_.load();
                pthread_mutex_unlock(&configuration_mutex_);
            // Unlock configuration_mutex_
            }
            // Convert captured PCM samples to float
            for (size_t i = 0; i < static_cast<size_t>(count); ++i) {
                // Store float sample
                floating_input[i] = static_cast<float>(input[i]);
            }
            // Apply mode-specific bandpass filter
            // Pass sample count and mode
            dsp_.applyBandpass(floating_input.data(), filtered.data(),
                              static_cast<int>(count), static_cast<FilterMode>(mode));
        // Capture is suspended and playback is inactive
        } else {
            // Pause for 1 ms when no audio block is ready.
            const timespec pause{0, 1'000'000};
            nanosleep(&pause, nullptr);
            // Continue to next loop iteration
            continue;
        }

        // The same named steps are used by the AudioDSP flowchart.
        // Ramp gain changes, then call the PCM16 gain/limiter operation.
        apply_output_gain(filtered.data(), output.data(), count, gain_code, applied_gain);
        // Send processed samples to the headphones and report unrecoverable output failure.
        write_output_block(output.data(), count);
        // Test the condition !playback_active && !capture_suspended && recording_.load().
        if (!playback_active && !capture_suspended && recording_.load()) {
            // Push processed samples into the recording buffer and report an overrun.
            store_recording_block(output.data(), count);
        }
        // Compute a new FFT and offer its waveform/spectrum to DataQueue without waiting.
        publish_visualization(output.data(), count);
    }

    // Mark audio engine as no longer ready
    ready_.store(false);
    // Ensure recording flag is false on exit
    recording_.store(false);
    // Stop playback buffer production
    playback_buffer_.stop_producing();
    // Lock capture_mutex_ while closing capture PCM
    {
        // Acquire capture_mutex_
        if (pthread_mutex_lock(&capture_mutex_) != 0) std::exit(EXIT_FAILURE);
        // Clear atomic capture pointer
        capture_pcm_.store(nullptr);
        // Close capture PCM if open
        if (capture_handle_ != nullptr) snd_pcm_close(capture_handle_);
        pthread_mutex_unlock(&capture_mutex_);
    }
    // Close playback PCM if open
    if (playback_handle_ != nullptr) {
        // Drain remaining playback frames before closing
        (void)snd_pcm_drain(playback_handle_);
        // Close playback PCM handle
        snd_pcm_close(playback_handle_);
        // Clear local/reference playback pointer
        playback_handle_ = nullptr;
    }
    // Clear local/reference capture pointer
    capture_handle_ = nullptr;
}





// ==================== PRIVATE HELPERS ====================

// pthread callback: context is the AudioEngine whose start() created this worker.
// Static entry point passed to pthread_create
void* AudioEngine::threadEntry(void* context) {
    // Cast context back to AudioEngine* and run the worker loop
    static_cast<AudioEngine*>(context)->run();
    // Return null pointer upon thread exit
    return nullptr;
}

// Pin audio thread to CPU 1 and configure real-time FIFO scheduling
void AudioEngine::set_audio_thread_policy() {
    // CPU affinity bitmask
    cpu_set_t cpus;
    /*
     * CPU_ZERO & CPU_SET (POSIX/glibc):
     * Clears a `cpu_set_t` bitmask and sets bit 1 so the thread can run only on CPU core 1.
     */
    // Clear CPU mask
    CPU_ZERO(&cpus);
    // Add CPU core 1 to the mask
    CPU_SET(1, &cpus);
    /*
     * pthread_setaffinity_np (POSIX/glibc):
     * Restricts the specified thread to execute only on the CPUs set in `cpus`.
     */
    // Apply CPU affinity to current thread
    const int affinity_result =
        /* API: pthread_setaffinity_np
         * Documentation: https://man7.org/linux/man-pages/man3/pthread_setaffinity_np.3.html
         * Ask Linux to run this pthread on the CPUs in cpu_set_t. pthread_self identifies the current worker. Check the returned error number.
         */
        /* API: pthread_self
         * Documentation: https://man7.org/linux/man-pages/man7/pthreads.7.html
         * Return the calling pthread handle, used when setting this worker's affinity or scheduling policy.
         */
        // Set affinity for self
        pthread_setaffinity_np(pthread_self(), sizeof(cpus), &cpus);
    // Check if setting CPU affinity failed
    if (affinity_result != 0) {
        // Log warning to stderr
        cerr << "Audio thread CPU affinity not set: "
                  // Print error description
                  << strerror(affinity_result) << '\n';
    }
    // Zero-initialized scheduling parameter structure
    sched_param priority{};
    // Set real-time priority level to 80
    priority.sched_priority = 80;
    /*
     * pthread_setschedparam (POSIX):
     * Sets the scheduling policy (SCHED_FIFO) and priority parameters for the given thread.
     */
    // Attempt to enable SCHED_FIFO real-time scheduling
    const int scheduling_result =
        /* API: pthread_setschedparam
         * Documentation: https://man7.org/linux/man-pages/man7/pthreads.7.html
         * Request the scheduling policy and sched_priority stored in sched_param. FIFO 80 is AudioDSP and FIFO 50 is FileIO. SCHED_OTHER requires priority 0.
         */
        // Apply policy and priority
        pthread_setschedparam(pthread_self(), SCHED_FIFO, &priority);
    // May fail if process lacks CAP_SYS_NICE or rlimit permissions
    if (scheduling_result != 0) {
        // Log notice to stderr
        cerr << "Audio thread SCHED_FIFO unavailable: "
                  // Print error description
                  << strerror(scheduling_result) << '\n';
    }
}

// MAILBOX RECEIVE: AudioDSP takes one record before processing the next block.
// Copy a mailbox request locally and free its slot under the mailbox mutex.
bool AudioEngine::take_request(Request& request) {
    // Lock the same mutex used by Main's request().
    if (pthread_mutex_lock(&request_mutex_) != 0) std::exit(EXIT_FAILURE);
    // Copy the shared slot into the caller's local record.
    request = request_;
    // Remember whether that record was a pending request.
    bool available = has_request_;
    // Free the shared slot for Main's next request.
    has_request_ = false;
    pthread_mutex_unlock(&request_mutex_);
    // Unlock automatically; only process a true result.
    return available;
}

// Only AudioDSP executes these ALSA transitions, at an audio-block boundary.
// Apply a control request inside the audio worker
// Reference to local playback state flag
bool AudioEngine::apply_request(Request request, bool& playback_active) {
    // Bring protocol Error enum into local scope
    using phono::protocol::Error;
    // Execute the LOCAL mailbox copy; its mutex is already unlocked.
    switch (request.kind) {
        // Handle the RequestKind::SUSPEND_CAPTURE choice in this switch.
        case RequestKind::SUSPEND_CAPTURE: {
            // Map suspend failure to -EIO
            const int result = suspendCapture() ? 0 : -EIO;
            // Check if suspending failed
            if (result < 0) {
                // Record MicLost error
                error_code_.store(static_cast<unsigned>(Error::MicLost));
                // Post CAPTURE_SUSPENDED result
                // Include operation_id
                // Include MicLost error code
                post_result(WorkerResultCode::CAPTURE_SUSPENDED,
                            request.operation_id,
                            static_cast<uint8_t>(Error::MicLost));
                // Indicate failure
                return false;
            }
            // Clear DSP history and filter state
            dsp_.reset();
            // Notify successful capture suspension
            // Include operation_id
            post_result(WorkerResultCode::CAPTURE_SUSPENDED, request.operation_id);
            // Indicate success
            return true;
        }
        // Handle the RequestKind::RESUME_CAPTURE choice in this switch.
        case RequestKind::RESUME_CAPTURE: {
            // Reopen/configure capture; map failure to -EIO
            const int result = resumeCapture() ? 0 : -EIO;
            // Check if reopening capture failed
            if (result < 0) {
                // Log error prefix
                cerr << "Cannot reopen capture PCM '"
                     // Log PCM name and ALSA error
                     << options_.capture_pcm << "': " << snd_strerror(result)
                     // End line
                     << '\n';
                // Record MicLost error
                error_code_.store(static_cast<unsigned>(Error::MicLost));
                // Post CAPTURE_RESUMED result
                // Include operation_id
                // Include MicLost error code
                post_result(WorkerResultCode::CAPTURE_RESUMED,
                            request.operation_id,
                            static_cast<uint8_t>(Error::MicLost));
                // Indicate failure
                return false;
            }
            // Reset DSP state after resuming capture
            dsp_.reset();
            // Notify successful capture resume
            // Include operation_id
            post_result(WorkerResultCode::CAPTURE_RESUMED, request.operation_id);
            // Indicate success
            return true;
        }
        // Handle the RequestKind::START_PLAYBACK choice in this switch.
        case RequestKind::START_PLAYBACK:
            // Enable playback mode flag
            playback_active = true;
            // Reset DSP state before playing audio
            dsp_.reset();
            // Notify that playback started
            // Include operation_id
            post_result(WorkerResultCode::PLAYBACK_STARTED, request.operation_id);
            // Indicate success
            return true;
        // Handle the RequestKind::STOP_PLAYBACK choice in this switch.
        case RequestKind::STOP_PLAYBACK:
            // Disable playback mode flag
            playback_active = false;
            // Reset DSP state when leaving playback
            dsp_.reset();
            // Notify that playback stopped
            // Include operation_id
            post_result(WorkerResultCode::PLAYBACK_STOPPED, request.operation_id);
            // Indicate success
            return true;
    }
    // Fallback return for unhandled request kinds
    return false;
}

// Enqueue a worker result/error to Main
// Error code (0 means no error)
void AudioEngine::post_result(WorkerResultCode code, uint32_t operation_id, uint8_t error) {
    // Message structure consumed by SystemController
    MainMessage message;
    // Set message.kind to MessageKind::WORKER_RESULT.
    message.kind = MessageKind::WORKER_RESULT;
    // Test the condition error != 0.
    if (error != 0) {
        // Set message.kind to MessageKind::WORKER_ERROR.
        message.kind = MessageKind::WORKER_ERROR;
    }
    // Set matching operation identifier
    message.operation_id = operation_id;
    // Set worker result code
    message.result_code = code;
    // Set error code
    message.error_code = error;
    // QUEUE SEND: messages_ is Main's command_queue_ shared by reference.
    // Result travels AudioDSP -> CommandQueue; Main runs handleWorkerResult().
    // Queue signals Main; this does not run Main here.
    messages_.enqueue(move(message));
}

// Configure ALSA hardware and software parameters for a PCM stream
int AudioEngine::configure_pcm(snd_pcm_t* pcm) {
    // Pointer to ALSA hardware parameter container
    snd_pcm_hw_params_t* params;
    /*
     * snd_pcm_hw_params_alloca & snd_pcm_hw_params_any (ALSA):
     * Allocates a hardware parameter structure on the stack and fills it with the full
     * configuration space supported by the PCM device.
     */
    // Allocate hw_params on stack
    snd_pcm_hw_params_alloca(&params);
    // Populate full hardware parameter space
    int err = snd_pcm_hw_params_any(pcm, params);
    // Test the condition err < 0.
    if (err < 0) {
        // Return negative ALSA error code on failure
        return err;
    }
    /*
     * snd_pcm_hw_params_set_access / set_format / set_channels (ALSA):
     * Constrains the PCM stream to interleaved read/write access, signed 16-bit little-endian
     * samples (SND_PCM_FORMAT_S16_LE), and mono audio (1 channel).
     */
    // Set interleaved access mode
    // Check for error
    // Set 16-bit signed little-endian sample format
    // Check for error
    // Set single mono channel
    if ((err = snd_pcm_hw_params_set_access(pcm, params, SND_PCM_ACCESS_RW_INTERLEAVED)) < 0 ||
        (err = snd_pcm_hw_params_set_format(pcm, params, SND_PCM_FORMAT_S16_LE)) < 0 ||
        (err = snd_pcm_hw_params_set_channels(pcm, params, 1)) < 0) {
        // Return failure code
        return err;
    }
    // Desired sample rate in Hz
    unsigned rate = kSampleRate;
    /*
     * snd_pcm_hw_params_set_rate_near (ALSA):
     * Sets the sample rate closest to `rate` and updates `rate` with the actual rate chosen.
     */
    // Negotiate sample rate
    // Check for error
    if ((err = snd_pcm_hw_params_set_rate_near(pcm, params, &rate, nullptr)) < 0) {
        // Return failure code
        return err;
    }
    // Test the condition rate != kSampleRate.
    if (rate != kSampleRate) {
        // Reject if exact sample rate could not be matched
        return -EINVAL;
    }
    // Desired period size in frames
    snd_pcm_uframes_t period = kPeriodFrames;
    /*
     * snd_pcm_hw_params_set_period_size_near & set_buffer_size_near (ALSA):
     * Negotiates the period size (interrupt/transfer granularity) and total ring buffer size
     * (set here to 4 periods).
     */
    // Negotiate period size near kPeriodFrames
    // Check for error
    if ((err = snd_pcm_hw_params_set_period_size_near(pcm, params, &period, nullptr)) < 0) {
        // Return failure code
        return err;
    }
    // Total hardware buffer size in frames
    snd_pcm_uframes_t buffer = period * 4;
    // Negotiate buffer size near 4 periods
    // Check for error
    if ((err = snd_pcm_hw_params_set_buffer_size_near(pcm, params, &buffer)) < 0) {
        // Return failure code
        return err;
    }
    /*
     * snd_pcm_hw_params (ALSA):
     * Commits the selected hardware parameters to the PCM device and prepares the hardware.
     */
    /* API: snd_pcm_hw_params
     * Documentation: https://www.alsa-project.org/alsa-doc/alsa-lib/pcm.html
     * Apply the requested ALSA hardware format and buffering. set_* calls fill the parameter structure first. near calls may negotiate a supported value.
     */
    // Test the condition (err = snd_pcm_hw_params(pcm, params)) < 0.
    if ((err = snd_pcm_hw_params(pcm, params)) < 0) {
        // Apply hardware parameters
        return err;
    }
    // Pointer to ALSA software parameter container
    snd_pcm_sw_params_t* software;
    /*
     * snd_pcm_sw_params_alloca / current / set_avail_min / set_stop_threshold /
     * set_start_threshold / snd_pcm_sw_params (ALSA):
     * Configures software ring-buffer thresholds: minimum available frames before waking I/O,
     * automatic stop threshold on xrun, and playback start threshold.
     */
    // Allocate sw_params on stack
    snd_pcm_sw_params_alloca(&software);
    // Read current software params
    // Wake when at least 1 period is ready
    // Stop automatically at buffer boundary on xrun
    // Pass buffer size
    if ((err = snd_pcm_sw_params_current(pcm, software)) < 0 ||
        (err = snd_pcm_sw_params_set_avail_min(pcm, software, period)) < 0 ||
        (err = snd_pcm_sw_params_set_stop_threshold(pcm, software, buffer)) < 0) {
        // Return failure code
        return err;
    }
    // Apply start threshold only to playback streams
    // Delay playback start until 1 period is buffered
    // Pass period size
    if (snd_pcm_stream(pcm) == SND_PCM_STREAM_PLAYBACK &&
        (err = snd_pcm_sw_params_set_start_threshold(pcm, software, period)) < 0) {
        // Return failure code
        return err;
    }
    /* API: snd_pcm_sw_params
     * Documentation: https://www.alsa-project.org/alsa-doc/alsa-lib/pcm.html
     * Apply ALSA software thresholds that control when a stream starts and when enough frames are available.
     */
    // Test the condition (err = snd_pcm_sw_params(pcm, software)) < 0.
    if ((err = snd_pcm_sw_params(pcm, software)) < 0) {
        // Commit software parameters
        return err;
    }
    /*
     * snd_pcm_prepare (ALSA):
     * Moves the PCM stream from SETUP/XRUN/DROPPED into PREPARED state so I/O can begin.
     */
    /* API: snd_pcm_prepare
     * Documentation: https://www.alsa-project.org/alsa-doc/alsa-lib/pcm.html
     * Prepare an ALSA stream for transfers after configuration or recovery.
     */
    // Prepare PCM device for operation
    return snd_pcm_prepare(pcm);
}

// Attempt recovery from ALSA I/O errors
bool AudioEngine::recover_pcm(snd_pcm_t* pcm, snd_pcm_sframes_t error) {
    // Handle buffer overrun/underrun (-EPIPE) or suspend (-ESTRPIPE)
    if (error == -EPIPE || error == -ESTRPIPE) {
        /*
         * snd_pcm_recover (ALSA):
         * Recovers a PCM stream from specific recoverable error states such as -EPIPE (xrun)
         * or -ESTRPIPE (suspended). Passing 1 silences internal ALSA error messages.
         */
        /* API: snd_pcm_recover
         * Documentation: https://www.alsa-project.org/alsa-doc/alsa-lib/pcm.html
         * Ask ALSA to recover an xrun or suspended stream. Supply the stream and original negative error. Check the recovery result before continuing.
         */
        // Recover stream state
        const int result = snd_pcm_recover(pcm, static_cast<int>(error), 1);
        // Check if recovery failed
        if (result < 0) {
            /*
             * snd_strerror (ALSA):
             * Translates a negative ALSA error code into a human-readable string.
             */
            // Log recovery failure
            cerr << "ALSA recovery: " << snd_strerror(result) << '\n';
            // Recovery failed
            return false;
        }
        // Recovery succeeded
        return true;
    }
    // Log non-recovered ALSA error
    cerr << "ALSA PCM: " << snd_strerror(static_cast<int>(error)) << '\n';
    // Indicate unhandled/unrecovered error
    return false;
}

// FLOWCHART: writeFrames to headphones. ALSA may accept only part of a block.
// Send processed samples to the headphones and report unrecoverable output failure.
void AudioEngine::write_output_block(const int16_t* output, snd_pcm_sframes_t count) {
    // Bring this named type or value into the current scope.
    using phono::protocol::Error;
    // Frames written so far to playback PCM
    snd_pcm_sframes_t written = 0;
    // Loop until all frames are written
    while (written < count && !stop_requested_.load()) {
        // Write starting at offset `written`
        // Remaining frames to write
        const auto result = writeFrames(output + written, static_cast<int>(count - written));
        // Handle playback write error
        if (result < 0) {
            // Attempt PCM recovery
            if (!recover_pcm(playback_handle_, result)) {
                // Record OutputError
                error_code_.store(static_cast<unsigned>(Error::OutputError));
                // Notify audio output failure
                // OutputError code
                post_result(WorkerResultCode::AUDIO_READY, 0, static_cast<uint8_t>(Error::OutputError));
                // Abort writing current block
                break;
            }
        // Frames written successfully
        } else {
            // Advance written frame count
            written += result;
        }
    }
}

// FLOWCHART: gain + limiter. Both microphone and WAV playback use this step.
// applied_gain is kept between blocks so slider changes do not jump abruptly.
// Declare count for this operation.
// Declare applied gain for this operation.
void AudioEngine::apply_output_gain(float* filtered, int16_t* output,
                                    snd_pcm_sframes_t count, unsigned gain_code,
                                    float& applied_gain) {
    // Blend changes over 20 ms so moving the slider cannot jump the waveform.
    // Convert gain code to float scale
    const float target_gain = phono::protocol::gain_multiplier(gain_code);
    // Number of frames in a 20 ms ramp (1/50 s)
    constexpr auto ramp_frames = kSampleRate / 50;
    // Clamp ramp length to current block
    const auto ramp_count = min<snd_pcm_sframes_t>(count, ramp_frames);
    // Ramp gain if gain changed
    if (ramp_count > 0 && applied_gain != target_gain) {
        // Save starting gain for interpolation
        const float start_gain = applied_gain;
        // Interpolate gain across ramp samples
        for (snd_pcm_sframes_t i = 0; i < ramp_count; ++i) {
            // Normalized ramp progress
            const float progress = static_cast<float>(i + 1) / ramp_frames;
            // Scale sample by interpolated gain
            filtered[i] *= start_gain + (target_gain - start_gain) * progress;
        }
        // Advance applied_gain by fraction ramped
        applied_gain = start_gain + (target_gain - start_gain) *
            // Fraction of full ramp completed
            (static_cast<float>(ramp_count) / ramp_frames);
        // Snap to target_gain when ramp finishes
        if (ramp_count == ramp_frames) applied_gain = target_gain;
        // Limit ramped portion using gain = 1.0
        // First ramp_count samples
        dsp_.applyGainWithLimiter(filtered, output, static_cast<int>(ramp_count), 1.0F);
        // Apply target_gain and limit remainder
        // Offset output pointer by ramp_count
        // Remaining frames
        dsp_.applyGainWithLimiter(filtered + ramp_count,
                                  output + ramp_count,
                                  static_cast<int>(count - ramp_count), target_gain);
    // Gain is already at target_gain
    } else {
        // Apply target_gain and clamp to int16_t
        // Entire frame block
        dsp_.applyGainWithLimiter(filtered, output, static_cast<int>(count), target_gain);
    }
}

// FLOWCHART: push recording samples; reject a full buffer without overwriting audio.
// Push processed samples into the recording buffer and report an overrun.
void AudioEngine::store_recording_block(const int16_t* output, snd_pcm_sframes_t count) {
    // Bring this named type or value into the current scope.
    using phono::protocol::Error;
    // BUFFER SEND: recording_buffer_ is the shared AudioDSP -> FileIO sample path.
    // push copies samples under the buffer mutex and signals its data condition.
    // FileIO later pops them; this call does not write the WAV itself.
    // Check if push failed
    // Failure while not stopped indicates buffer overrun
    if (!recording_buffer_.push(output, static_cast<size_t>(count)) && !recording_buffer_.stopped()) {
        // Stop recording flag
        recording_.store(false);
        // Signal consumer that no more samples will arrive
        recording_buffer_.stop_producing();
        // Increment overrun counter atomically
        recording_overruns_.fetch_add(1);
        // Record RecordOverrun error
        error_code_.store(static_cast<unsigned>(Error::RecordOverrun));
        // Notify that recording closed due to overrun
        // RecordOverrun error code
        post_result(WorkerResultCode::RECORD_CLOSED, 0, static_cast<uint8_t>(Error::RecordOverrun));
    }
}

// FLOWCHART: FFT -> DataQueue. This step must not wait for the GUI.
// Compute a new FFT and offer its waveform/spectrum to DataQueue without waiting.
void AudioEngine::publish_visualization(const int16_t* output, snd_pcm_sframes_t count) {
    // Complete this expression or declaration.
    array<float, kFftBins> magnitudes{};
    // Headphone output and recording come first. FFT is visualization work.
    // Update FFT window and compute bins
    dsp_.computeFFT(output, magnitudes.data(), static_cast<int>(count));
    // Check if a new FFT frame is ready
    if (dsp_.fftReady()) {
        // DataPacket packet for network thread
        DataPacket telemetry;
        // Copy prepared waveform samples
        telemetry.waveform = dsp_.waveform();
        // Copy computed FFT magnitudes
        telemetry.fft_magnitudes = magnitudes;
        // QUEUE SEND: telemetry_ is SystemController::data_queue_. Network takes
        // the latest snapshot; if busy/disconnected, this visualization is skipped.
        // Count a skipped snapshot.
        if (!telemetry_.enqueue(telemetry)) dropped_telemetry_.fetch_add(1);
    }
}


// Atomically check whether ALSA initialization completed

// namespace phono_app // Close phono_app namespace
}

/**
 * AudioEngine.cpp - AudioDSP worker: microphone, headphones, live filtering.
 *
 * Connections:
 * AudioEngine.h declares the interface.
 * DspProcessor processes audio; DataQueue carries plots to Network.
 * Worker results go back to Main through CommandQueue.
 *
 * Functions and data:
 * - initAlsa(), readFrames(), writeFrames(): configure ALSA and transfer PCM frames.
 * - start(), stop(), ready(), run(): create, run and join the audio worker.
 * - threadEntry(), set_audio_thread_policy(): enter the worker and set CPU 1 / FIFO 80.
 * - configure_pcm(), recover_pcm(): configure and recover an ALSA stream.
 * - apply_output_gain(), write_output_block(): ramp gain, limit and play the samples.
 * - post_result(): send a worker result to Main.
 */

// API references:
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

// The AudioEngine class declaration and related types
#include "phonostethos/AudioEngine.h"

// Protocol definitions (error codes, gain helpers, etc.)
#include "phonostethos/protocol.h"

// Standard algorithms such as std::min
#include <algorithm>
// Fixed-size std::array containers
#include <array>
// Errno constants such as -EINVAL, -EPIPE, and -EIO
#include <cerrno>
// Math functions
#include <cmath>
// exit() and EXIT_FAILURE for an unrecoverable lock error.
#include <cstdlib>
// Strerror for converting error numbers into messages
#include <cstring>
// std::cerr for logging errors to standard error
#include <iostream>
// POSIX threads, mutexes, CPU affinity, and scheduling APIs
#include <pthread.h>
// Scheduling policies and structures such as SCHED_FIFO
#include <sched.h>
// Nanosleep() for a short pause while audio is unavailable.
#include <time.h>

// Bring standard library identifiers into the current scope
using namespace std;

// Construct AudioEngine with configuration, DSP, atomics, queues, and ring buffers
// Options, DSP processor, filter mode, and gain
// Control message queue and telemetry queue
// Mutex protecting shared mode/gain configuration
// Ring buffer for recorded samples
// Ring buffer for playback samples
// Atomic counter for dropped telemetry packets
// ==================== CONSTRUCTOR AND DESTRUCTOR ====================
AudioEngine::AudioEngine(const Options& options, DspProcessor& dsp, atomic<unsigned>& mode,
    atomic<unsigned>& gain, atomic<unsigned>& error_code, CommandQueue& messages,
    DataQueue& telemetry, pthread_mutex_t& configuration_mutex, atomic<uint32_t>& dropped_telemetry)
    : options_(options), mode_(mode), gain_(gain), error_code_(error_code), messages_(messages),
      telemetry_(telemetry), configuration_mutex_(configuration_mutex),
      dropped_telemetry_(dropped_telemetry), dsp_(dsp) {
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
    // Destroy the capture PCM mutex
    pthread_mutex_destroy(&capture_mutex_);
}

// ==================== MAIN METHODS ====================

// Open/configure capture and headphones inside the audio worker.
// Open and configure capture and playback PCM devices
bool AudioEngine::initAlsa() {
    using phono::protocol::Error;
    /* API: snd_pcm_open
     * Documentation: https://www.alsa-project.org/alsa-doc/alsa-lib/pcm.html
     * Open a named ALSA PCM stream. Supply a handle address, device name, capture/playback direction and flags. A negative return is an ALSA error.
     */
    // Open capture PCM device
    // Capture stream, blocking mode
    int err = snd_pcm_open(&capture_handle_, options_.capture_pcm.c_str(), SND_PCM_STREAM_CAPTURE, 0);
    // Check if opening capture PCM failed
    if (err < 0) {
        cerr << "Cannot open capture PCM '" << options_.capture_pcm
                  << "': " << snd_strerror(err) << '\n';
        // Record MicLost error
        error_code_.store(static_cast<unsigned>(Error::MicLost));
        // Report audio initialization failure to Main.
        // Set MicLost error code
        post_result(WorkerResultCode::AUDIO_READY, 0, static_cast<uint8_t>(Error::MicLost));
        // Initialization failed
        return false;
    }
    // Configure hardware and software parameters for capture
    if ((err = configure_pcm(capture_handle_)) < 0) {
        // Log configuration error
        cerr << "Cannot configure capture PCM: " << snd_strerror(err) << '\n';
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
        // Report audio initialization failure to Main.
        // Set MicLost error code
        post_result(WorkerResultCode::AUDIO_READY, 0, static_cast<uint8_t>(Error::MicLost));
        // Initialization failed
        return false;
    }

    // Open playback PCM device
    // Playback stream, blocking mode
    err = snd_pcm_open(&playback_handle_, options_.playback_pcm.c_str(), SND_PCM_STREAM_PLAYBACK, 0);
    // Fail if open or configure fails
    if (err < 0 || (err = configure_pcm(playback_handle_)) < 0) {
        // Log playback error prefix
        cerr << "Cannot open/configure playback PCM '"
                  // Print device name and ALSA error
                  << options_.playback_pcm << "': " << snd_strerror(err)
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
        // Report audio initialization failure to Main.
        // Set OutputError code
        post_result(WorkerResultCode::AUDIO_READY, 0, static_cast<uint8_t>(Error::OutputError));
        // Initialization failed
        return false;
    }
    // Publish the capture handle only after both PCM devices are ready.
    if (pthread_mutex_lock(&capture_mutex_) != 0) std::exit(EXIT_FAILURE);
    capture_pcm_.store(capture_handle_);
    pthread_mutex_unlock(&capture_mutex_);
    return true;
}

// Read interleaved PCM frames from capture
 /* API: snd_pcm_readi
     * Documentation: https://www.alsa-project.org/alsa-doc/alsa-lib/pcm.html
     * Read interleaved PCM frames into the supplied buffer. Mono has one sample per frame. The returned frame count may be short or negative on error.
     */
    // Read frames and cast count to int
// Write interleaved PCM frames to playback
int AudioEngine::readFrames(int16_t* buffer, int frames) {
    return static_cast<int>(snd_pcm_readi(capture_handle_, buffer, frames));
}

// Write PCM frames to the headphones and account for partial ALSA writes.
int AudioEngine::writeFrames(const int16_t* buffer, int frames) {
    /* API: snd_pcm_writei
     * Documentation: https://www.alsa-project.org/alsa-doc/alsa-lib/pcm.html
     * Write interleaved PCM frames to the output. Advance by the actual returned count. A negative result requires error handling or recovery.
     */
    // Write frames and cast count to int
    return static_cast<int>(snd_pcm_writei(playback_handle_, buffer, frames));
}

// Drop buffered capture frames and stop capture stream


// Reopening capture also recovers a device that was suspended or reconnected.
// Close and reopen capture PCM device


// Read whether ALSA initialization completed successfully.
bool AudioEngine::ready() const { return ready_.load(); }

// Spawn the audio worker thread
bool AudioEngine::start() {
    // Check whether the worker has been started.
    if (worker_started_) {
        // Avoid creating a second thread if already started
        return true;
    }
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
        // Read an atomic snapshot.
        snd_pcm_t* capture = capture_pcm_.load();
        // Check if capture PCM handle is active
        if (capture != nullptr) {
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

// CONTROL: Main deposits one request here; run() takes it before the next block.
// Queue a single control request for the audio thread


// ==================== THREAD FLOW ====================

// Main processing loop for the audio worker thread
void AudioEngine::run() {
    using phono::protocol::Error;
    // Set CPU affinity and scheduling policy
    set_audio_thread_policy();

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
    // Run until stop requested or global shutdown
    while (!stop_requested_.load() && running.load()) {
        // Number of valid frames produced in this iteration
        snd_pcm_sframes_t count = 0;
        // Snapshot current gain code
        unsigned gain_code = gain_.load();
        // Accumulate a full period of frames
        // Stop early if requested
        while (count < static_cast<snd_pcm_sframes_t>(input.size()) &&
               !stop_requested_.load()) {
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
        // Skip processing if no frames were captured
        if (count == 0) continue;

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
        // Ramp gain changes, then call the PCM16 gain/limiter operation.
        apply_output_gain(filtered.data(), output.data(), count, gain_code, applied_gain);
        // Send processed samples to the headphones and report unrecoverable output failure.
        write_output_block(output.data(), count);
        if (stop_requested_.load()) break;

        // Compute a new FFT and offer its waveform/spectrum to DataQueue without waiting.
        publish_visualization(output.data(), count);
    }

    // Mark audio engine as no longer ready
    ready_.store(false);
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
         * Request the scheduling policy and sched_priority stored in sched_param. FIFO 80 is AudioDSP. SCHED_OTHER requires priority 0.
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



// Only AudioDSP executes these ALSA transitions, at an audio-block boundary.
// Apply a control request inside the audio worker
// Reference to local playback state flag


// Enqueue a worker result/error to Main
// Error code (0 means no error)
void AudioEngine::post_result(WorkerResultCode code, uint32_t operation_id, uint8_t error) {
    // Message structure consumed by SystemController
    MainMessage message;
    // Set the internal message type.
    message.kind = MessageKind::WORKER_RESULT;

    if (error != 0) {
        // Set the internal message type.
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
    // Check for an ALSA error.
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
    // Set 16-bit signed little-endian sample format
    // Set single mono channel
    if ((err = snd_pcm_hw_params_set_access(pcm, params, SND_PCM_ACCESS_RW_INTERLEAVED)) < 0 ||
        (err = snd_pcm_hw_params_set_format(pcm, params, SND_PCM_FORMAT_S16_LE)) < 0 ||
        (err = snd_pcm_hw_params_set_channels(pcm, params, 1)) < 0) {
        // Return an error.
        return err;
    }
    // Desired sample rate in Hz
    unsigned rate = kSampleRate;
    /*
     * snd_pcm_hw_params_set_rate_near (ALSA):
     * Sets the sample rate closest to `rate` and updates `rate` with the actual rate chosen.
     */
    // Negotiate sample rate
    if ((err = snd_pcm_hw_params_set_rate_near(pcm, params, &rate, nullptr)) < 0) {
        // Return an error.
        return err;
    }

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
    if ((err = snd_pcm_hw_params_set_period_size_near(pcm, params, &period, nullptr)) < 0) {
        // Return an error.
        return err;
    }
    // Total hardware buffer size in frames
    snd_pcm_uframes_t buffer = period * 4;
    // Negotiate buffer size near 4 periods
    if ((err = snd_pcm_hw_params_set_buffer_size_near(pcm, params, &buffer)) < 0) {
        // Return an error.
        return err;
    }
    /* API: snd_pcm_hw_params
     * Documentation: https://www.alsa-project.org/alsa-doc/alsa-lib/pcm.html
     * Apply the requested ALSA hardware format and buffering. set_* calls fill the parameter structure first. near calls may negotiate a supported value.
     */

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
        // Return an error.
        return err;
    }
    // Apply start threshold only to playback streams
    // Delay playback start until 1 period is buffered
    // Pass period size
    if (snd_pcm_stream(pcm) == SND_PCM_STREAM_PLAYBACK &&
        (err = snd_pcm_sw_params_set_start_threshold(pcm, software, period)) < 0) {
        // Return an error.
        return err;
    }
    /* API: snd_pcm_sw_params
     * Documentation: https://www.alsa-project.org/alsa-doc/alsa-lib/pcm.html
     * Apply ALSA software thresholds that control when a stream starts and when enough frames are available.
     */

    if ((err = snd_pcm_sw_params(pcm, software)) < 0) {
        // Commit software parameters
        return err;
    }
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
        // Log only when an XRUN actually occurred, so audible clicks can be checked.
        if (error == -EPIPE) {
            if (snd_pcm_stream(pcm) == SND_PCM_STREAM_CAPTURE)
                cerr << "ALSA XRUN: microphone overrun\n";
            else
                cerr << "ALSA XRUN: headphone underrun\n";
        }
        // Recovery succeeded
        return true;
    }
    // Log non-recovered ALSA error
    cerr << "ALSA PCM: " << snd_strerror(static_cast<int>(error)) << '\n';
    // Indicate unhandled/unrecovered error
    return false;
}

// Send processed samples to the headphones and report unrecoverable output failure.
void AudioEngine::write_output_block(const int16_t* output, snd_pcm_sframes_t count) {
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
                // Stop the audio worker after an unrecoverable output error.
                stop_requested_.store(true);
                break;
            }
        // Frames written successfully
        } else {
            // Advance written frame count
            written += result;
        }
    }
}

// applied_gain is kept between blocks so slider changes do not jump abruptly.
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



// Compute a new FFT and offer its waveform/spectrum to DataQueue without waiting.
void AudioEngine::publish_visualization(const int16_t* output, snd_pcm_sframes_t count) {
    array<float, kFftBins> magnitudes{};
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

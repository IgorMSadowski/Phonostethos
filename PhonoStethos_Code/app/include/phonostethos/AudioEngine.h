/**
 * AudioEngine.h - implements th_AudioDSP: live capture, filtered/gained output, stored playback and FFT publication.
 *
 * CONNECTIONS: AudioEngine.h declares the class; AudioEngine.cpp implements it. SystemController owns this object and passes DspProcessor, CommandQueue, DataQueue and both CircularBuffers by reference. Main posts mailbox requests; AudioDSP returns results through CommandQueue.
 *
 * FUNCTIONS:
 * - initAlsa(): open and configure microphone capture and headphone output for mono PCM16 at 8 kHz.
 * - readFrames(): read capture frames with ALSA and return the actual count or negative error.
 * - writeFrames(): write headphone frames with ALSA, accounting for partial transfers.
 * - suspendCapture(): drop pending microphone capture before stored playback begins.
 * - resumeCapture(): reopen and configure microphone capture after stored playback finishes.
 * - ready(): read the atomic audio-initialization readiness flag.
 * - start(): create this worker pthread once and retain its handle for joining.
 * - stop(): request teardown and join workers before destroying their shared resources.
 * - request(): put one control record into the worker mailbox if its slot is free.
 * - apply_output_gain(): ramp gain changes, then call the PCM16 gain/limiter operation.
 * - write_output_block(): send processed samples to the headphones and report unrecoverable output failure.
 * - configure_pcm(): negotiate ALSA format, sample rate, period and buffer parameters.
 * - recover_pcm(): recover an ALSA xrun/suspend error before processing more frames.
 * - set_audio_thread_policy(): request CPU 1 affinity and SCHED_FIFO priority 80.
 * - run(): execute this class's thread loop in the order shown in its flowchart.
 * - post_result(): construct a MainMessage and enqueue completion or error through CommandQueue.
 * - publish_visualization(): compute a new FFT and offer its waveform/spectrum to DataQueue without waiting.
 * - store_recording_block(): push processed samples into the recording buffer and report an overrun.
 * - take_request(): copy a mailbox request locally and free its slot under the mailbox mutex.
 * - apply_request(): apply an AudioDSP control transition after releasing the mailbox mutex.
 * - threadEntry(): recover the object pointer passed to pthread_create and call its worker loop.
 */

// API DOCUMENTATION FOR THIS FILE:
// ALSA PCM: stream setup, capture, output and recovery:
// https://www.alsa-project.org/alsa-doc/alsa-lib/pcm.html
// POSIX threads: creation, joining, mutexes and condition variables:
// https://man7.org/linux/man-pages/man7/pthreads.7.html
// pthread mutex lock, try-lock and unlock:
// https://man7.org/linux/man-pages/man3/pthread_mutex_lock.3p.html
// Linux scheduling policies and real-time priorities:
// https://man7.org/linux/man-pages/man7/sched.7.html
// These links document external library/OS APIs; project class methods are
// implemented in the corresponding project headers and source files.


// Compile these declarations once per translation unit, even if included repeatedly.
#pragma once

// PCM16 ring buffer used for recording and playback audio streams
#include "phonostethos/CircularBuffer.h"
// Include the shared message queues and their payload types.
#include "phonostethos/Queues.h"
// Digital signal processing (bandpass filter, gain limiter, FFT)
#include "phonostethos/DspProcessor.h"

// ALSA PCM audio interface types and functions (snd_pcm_t, etc.)
#include <alsa/asoundlib.h>

// Atomic types (std::atomic) for atomic shared-state flags and counters
#include <atomic>

// Include POSIX mutex and condition-variable types and operations.
#include <pthread.h>

// Bring standard library symbols into scope
using namespace std;

// Open the main PhonoStethos application namespace
namespace phono_app {
// ALSA owner and th_AudioDSP execution context; uses Main-owned DSP and buffers.
// Manages real-time ALSA capture/playback and coordinates DSP/telemetry on a dedicated thread
class AudioEngine {
// The class operations callable by other code.
public:
    // Give the following named choices distinct typed values.
    enum class RequestKind {
        // Pause the microphone while FileIO prepares a WAV.
        SUSPEND_CAPTURE,
        // Return to live microphone capture after playback.
        RESUME_CAPTURE,
        // Start popping samples from playback_buffer_.
        START_PLAYBACK,
        // Stop using WAV samples before capture is resumed.
        STOP_PLAYBACK,
    };
    // Single control request dispatched from SystemController to AudioEngine
    struct Request {
        // Type of state transition requested
        RequestKind kind;
        // Correlation ID used to match worker replies with a pending operation
        uint32_t operation_id;
    };

    // Call AudioEngine with the arguments shown here.
    // Declare gain for this operation.
    // Declare error code for this operation.
    // Declare telemetry for this operation.
    // Declare recording buffer for this operation.
    // Declare dropped telemetry for this operation.
    // Declare recording overruns for this operation.
    AudioEngine(const Options& options, DspProcessor& dsp, atomic<unsigned>& mode,
                atomic<unsigned>& gain, atomic<bool>& recording,
                atomic<unsigned>& error_code, CommandQueue& messages,
                DataQueue& telemetry, pthread_mutex_t& configuration_mutex,
                CircularBuffer& recording_buffer, CircularBuffer& playback_buffer,
                atomic<uint32_t>& dropped_telemetry,
                atomic<uint32_t>& recording_overruns);
    ~AudioEngine();

    // REPORT 3.4.2: ALSA operations, executed only by th_AudioDSP.
    // Open and configure microphone capture and headphone output for mono PCM16 at 8 kHz.
    bool initAlsa();
    // Read capture frames with ALSA and return the actual count or negative error.
    int readFrames(int16_t* buffer, int frames);
    // Write headphone frames with ALSA, accounting for partial transfers.
    int writeFrames(const int16_t* buffer, int frames);
    // Drop pending microphone capture before stored playback begins.
    bool suspendCapture();
    // Reopen and configure microphone capture after stored playback finishes.
    bool resumeCapture();

    // Lifecycle and mailbox API: Main starts the worker and posts a Request.
    // Read the atomic audio-initialization readiness flag.
    bool ready() const;
    // Create this worker pthread once and retain its handle for joining.
    bool start();
    // Request teardown and join workers before destroying their shared resources.
    void stop();
    // Put one control record into the worker mailbox if its slot is free.
    bool request(Request request);

// Internal helpers and state used by this class.
private:
    // Worker loop follows the thread flowchart.
    // Main real-time audio processing loop executed by the worker thread
    void run();

    // PCM device names and runtime options
    const Options& options_;
    // Selected filter code; Main writes it and AudioDSP reads a configuration snapshot.
    atomic<unsigned>& mode_;
    // Selected gain CODE, not necessarily the numeric multiplier; convert 101/102/103 before DSP.
    atomic<unsigned>& gain_;
    // Shared recording-enabled flag; the buffer gate is checked under its own mutex too.
    atomic<bool>& recording_;
    // Current protocol error value sent in server status/state.
    atomic<unsigned>& error_code_;
    // QUEUE REFERENCES: these refer to the same objects owned by SystemController.
    // A reference (&) shares an existing object; it does not create another queue.
    // RESULT QUEUE: build a MainMessage and send it through the reference below.
    // AudioDSP enqueues results/errors; Main dequeues them.
    CommandQueue& messages_;
    // VISUALIZATION QUEUE: FFT publishing uses this single latest-snapshot channel.
    // AudioDSP publishes waveform/FFT; Network takes it.
    DataQueue& telemetry_;
    // Protect the mode/gain pair while Main publishes and AudioDSP copies it.
    pthread_mutex_t& configuration_mutex_;
    // AUDIO BUFFERS: these references point to the two Main-owned sample buffers.
    // AudioDSP pushes; FileIO pops recording samples.
    CircularBuffer& recording_buffer_;
    // Ring buffer fed by FileIoManager playback
    CircularBuffer& playback_buffer_;
    // Count visualization updates skipped when the channel is busy or disconnected.
    atomic<uint32_t>& dropped_telemetry_;
    // Count failed recording-buffer pushes; those failures must remain visible.
    atomic<uint32_t>& recording_overruns_;
    // DSP processor owned by Main, invoked by the audio worker
    DspProcessor& dsp_;
    // Indicates whether ALSA setup succeeded and audio loop is active
    atomic<bool> ready_{false};
    // Signals worker and loops to terminate
    atomic<bool> stop_requested_{false};
    // ================= MAILBOX: Main -> AudioDSP =================
    // Storage is ONE Request struct + an occupied flag, protected by a mutex.
    // SEND: Main calls request(): lock, reject if occupied, copy, set flag, unlock.
    // TAKE: take_request() locks, copies the record locally, clears the flag, unlocks.
    // DO:   apply_request() executes that local copy outside the mailbox lock.
    // AudioDSP checks this slot at a block boundary or on its idle-loop pass;
    // this mailbox has no separate condition variable or waiting request queue.
    // Protect the AudioDSP request struct together with its occupied flag.
    pthread_mutex_t request_mutex_{};
    // The one shared control-message slot.
    Request request_{};
    // true = unprocessed request; false = free.
    bool has_request_ = false;
    // ALSA capture PCM handle owned by the worker thread
    // ============================================================
    snd_pcm_t* capture_handle_ = nullptr;
    // ALSA playback PCM handle owned by the worker thread
    snd_pcm_t* playback_handle_ = nullptr;
    // Atomic pointer allowing stop() to call snd_pcm_drop safely
    atomic<snd_pcm_t*> capture_pcm_{nullptr};
    // Synchronizes stop() with resumeCapture()/shutdown on capture PCM
    pthread_mutex_t capture_mutex_{};
    // POSIX pthread handle created by start and later passed to pthread_join.
    pthread_t worker_{};
    // Track whether a pthread was actually created and must be joined.
    bool worker_started_ = false;
    // Declare count for this operation.
    // Declare applied gain for this operation.
    // ==================== PRIVATE HELPER METHODS ====================
    void apply_output_gain(float* filtered, int16_t* output,
                           snd_pcm_sframes_t count, unsigned gain_code,
                           float& applied_gain);
    // Send processed samples to the headphones and report unrecoverable output failure.
    void write_output_block(const int16_t* output, snd_pcm_sframes_t count);
    // Applies hardware/software PCM parameters and prepares the stream
    static int configure_pcm(snd_pcm_t* pcm);
    // Recovers PCM stream from xrun/suspend errors
    static bool recover_pcm(snd_pcm_t* pcm, snd_pcm_sframes_t error);
    // Pins worker to CPU 1 and attempts SCHED_FIFO real-time priority 80
    void set_audio_thread_policy();
    // Construct a MainMessage and enqueue completion or error through CommandQueue.
    void post_result(WorkerResultCode code, uint32_t operation_id, uint8_t error = 0);
    // Compute a new FFT and offer its waveform/spectrum to DataQueue without waiting.
    void publish_visualization(const int16_t* output, snd_pcm_sframes_t count);
    // Push processed samples into the recording buffer and report an overrun.
    void store_recording_block(const int16_t* output, snd_pcm_sframes_t count);
    // Called by run(): true means a record was taken.
    bool take_request(Request& request);
    // Execute the taken record.
    bool apply_request(Request request, bool& playback_active);
    // Static pthread start routine forwarding to AudioEngine::run()
    static void* threadEntry(void* context);

};
// namespace phono_app // Close phono_app namespace
}

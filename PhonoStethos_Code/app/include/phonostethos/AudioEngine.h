/**
 * AudioEngine.h - AudioDSP worker: microphone, headphones, live filtering.
 *
 * Connections:
 * AudioEngine.cpp implements the declared functions.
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
// Linux scheduling policies and real-time priorities:
// https://man7.org/linux/man-pages/man7/sched.7.html

// Prevent repeated inclusion of this header.
#pragma once


// The shared message queues and their payload types.
#include "phonostethos/Queues.h"
// Digital signal processing (bandpass filter, gain limiter, FFT)
#include "phonostethos/DspProcessor.h"

// ALSA PCM audio interface types and functions (snd_pcm_t, etc.)
#include <alsa/asoundlib.h>

// Atomic types (std::atomic) for atomic shared-state flags and counters
#include <atomic>

// POSIX mutex and condition-variable APIs.
#include <pthread.h>

// Bring standard library symbols into scope
using namespace std;

// ALSA owner and th_AudioDSP execution context; uses Main-owned DSP and buffers.
// Manages real-time ALSA capture/playback and coordinates DSP/telemetry on a dedicated thread
class AudioEngine {
public:
    // Connect AudioDSP to shared configuration, queues, buffers and DSP.
    AudioEngine(const Options& options, DspProcessor& dsp, atomic<unsigned>& mode,
                atomic<unsigned>& gain, atomic<unsigned>& error_code, CommandQueue& messages,
                DataQueue& telemetry, pthread_mutex_t& configuration_mutex, atomic<uint32_t>& dropped_telemetry);
    // Stop AudioDSP and release its resources.
    ~AudioEngine();

    // Open and configure microphone capture and headphone output for mono PCM16 at 8 kHz.
    bool initAlsa();
    // Read capture frames with ALSA and return the actual count or negative error.
    int readFrames(int16_t* buffer, int frames);
    // Write headphone frames with ALSA, accounting for partial transfers.
    int writeFrames(const int16_t* buffer, int frames);
    // Read the atomic audio-initialization readiness flag.
    bool ready() const;
    // Create the worker and keep its pthread handle.
    bool start();
    // Stop the worker and join it before releasing resources.
    void stop();
private:
    // Execute the worker loop.
    // Main real-time audio processing loop executed by the worker thread
    void run();

    // PCM device names and runtime options
    const Options& options_;
    // Selected filter code; Main writes it and AudioDSP reads a configuration snapshot.
    atomic<unsigned>& mode_;
    // Selected gain CODE, not necessarily the numeric multiplier; convert 101/102/103 before DSP.
    atomic<unsigned>& gain_;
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
    // Count visualization updates skipped when the channel is busy or disconnected.
    atomic<uint32_t>& dropped_telemetry_;
    // DSP processor owned by Main, invoked by the audio worker
    DspProcessor& dsp_;
    // Indicates whether ALSA setup succeeded and audio loop is active
    atomic<bool> ready_{false};
    // Signals worker and loops to terminate
    atomic<bool> stop_requested_{false};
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

    // ==================== PRIVATE HELPERS ====================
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
    // Static pthread start routine forwarding to AudioEngine::run()
    static void* threadEntry(void* context);
};

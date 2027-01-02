/**
 * AudioEngine.h - ALSA capture, live audio processing and headphone output.
 * AudioEngine.cpp implements the AudioDSP worker. DspProcessor filters audio,
 * applies gain and computes FFT. CommandQueue carries audio status to Main;
 * DataQueue carries waveform and FFT snapshots to Network.
 */
#pragma once

#include "phonostethos/Queues.h" // Shared messages and queues.
#include "phonostethos/DspProcessor.h" // Filters, gain limiter and FFT.
#include <alsa/asoundlib.h> // ALSA PCM handles and API.
#include <atomic> // Shared mode, gain and stop flag.
#include <pthread.h> // Worker thread and mutexes.

using namespace std;

class AudioEngine {
public:
    AudioEngine(const Options& options, DspProcessor& dsp, atomic<unsigned>& mode,
                atomic<unsigned>& gain, CommandQueue& messages, DataQueue& telemetry,
                pthread_mutex_t& configuration_mutex);
    ~AudioEngine();

    // Configure the microphone and headphone PCM streams.
    bool initAlsa();
    // Transfer frames; ALSA returns the actual count or a negative error.
    int readFrames(int16_t* buffer, int frames);
    int writeFrames(const int16_t* buffer, int frames);
    // Create or stop and join th_AudioDSP.
    bool start();
    void stop();

private:
    // Main audio worker loop.
    void run();

    // Main owns these configuration values, queues and DSP object.
    const Options& options_;
    atomic<unsigned>& mode_;
    atomic<unsigned>& gain_;
    CommandQueue& messages_;
    DataQueue& telemetry_;
    // Protects a consistent snapshot of mode and gain.
    pthread_mutex_t& configuration_mutex_;
    DspProcessor& dsp_;

    // Set by stop() and checked by the worker.
    atomic<bool> stop_requested_{false};
    // Published capture handle protected against concurrent drop/close.
    snd_pcm_t* capture_handle_ = nullptr;
    snd_pcm_t* playback_handle_ = nullptr;
    pthread_mutex_t capture_mutex_;
    pthread_t worker_{};
    bool worker_started_ = false;

    // ==================== PRIVATE HELPERS ====================
    void apply_output_gain(float* filtered, int16_t* output, int count, unsigned gain_code, float& applied_gain);
    void write_output_block(const int16_t* output, int count);
    static int configure_pcm(snd_pcm_t* pcm);
    static bool recover_pcm(snd_pcm_t* pcm, int error);
    void set_audio_thread_policy();
    // Report AUDIO_READY with an error code (0 means success).
    void post_result(uint8_t error = 0);
    void publish_visualization(const int16_t* output, int count);
    static void* threadEntry(void* context);
};

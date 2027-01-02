/**
 * AudioEngine.cpp - Implements th_AudioDSP and owns its ALSA streams.
 * AudioEngine.h declares the worker and its shared references.
 * run() captures microphone samples, filters them, ramps the gain, limits the
 * output and writes to headphones. DspProcessor computes the visualization;
 * DataQueue transfers it to Network. Audio status is reported to Main through
 * CommandQueue. Main owns the current audio readiness and error state.
 */
#include "phonostethos/AudioEngine.h" // Worker declaration and shared types.
#include "phonostethos/protocol.h" // Gain codes and error identifiers.
#include <algorithm> // min() for the gain ramp.
#include <array> // Fixed-size audio sample buffers.
#include <cerrno> // ALSA error constants such as EPIPE and ESTRPIPE.
#include <cstdlib> // exit() and EXIT_FAILURE.
#include <cstring> // strerror() for Pthread error messages.
#include <iostream> // cerr diagnostics.
#include <pthread.h> // POSIX thread and mutex operations.
#include <sched.h> // CPU affinity and scheduling policies.

// ALSA PCM API: https://www.alsa-project.org/alsa-doc/alsa-lib/pcm.html
// Pthreads API: https://man7.org/linux/man-pages/man7/pthreads.7.html
// CPU affinity: https://man7.org/linux/man-pages/man3/pthread_setaffinity_np.3.html
// Scheduling: https://man7.org/linux/man-pages/man3/pthread_setschedparam.3.html

using namespace std;

// ==================== CONSTRUCTOR AND DESTRUCTOR ====================

AudioEngine::AudioEngine(const Options& options, DspProcessor& dsp, atomic<unsigned>& mode,
    atomic<unsigned>& gain, CommandQueue& messages, DataQueue& telemetry, pthread_mutex_t& configuration_mutex)
    : options_(options), mode_(mode), gain_(gain), messages_(messages), telemetry_(telemetry),
      configuration_mutex_(configuration_mutex), dsp_(dsp) {
    // Protect publication, shutdown and closing of the capture handle.
    if (pthread_mutex_init(&capture_mutex_, nullptr) != 0) exit(EXIT_FAILURE);
}

AudioEngine::~AudioEngine() {
    // Wait for the worker before releasing the mutex.
    stop();
    pthread_mutex_destroy(&capture_mutex_);
}

// ==================== MAIN METHODS ====================

bool AudioEngine::initAlsa() {
    /* API: snd_pcm_open / snd_pcm_close
     * Open a named capture or playback stream using an output handle pointer.
     * Flags 0 select blocking I/O. Negative return values are ALSA errors.
     * snd_pcm_close releases a successfully opened stream.
     */
    // Keep the microphone handle local until both streams are ready.
    snd_pcm_t* capture = nullptr;
    int err = snd_pcm_open(&capture, options_.capture_pcm.c_str(), SND_PCM_STREAM_CAPTURE, 0);
    if (err < 0) {
        cerr << "Cannot open capture PCM '" << options_.capture_pcm << "': " << snd_strerror(err) << '\n';
        post_result(MicLost);
        return false;
    }
    if ((err = configure_pcm(capture)) < 0) {
        cerr << "Cannot configure capture PCM: " << snd_strerror(err) << '\n';
        snd_pcm_close(capture);
        post_result(MicLost);
        return false;
    }

    // ALSA playback means the live headphone output stream.
    err = snd_pcm_open(&playback_handle_, options_.playback_pcm.c_str(), SND_PCM_STREAM_PLAYBACK, 0);
    if (err < 0 || (err = configure_pcm(playback_handle_)) < 0) {
        cerr << "Cannot open/configure playback PCM '" << options_.playback_pcm << "': " << snd_strerror(err) << '\n';
        if (playback_handle_ != nullptr) snd_pcm_close(playback_handle_);
        playback_handle_ = nullptr;
        snd_pcm_close(capture);
        post_result(OutputError);
        return false;
    }

    // Publish the configured capture handle under the mutex used by stop().
    if (pthread_mutex_lock(&capture_mutex_) != 0) exit(EXIT_FAILURE);
    capture_handle_ = capture;
    pthread_mutex_unlock(&capture_mutex_);
    return true;
}

int AudioEngine::readFrames(int16_t* buffer, int frames) {
    /* API: snd_pcm_readi
     * Read interleaved frames into buffer. Returns the actual number of frames
     * read (possibly fewer than requested), or a negative ALSA error.
     */
    return snd_pcm_readi(capture_handle_, buffer, frames);
}

int AudioEngine::writeFrames(const int16_t* buffer, int frames) {
    /* API: snd_pcm_writei
     * Write interleaved frames from buffer. Returns the actual number of frames
     * written, or a negative ALSA error.
     */
    return snd_pcm_writei(playback_handle_, buffer, frames);
}

bool AudioEngine::start() {
    // Do not create a second worker.
    if (worker_started_) return true;

    /* API: pthread_create
     * Pass the address of the thread handle, default attributes, entry callback
     * and this AudioEngine object. Zero indicates success.
     */
    int result = pthread_create(&worker_, nullptr, &AudioEngine::threadEntry, this);
    if (result != 0) {
        cerr << "Cannot start AudioEngine: " << strerror(result) << '\n';
        return false;
    }
    worker_started_ = true;
    return true;
}

void AudioEngine::stop() {
    // Request termination before unblocking a pending capture read.
    stop_requested_.store(true);
    if (pthread_mutex_lock(&capture_mutex_) != 0) exit(EXIT_FAILURE);
    /* API: snd_pcm_drop
     * Stops the stream immediately and discards buffered frames. This allows
     * a blocking capture read to return during shutdown.
     */
    if (capture_handle_ != nullptr) snd_pcm_drop(capture_handle_);
    pthread_mutex_unlock(&capture_mutex_);

    // pthread_join waits for the worker before its resources are destroyed.
    if (worker_started_) {
        pthread_join(worker_, nullptr);
        worker_started_ = false;
    }
}

// ==================== THREAD FLOW ====================

void AudioEngine::run() {
    // Configure the worker's CPU and real-time priority before opening ALSA.
    set_audio_thread_policy();
    if (!initAlsa()) return;
    post_result();

    // One processing period of PCM16 input/output and floating-point DSP data.
    array<int16_t, PERIOD_FRAMES> input{};
    array<int16_t, PERIOD_FRAMES> output{};
    array<float, PERIOD_FRAMES> floating_input{};
    array<float, PERIOD_FRAMES> filtered{};
    const int block_frames = PERIOD_FRAMES;
    // Keep the previous gain so a new slider value can be ramped smoothly.
    float applied_gain = gain_multiplier(gain_.load());

    while (!stop_requested_.load() && running.load()) {
        int count = 0;
        // Accumulate a complete block, preserving progress across partial reads.
        while (count < block_frames && !stop_requested_.load()) {
            int received = readFrames(&input[count], block_frames - count);
            if (received < 0) {
                // A failed read during intentional shutdown is not a microphone fault.
                if (stop_requested_.load()) break;
                if (!recover_pcm(capture_handle_, received)) {
                    post_result(MicLost);
                    stop_requested_.store(true);
                    break;
                }
            } else {
                count += received;
            }
        }
        if (stop_requested_.load()) break;
        if (count == 0) continue;

        // Read mode and gain together under the configuration mutex.
        if (pthread_mutex_lock(&configuration_mutex_) != 0) exit(EXIT_FAILURE);
        FilterMode mode = static_cast<FilterMode>(mode_.load());
        unsigned gain_code = gain_.load();
        pthread_mutex_unlock(&configuration_mutex_);

        // Convert PCM16 samples to float for the IIR filter.
        for (int i = 0; i < count; ++i) floating_input[i] = input[i];
        dsp_.applyBandpass(&floating_input[0], &filtered[0], count, mode);
        // Smooth gain changes and clamp the output to the PCM16 range.
        apply_output_gain(&filtered[0], &output[0], count, gain_code, applied_gain);
        // Write the complete output block before publishing its visualization.
        write_output_block(&output[0], count);
        if (stop_requested_.load()) break;
        publish_visualization(&output[0], count);
    }

    // Closing and clearing the capture handle uses the same mutex as stop().
    if (pthread_mutex_lock(&capture_mutex_) != 0) exit(EXIT_FAILURE);
    if (capture_handle_ != nullptr) snd_pcm_close(capture_handle_);
    capture_handle_ = nullptr;
    pthread_mutex_unlock(&capture_mutex_);

    // snd_pcm_drain plays any queued headphone frames before closing.
    if (playback_handle_ != nullptr) {
        snd_pcm_drain(playback_handle_);
        snd_pcm_close(playback_handle_);
        playback_handle_ = nullptr;
    }
}

// ==================== PRIVATE HELPERS ====================

// Pthreads calls this static function with the context passed to pthread_create.
void* AudioEngine::threadEntry(void* context) {
    static_cast<AudioEngine*>(context)->run();
    return nullptr;
}

void AudioEngine::set_audio_thread_policy() {
    // CPU_ZERO clears the CPU mask; CPU_SET selects Core 1.
    cpu_set_t cpus;
    CPU_ZERO(&cpus);
    CPU_SET(1, &cpus);
    // pthread_self returns the current thread. Affinity restricts its allowed cores.
    int affinity_result = pthread_setaffinity_np(pthread_self(), sizeof(cpus), &cpus);
    if (affinity_result != 0) cerr << "Audio thread CPU affinity not set: " << strerror(affinity_result) << '\n';

    // Request the real-time SCHED_FIFO policy with priority 80.
    sched_param priority{};
    priority.sched_priority = 80;
    int scheduling_result = pthread_setschedparam(pthread_self(), SCHED_FIFO, &priority);
    if (scheduling_result != 0) cerr << "Audio thread SCHED_FIFO unavailable: " << strerror(scheduling_result) << '\n';
}

void AudioEngine::post_result(uint8_t error) {
    // Main owns the current audio readiness and error code.
    MainMessage message;
    message.kind = WORKER_RESULT;
    if (error != 0) message.kind = WORKER_ERROR;
    message.result_code = AUDIO_READY;
    message.error_code = error;
    messages_.enqueue(message);
}

int AudioEngine::configure_pcm(snd_pcm_t* pcm) {
    /* API: snd_pcm_hw_params_alloca / snd_pcm_hw_params_any
     * Allocate the parameter structure on the stack and initialize it with the
     * PCM device's supported configurations. Returns zero or a negative error.
     */
    snd_pcm_hw_params_t* params;
    snd_pcm_hw_params_alloca(&params);
    int err = snd_pcm_hw_params_any(pcm, params);
    if (err < 0) return err;

    // Configure interleaved access, signed 16-bit little-endian samples and mono.
    if ((err = snd_pcm_hw_params_set_access(pcm, params, SND_PCM_ACCESS_RW_INTERLEAVED)) < 0 ||
        (err = snd_pcm_hw_params_set_format(pcm, params, SND_PCM_FORMAT_S16_LE)) < 0 ||
        (err = snd_pcm_hw_params_set_channels(pcm, params, 1)) < 0) return err;

    // set_rate_near may modify rate; the DSP requires 8000 Hz exactly.
    unsigned rate = SAMPLE_RATE;
    if ((err = snd_pcm_hw_params_set_rate_near(pcm, params, &rate, nullptr)) < 0) return err;
    if (rate != SAMPLE_RATE) return -EINVAL;

    /* The near APIs negotiate the nearest supported period and buffer sizes.
     * The period is the transfer granularity. The buffer holds four periods.
     */
    snd_pcm_uframes_t period = PERIOD_FRAMES;
    if ((err = snd_pcm_hw_params_set_period_size_near(pcm, params, &period, nullptr)) < 0) return err;
    snd_pcm_uframes_t buffer = period * 4;
    if ((err = snd_pcm_hw_params_set_buffer_size_near(pcm, params, &buffer)) < 0) return err;
    // Apply the hardware parameters to the stream.
    if ((err = snd_pcm_hw_params(pcm, params)) < 0) return err;

    /* ALSA software parameters determine when I/O wakes or starts.
     * avail_min wakes at one period; stop_threshold detects underrun/overrun.
     */
    snd_pcm_sw_params_t* software;
    snd_pcm_sw_params_alloca(&software);
    if ((err = snd_pcm_sw_params_current(pcm, software)) < 0 ||
        (err = snd_pcm_sw_params_set_avail_min(pcm, software, period)) < 0 ||
        (err = snd_pcm_sw_params_set_stop_threshold(pcm, software, buffer)) < 0) return err;
    // Start headphone output after two periods are buffered to reduce clicks.
    if (snd_pcm_stream(pcm) == SND_PCM_STREAM_PLAYBACK &&
        (err = snd_pcm_sw_params_set_start_threshold(pcm, software, period * 2)) < 0) return err;
    // Apply the thresholds, then prepare the stream for read/write operations.
    if ((err = snd_pcm_sw_params(pcm, software)) < 0) return err;
    return snd_pcm_prepare(pcm);
}

bool AudioEngine::recover_pcm(snd_pcm_t* pcm, int error) {
    // EPIPE indicates an XRUN; ESTRPIPE indicates a suspended stream.
    if (error == -EPIPE || error == -ESTRPIPE) {
        /* API: snd_pcm_recover
         * Recover from an XRUN or suspension using the original ALSA error.
         * Returns zero on success, or a negative error on failure.
         */
        int result = snd_pcm_recover(pcm, error, 1);
        if (result < 0) {
            cerr << "ALSA recovery: " << snd_strerror(result) << '\n';
            return false;
        }
        // Log real XRUNs to help correlate them with audible clicks.
        if (error == -EPIPE) {
            if (snd_pcm_stream(pcm) == SND_PCM_STREAM_CAPTURE)
                cerr << "ALSA XRUN: microphone overrun\n";
            else
                cerr << "ALSA XRUN: headphone underrun\n";
        }
        return true;
    }
    cerr << "ALSA PCM: " << snd_strerror(error) << '\n';
    return false;
}

void AudioEngine::write_output_block(const int16_t* output, int count) {
    int written = 0;
    // Advance only by the actual number of frames accepted by ALSA.
    while (written < count && !stop_requested_.load()) {
        int result = writeFrames(output + written, count - written);
        if (result < 0) {
            if (stop_requested_.load()) break;
            if (!recover_pcm(playback_handle_, result)) {
                post_result(OutputError);
                stop_requested_.store(true);
                break;
            }
        } else {
            written += result;
        }
    }
}

void AudioEngine::apply_output_gain(float* filtered, int16_t* output, int count, unsigned gain_code, float& applied_gain) {
    float target_gain = gain_multiplier(gain_code);
    // At 8000 Hz, 20 ms corresponds to 160 frames.
    const int ramp_frames = SAMPLE_RATE / 50;
    int ramp_count = min(count, ramp_frames);
    if (ramp_count > 0 && applied_gain != target_gain) {
        float start_gain = applied_gain;
        // Interpolate linearly from the previous gain to the new gain.
        for (int i = 0; i < ramp_count; ++i) {
            float progress = static_cast<float>(i + 1) / ramp_frames;
            filtered[i] *= start_gain + (target_gain - start_gain) * progress;
        }
        // Preserve progress if a short block ends before the ramp completes.
        applied_gain = start_gain + (target_gain - start_gain) * (static_cast<float>(ramp_count) / ramp_frames);
        if (ramp_count == ramp_frames) applied_gain = target_gain;
        // The ramp samples already have gain applied. Only clamp them.
        dsp_.applyGainWithLimiter(filtered, output, ramp_count, 1.0F);
        // Apply the target gain to the remaining samples and clamp them.
        dsp_.applyGainWithLimiter(filtered + ramp_count, output + ramp_count, count - ramp_count, target_gain);
    } else {
        dsp_.applyGainWithLimiter(filtered, output, count, target_gain);
    }
}

void AudioEngine::publish_visualization(const int16_t* output, int count) {
    array<float, FFT_BINS> magnitudes{};
    dsp_.computeFFT(output, &magnitudes[0], count);
    // Only publish after the DSP produces a new complete FFT.
    if (dsp_.fftReady()) {
        DataPacket packet;
        packet.waveform = dsp_.waveform();
        packet.fft_magnitudes = magnitudes;
        // The latest-snapshot channel can skip updates without blocking audio.
        telemetry_.enqueue(packet);
    }
}

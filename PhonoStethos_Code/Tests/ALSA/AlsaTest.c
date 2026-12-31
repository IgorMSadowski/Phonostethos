/** Test live microphone capture and headphone output without saving samples. */
#include <alsa/asoundlib.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv) {
    if (argc != 3) {
        fprintf(stderr, "Usage: %s CAPTURE_PCM OUTPUT_PCM\n", argv[0]);
        return 2;
    }
    snd_pcm_t *capture = NULL, *output = NULL;
    int result = snd_pcm_open(&capture, argv[1], SND_PCM_STREAM_CAPTURE, 0);
    if (result < 0) goto cleanup;
    result = snd_pcm_open(&output, argv[2], SND_PCM_STREAM_PLAYBACK, 0);
    if (result < 0) goto cleanup;
    /* Configure mono signed 16-bit PCM, 8 kHz, with 128 ms latency. */
    result = snd_pcm_set_params(capture, SND_PCM_FORMAT_S16_LE,
        SND_PCM_ACCESS_RW_INTERLEAVED, 1, 8000, 1, 128000);
    if (result < 0) goto cleanup;
    result = snd_pcm_set_params(output, SND_PCM_FORMAT_S16_LE,
        SND_PCM_ACCESS_RW_INTERLEAVED, 1, 8000, 1, 128000);
    if (result < 0) goto cleanup;
    /* Transfer five seconds of samples directly between the two devices. */
    int16_t samples[512];
    unsigned total = 0;
    while (total < 40000) {
        unsigned wanted = 40000 - total;
        if (wanted > 512) wanted = 512;
        snd_pcm_sframes_t count = snd_pcm_readi(capture, samples, wanted);
        if (count < 0) {
            result = snd_pcm_recover(capture, (int)count, 0);
            if (result < 0) goto cleanup;
            continue;
        }
        snd_pcm_sframes_t written = 0;
        while (written < count) {
            snd_pcm_sframes_t n = snd_pcm_writei(output, samples + written, count - written);
            if (n < 0) {
                result = snd_pcm_recover(output, (int)n, 0);
                if (result < 0) goto cleanup;
                continue;
            }
            written += n;
        }
        total += (unsigned)count;
    }
    result = snd_pcm_drain(output);
cleanup:
    if (capture) snd_pcm_close(capture);
    if (output) snd_pcm_close(output);
    if (result < 0) {
        fprintf(stderr, "FAIL: %s\n", snd_strerror(result));
        return 1;
    }
    puts("PASS: five seconds of live PCM transferred");
    return 0;
}

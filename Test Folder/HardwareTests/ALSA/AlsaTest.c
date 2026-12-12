/**
 * AlsaTest.c - checks Alsa Test with a small repeatable program.
 *
 * CONNECTIONS: The includes below identify the real project APIs/libraries under test. Its Makefile or app/CMakeLists.txt builds this test separately from the production server. Read the neighboring README before running a hardware test.
 *
 * FUNCTIONS:
 * - list_devices(): list devices.
 * - open_pcm(): open pcm.
 * - record_file(): record file.
 * - play_file(): play file.
 * - main(): run this standalone test and return success only if its checks pass.
 */

// API DOCUMENTATION FOR THIS FILE:
// libsndfile: SNDFILE/SF_INFO, WAV open, sample I/O, errors and checked close:
// https://libsndfile.github.io/libsndfile/api.html
// ALSA PCM: stream setup, capture, output and recovery:
// https://www.alsa-project.org/alsa-doc/alsa-lib/pcm.html
// POSIX descriptor open/flags; related read/write/close system calls:
// https://man7.org/linux/man-pages/man2/open.2.html
// These links document external library/OS APIs; project class methods are
// implemented in the corresponding project headers and source files.


// Include C bool, true and false.
#include <stdbool.h>
// Standalone microphone/headphone check, based on the original DD_AlsaTest.
// Uses libsndfile for WAV headers instead of assuming every WAV has 44 header bytes.
// ALSA API: https://www.alsa-project.org/alsa-doc/alsa-lib/group___p_c_m.html
// Include ALSA PCM handles, format constants and audio input/output APIs.
#include <alsa/asoundlib.h>
// Include libsndfile WAV handles, format descriptors and PCM read/write APIs.
#include <sndfile.h>
// Include descriptor open flags such as O_CLOEXEC and exclusive creation.
#include <fcntl.h>
// Include POSIX descriptor read/write/close and synchronization calls.
#include <unistd.h>
// Include trigonometric functions and floating-point magnitude calculations.
#include <math.h>
// Include printf/fprintf/puts console diagnostics.
#include <stdio.h>
// Include process exit, allocation and numeric conversion helpers.
#include <stdlib.h>
// Include memory/string copying, comparisons and strerror diagnostics.
#include <string.h>

static int list_devices(void) {
    // Initialize hints to NULL.
    void** hints = NULL;
    // Initialize result to snd_device_name_hint(-1, "pcm", &hints).
    int result = snd_device_name_hint(-1, "pcm", &hints);
    // Test the condition result < 0.
    if (result < 0) {
        // Print the diagnostic or test result for the operator.
        fprintf(stderr, "FAIL: PCM hints: %s\n", snd_strerror(result));
        // Return 1 to the caller.
        return 1;
    }
    // API: snd_device_name_* lists configured PCM names, including plugins.
    // A name being listed does not prove its microphone/headphones work.
    // Visit the specified items/indexes in order.
    for (void** item = hints; *item != NULL; item++) {
        // Initialize name to snd_device_name_get_hint(*item, "NAME").
        char* name = snd_device_name_get_hint(*item, "NAME");
        // Initialize direction to snd_device_name_get_hint(*item, "IOID").
        char* direction = snd_device_name_get_hint(*item, "IOID");
        // Test the condition name != NULL. If true, print the diagnostic or test result for the operator.
        if (name != NULL) printf("%s (%s)\n", name, direction == NULL ? "both/unspecified" : direction);
        // Call free with the arguments shown here.
        free(name);
        // Call free with the arguments shown here.
        free(direction);
    }
    // Call snd_device_name_free_hint with the arguments shown here.
    snd_device_name_free_hint(hints);
    // Call puts with the arguments shown here.
    puts("PASS: ALSA device enumeration; use rec/play to test a chosen device");
    // Return 0 to the caller.
    return 0;
}

static bool open_pcm(snd_pcm_t** pcm, const char* name, snd_pcm_stream_t direction) {
    // API: snd_pcm_open opens either a capture or playback PCM stream.
    // Initialize result to snd_pcm_open(pcm, name, direction, 0).
    int result = snd_pcm_open(pcm, name, direction, 0);
    // Test the condition result < 0.
    if (result < 0) {
        // Print the diagnostic or test result for the operator.
        fprintf(stderr, "FAIL: open %s: %s\n", name, snd_strerror(result));
        // Report failure or no available item to the caller.
        return false;
    }
    /* API: snd_pcm_set_params
     * Documentation: https://www.alsa-project.org/alsa-doc/alsa-lib/pcm.html
     * Configure S16_LE, interleaved access, mono, 8000 Hz and allow conversion
     * by the selected plugin. 128000 us requests the diagnostic stream latency;
     * it is not a measurement of the complete project's latency.
     */
    // Set result to snd_pcm_set_params(*pcm, SND_PCM_FORMAT_S16_LE,.
    result = snd_pcm_set_params(*pcm, SND_PCM_FORMAT_S16_LE,
                               SND_PCM_ACCESS_RW_INTERLEAVED, 1, 8000, 1, 128000);
    // Test the condition result < 0.
    if (result < 0) {
        // Print the diagnostic or test result for the operator.
        fprintf(stderr, "FAIL: configure %s: %s\n", name, snd_strerror(result));
        // Call snd_pcm_close with the arguments shown here.
        snd_pcm_close(*pcm);
        // Complete this expression or declaration.
        *pcm = NULL;
        // Report failure or no available item to the caller.
        return false;
    }
    // Report success, readiness or an available result to the caller.
    return true;
}

static int record_file(const char* path, int seconds, const char* name) {
    // Initialize pcm to NULL.
    snd_pcm_t* pcm = NULL;
    // Test the condition !open_pcm(&pcm, name, SND_PCM_STREAM_CAPTURE). If true, return 1 to the caller.
    if (!open_pcm(&pcm, name, SND_PCM_STREAM_CAPTURE)) return 1;
    // Initialize fd to open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600).
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    // Test the condition fd < 0.
    if (fd < 0) {
        // Call perror with the arguments shown here.
        perror("FAIL: create new WAV (existing files are not replaced)");
        // Call snd_pcm_close with the arguments shown here.
        snd_pcm_close(pcm);
        // Return 1 to the caller.
        return 1;
    }
    // Initialize info to {0}.
    SF_INFO info = {0};
    // Set info.samplerate to 8000.
    info.samplerate = 8000;
    // Set info.channels to 1.
    info.channels = 1;
    // Set info.format to SF_FORMAT_WAV | SF_FORMAT_PCM_16.
    info.format = SF_FORMAT_WAV | SF_FORMAT_PCM_16;
    // Initialize file to sf_open_fd(fd, SFM_WRITE, &info, SF_FALSE).
    SNDFILE* file = sf_open_fd(fd, SFM_WRITE, &info, SF_FALSE);
    // Test the condition file == NULL.
    if (file == NULL) {
        // Print the diagnostic or test result for the operator.
        fprintf(stderr, "FAIL: open WAV: %s\n", sf_strerror(NULL));
        // Call close with the arguments shown here.
        close(fd);
        // Call snd_pcm_close with the arguments shown here.
        snd_pcm_close(pcm);
        // Return 1 to the caller.
        return 1;
    }
    // Print the diagnostic or test result for the operator.
    printf("Recording %d seconds from %s into %s\n", seconds, name, path);
    // Initialize total to seconds * 8000.
    long total = seconds * 8000;
    // Initialize done to 0.
    long done = 0;
    // Initialize recoveries to 0.
    int recoveries = 0;
    // Initialize peak to 0.
    int peak = 0;
    // Initialize energy to 0.
    double energy = 0;
    // Initialize success to true.
    bool success = true;
    // Initialize samples to {0}.
    short samples[512] = {0};
    // Repeat this block while its condition remains true; recheck shared state on each pass.
    while (done < total) {
        // Initialize requested to 512.
        int requested = 512;
        // Test the condition total - done < requested. If true, set requested to (int)(total - done).
        if (total - done < requested) requested = (int)(total - done);
        // API: snd_pcm_readi returns frames read, which may be a partial block.
        // Initialize count to snd_pcm_readi(pcm, samples, requested).
        long count = snd_pcm_readi(pcm, samples, requested);
        // Test the condition count < 0.
        if (count < 0) {
            // API: snd_pcm_recover handles XRUN/suspend/interruption errors.
            // Test the condition ++recoveries <= 10 && snd_pcm_recover(pcm, (int)(count), 1) >= 0. If true, skip the rest of this pass and check the next loop iteration.
            if (++recoveries <= 10 && snd_pcm_recover(pcm, (int)(count), 1) >= 0) continue;
            // Print the diagnostic or test result for the operator.
            fprintf(stderr, "FAIL: capture: %s\n", snd_strerror((int)(count)));
            // Set success to false.
            success = false;
            // Leave the current loop or switch branch.
            break;
        }
        /* API: sf_write_short
         * Documentation: https://libsndfile.github.io/libsndfile/api.html
         * Write the requested PCM16 sample count from the supplied array. Returns the actual count; compare it with the requested count to detect a short write.
         */
        // Test the condition count == 0 || sf_write_short(file, samples, count) != count.
        if (count == 0 || sf_write_short(file, samples, count) != count) {
            // Print the diagnostic or test result for the operator.
            fprintf(stderr, "FAIL: stalled capture or short WAV write\n");
            // Set success to false.
            success = false;
            // Leave the current loop or switch branch.
            break;
        }
        // Visit the specified items/indexes in order.
        for (int i = 0; i < count; i++) {
            // Initialize magnitude to abs((int)(samples[i])).
            int magnitude = abs((int)(samples[i]));
            // Test the condition magnitude > peak. If true, set peak to magnitude.
            if (magnitude > peak) peak = magnitude;
            // Update energy using += (double)(samples[i]) * samples[i].
            energy += (double)(samples[i]) * samples[i];
        }
        // Update done using += count.
        done += count;
    }
    /* API: sf_write_sync
     * Documentation: https://libsndfile.github.io/libsndfile/api.html
     * Ask libsndfile to flush pending writes. This function returns void, so check sf_error and the subsequent checked close/synchronization results too.
     */
    // Call sf_write_sync with the arguments shown here.
    sf_write_sync(file);
    /* API: sf_error
     * Documentation: https://libsndfile.github.io/libsndfile/api.html
     * Read the libsndfile error associated with a handle. Compare with SF_ERR_NO_ERROR before claiming a write/finalization succeeded.
     */
    // Test the condition sf_error(file) != SF_ERR_NO_ERROR. If true, set success to false.
    if (sf_error(file) != SF_ERR_NO_ERROR) success = false;
    /* API: sf_close
     * Documentation: https://libsndfile.github.io/libsndfile/api.html
     * Finalize/release a libsndfile handle. A nonzero result indicates a close/finalization error. This project closes retained POSIX descriptors separately.
     */
    // Test the condition sf_close(file) != 0. If true, set success to false.
    if (sf_close(file) != 0) success = false;
    /* API: fsync
     * Documentation: https://man7.org/linux/man-pages/man2/fsync.2.html
     * Synchronize this open file descriptor and report 0 or -1 with errno. FileIO checks it before reporting successful recording finalization.
     */
    // Test the condition fsync(fd) != 0. If true, set success to false.
    if (fsync(fd) != 0) success = false;
    // Test the condition close(fd) != 0. If true, set success to false.
    if (close(fd) != 0) success = false;
    // Test the condition snd_pcm_close(pcm) < 0. If true, set success to false.
    if (snd_pcm_close(pcm) < 0) success = false;
    // Initialize rms to 0.
    double rms = 0;
    // Test the condition done > 0. If true, set rms to sqrt(energy / done).
    if (done > 0) rms = sqrt(energy / done);
    // Print the diagnostic or test result for the operator.
    printf("Samples: %ld/%ld; peak: %d; RMS: %.1f; recoveries: %d\n", done, total, peak, rms, recoveries);
    // Test the condition !success || done != total. If true, return 1 to the caller.
    if (!success || done != total) return 1;
    // Call puts with the arguments shown here.
    puts("PASS: capture/write/close calls succeeded. Play the WAV to assess the actual sound.");
    // Return 0 to the caller.
    return 0;
}

static int play_file(const char* path, const char* name) {
    // Initialize info to {0}.
    SF_INFO info = {0};
    // Initialize file to sf_open(path, SFM_READ, &info).
    SNDFILE* file = sf_open(path, SFM_READ, &info);
    // Test the condition file == NULL.
    if (file == NULL) {
        // Print the diagnostic or test result for the operator.
        fprintf(stderr, "FAIL: open WAV: %s\n", sf_strerror(NULL));
        // Return 1 to the caller.
        return 1;
    }
    // Test the condition info.channels != 1 || info.samplerate != 8000 ||.
    if (info.channels != 1 || info.samplerate != 8000 ||
        (info.format & SF_FORMAT_TYPEMASK) != SF_FORMAT_WAV ||
        (info.format & SF_FORMAT_SUBMASK) != SF_FORMAT_PCM_16) {
        // Print the diagnostic or test result for the operator.
        fprintf(stderr, "FAIL: use an 8000 Hz mono PCM16 WAV\n");
        // Call sf_close with the arguments shown here.
        sf_close(file);
        // Return 1 to the caller.
        return 1;
    }
    // Initialize pcm to NULL.
    snd_pcm_t* pcm = NULL;
    // Test the condition !open_pcm(&pcm, name, SND_PCM_STREAM_PLAYBACK).
    if (!open_pcm(&pcm, name, SND_PCM_STREAM_PLAYBACK)) {
        // Call sf_close with the arguments shown here.
        sf_close(file);
        // Return 1 to the caller.
        return 1;
    }
    // Print the diagnostic or test result for the operator.
    printf("Playing %s through %s\n", path, name);
    // Initialize success to true.
    bool success = true;
    // Initialize recoveries to 0.
    int recoveries = 0;
    // Initialize total to 0.
    long total = 0;
    // Initialize samples to {0}.
    short samples[512] = {0};
    // Repeat this block while its condition remains true; recheck shared state on each pass.
    while (success) {
        /* API: sf_read_short
         * Documentation: https://libsndfile.github.io/libsndfile/api.html
         * Read at most the requested count of PCM16 samples into the supplied array. Returns the actual count; a short read needs EOF/error classification. Mono samples equal frames.
         */
        // Initialize count to sf_read_short(file, samples, 512).
        long count = sf_read_short(file, samples, 512);
        // Test the condition count == 0. If true, leave the current loop or switch branch.
        if (count == 0) break;
        // Initialize offset to 0.
        long offset = 0;
        // Repeat this block while its condition remains true; recheck shared state on each pass.
        while (offset < count) {
            // API: snd_pcm_writei may accept only part of this block.
            // Initialize written to snd_pcm_writei(pcm, samples + offset, count - offset).
            long written = snd_pcm_writei(pcm, samples + offset, count - offset);
            // Test the condition written < 0.
            if (written < 0) {
                // Test the condition ++recoveries <= 10 && snd_pcm_recover(pcm, (int)(written), 1) >= 0. If true, skip the rest of this pass and check the next loop iteration.
                if (++recoveries <= 10 && snd_pcm_recover(pcm, (int)(written), 1) >= 0) continue;
                // Print the diagnostic or test result for the operator.
                fprintf(stderr, "FAIL: playback: %s\n", snd_strerror((int)(written)));
                // Set success to false.
                success = false;
                // Leave the current loop or switch branch.
                break;
            }
            // Test the condition written == 0.
            if (written == 0) {
                // Set success to false.
                success = false;
                // Leave the current loop or switch branch.
                break;
            }
            // Update offset using += written.
            offset += written;
        }
        // Update total using += offset.
        total += offset;
    }
    // Test the condition sf_error(file) != SF_ERR_NO_ERROR || total != info.frames. If true, set success to false.
    if (sf_error(file) != SF_ERR_NO_ERROR || total != info.frames) success = false;
    // API: snd_pcm_drain waits for the final queued samples before closing output.
    // Test the condition success && snd_pcm_drain(pcm) < 0. If true, set success to false.
    if (success && snd_pcm_drain(pcm) < 0) success = false;
    // Test the condition snd_pcm_close(pcm) < 0. If true, set success to false.
    if (snd_pcm_close(pcm) < 0) success = false;
    // Test the condition sf_close(file) != 0. If true, set success to false.
    if (sf_close(file) != 0) success = false;
    // Test the condition !success.
    if (!success) {
        // Print the diagnostic or test result for the operator.
        fprintf(stderr, "FAIL: playback/read/close was incomplete\n");
        // Return 1 to the caller.
        return 1;
    }
    // Print the diagnostic or test result for the operator.
    printf("PASS: %ld samples submitted. Confirm you heard the expected sound.\n", total);
    // Return 0 to the caller.
    return 0;
}

// Run this standalone test and return success only if its checks pass.
int main(int argc, char** argv) {
    // Test the condition argc == 2 && strcmp(argv[1], "list") == 0. If true, return list_devices() to the caller.
    if (argc == 2 && strcmp(argv[1], "list") == 0) return list_devices();
    // Test the condition (argc == 4 || argc == 5) && strcmp(argv[1], "rec") == 0.
    if ((argc == 4 || argc == 5) && strcmp(argv[1], "rec") == 0) {
        // Initialize end to NULL.
        char* end = NULL;
        // Initialize seconds to strtol(argv[3], &end, 10).
        long seconds = strtol(argv[3], &end, 10);
        // Test the condition *argv[3] == '\0' || *end != '\0' || seconds < 1 || seconds > 60.
        if (*argv[3] == '\0' || *end != '\0' || seconds < 1 || seconds > 60) {
            // Print the diagnostic or test result for the operator.
            fprintf(stderr, "Use a duration from 1 to 60 seconds\n");
            // Return 2 to the caller.
            return 2;
        }
        // Initialize name to "plughw:CARD=HiFiAudio,DEV=0".
        const char* name = "plughw:CARD=HiFiAudio,DEV=0";
        // Test the condition argc == 5. If true, set name to argv[4].
        if (argc == 5) name = argv[4];
        // Return record_file(argv[2], (int)(seconds), name) to the caller.
        return record_file(argv[2], (int)(seconds), name);
    }
    // Test the condition (argc == 3 || argc == 4) && strcmp(argv[1], "play") == 0.
    if ((argc == 3 || argc == 4) && strcmp(argv[1], "play") == 0) {
        // Initialize name to "plughw:CARD=Headphones,DEV=0".
        const char* name = "plughw:CARD=Headphones,DEV=0";
        // Test the condition argc == 4. If true, set name to argv[3].
        if (argc == 4) name = argv[3];
        // Return play_file(argv[2], name) to the caller.
        return play_file(argv[2], name);
    }
    // Call puts with the arguments shown here.
    puts("Usage: AlsaTest list\n       AlsaTest rec NEW.wav SECONDS [PCM]\n       AlsaTest play INPUT.wav [PCM]");
    // Return 2 to the caller.
    return 2;
}

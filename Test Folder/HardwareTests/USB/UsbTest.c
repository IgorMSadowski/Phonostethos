/**
 * UsbTest.c - checks Usb Test with a small repeatable program.
 *
 * CONNECTIONS: The includes below identify the real project APIs/libraries under test. Its Makefile or app/CMakeLists.txt builds this test separately from the production server. Read the neighboring README before running a hardware test.
 *
 * FUNCTIONS:
 * - main(): run this standalone test and return success only if its checks pass.
 */

// API DOCUMENTATION FOR THIS FILE:
// libsndfile: SNDFILE/SF_INFO, WAV open, sample I/O, errors and checked close:
// https://libsndfile.github.io/libsndfile/api.html
// POSIX descriptor open/flags; related read/write/close system calls:
// https://man7.org/linux/man-pages/man2/open.2.html
// These links document external library/OS APIs; project class methods are
// implemented in the corresponding project headers and source files.


// Include C bool, true and false.
#include <stdbool.h>
// Create, sync, reopen and verify one WAV. Existing paths are never overwritten.
// API reference: https://libsndfile.github.io/libsndfile/api.html
// Include libsndfile WAV handles, format descriptors and PCM read/write APIs.
#include <sndfile.h>
// Include the sys/vfs.h declarations used by this source file.
#include <sys/vfs.h>
// Include descriptor open flags such as O_CLOEXEC and exclusive creation.
#include <fcntl.h>
// Include POSIX descriptor read/write/close and synchronization calls.
#include <unistd.h>
// Include trigonometric functions and floating-point magnitude calculations.
#include <math.h>
// Include printf/fprintf/puts console diagnostics.
#include <stdio.h>
// Include memory/string copying, comparisons and strerror diagnostics.
#include <string.h>
// Include numeric limits used when validating inputs.
#include <limits.h>

// Run this standalone test and return success only if its checks pass.
int main(int argc, char** argv) {
    // Test the condition argc < 2 || argc > 3 || (argc == 3 && strcmp(argv[2], "--local") != 0).
    if (argc < 2 || argc > 3 || (argc == 3 && strcmp(argv[2], "--local") != 0)) {
        // Call puts with the arguments shown here.
        puts("Usage: UsbTest NEW_FILE.wav [--local]");
        // Call puts with the arguments shown here.
        puts("Default: require a mounted FAT filesystem. --local skips that hardware check.");
        // Return 2 to the caller.
        return 2;
    }
    // Test the condition argc == 2.
    if (argc == 2) {
        // Initialize parent to ".".
        char parent[PATH_MAX] = ".";
        // Initialize separator to strrchr(argv[1], '/').
        const char* separator = strrchr(argv[1], '/');
        // Test the condition separator != NULL.
        if (separator != NULL) {
            // Initialize length to (size_t)(separator - argv[1]) + 1.
            size_t length = (size_t)(separator - argv[1]) + 1;
            // Test the condition length >= sizeof(parent). If true, return 2 to the caller.
            if (length >= sizeof(parent)) return 2;
            // Call memcpy with the arguments shown here.
            memcpy(parent, argv[1], length);
            // Set parent[length] to '\0'.
            parent[length] = '\0';
        }
        // Group the related fields in one plain data record.
        struct statfs filesystem = {0};
        // Test the condition statfs(parent, &filesystem) != 0.
        if (statfs(parent, &filesystem) != 0) {
            // Call perror with the arguments shown here.
            perror("FAIL: statfs");
            // Return 1 to the caller.
            return 1;
        }
        // Linux MSDOS_SUPER_MAGIC: FAT family.
        if (filesystem.f_type != 0x4d44) {
            // Print the diagnostic or test result for the operator.
            fprintf(stderr, "FAIL: %s is not on a FAT filesystem; check the USB mount\n", parent);
            // Return 1 to the caller.
            return 1;
        }
        // Call puts with the arguments shown here.
        puts("FAT mount detected (this value alone does not distinguish FAT32 from FAT16).");
    }
    // Test the condition argc == 3. If true, call puts with the arguments shown here.
    if (argc == 3) puts("LOCAL MODE: WAV library check only; USB hardware is not tested.");
    // API: open + O_EXCL creates a new file and refuses to replace an existing one.
    // Initialize fd to open(argv[1], O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600).
    int fd = open(argv[1], O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    // Test the condition fd < 0.
    if (fd < 0) {
        // Call perror with the arguments shown here.
        perror("FAIL: create WAV");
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
    /* API: sf_open_fd(fd, SFM_WRITE, &info, SF_FALSE)
     * Documentation: https://libsndfile.github.io/libsndfile/api.html
     * libsndfile writes a valid WAV header. SF_FALSE keeps our POSIX descriptor
     * open after sf_close so we can explicitly check fsync after finalization.
     */
    // Initialize file to sf_open_fd(fd, SFM_WRITE, &info, SF_FALSE).
    SNDFILE* file = sf_open_fd(fd, SFM_WRITE, &info, SF_FALSE);
    // Test the condition file == NULL.
    if (file == NULL) {
        // Print the diagnostic or test result for the operator.
        fprintf(stderr, "FAIL: sf_open_fd: %s\n", sf_strerror(NULL));
        // Call close with the arguments shown here.
        close(fd);
        // Return 1 to the caller.
        return 1;
    }
    // Declare samples for this operation.
    short samples[8000];
    // Visit the specified items/indexes in order.
    for (int i = 0; i < 8000; i++) {
        // Set samples[i] to (short)(4096 * sin(2 * 3.14159265358979323846 * 500 * i / 8000)).
        samples[i] = (short)(4096 * sin(2 * 3.14159265358979323846 * 500 * i / 8000));
    }
    // API: sf_write_short returns the number of samples actually written.
    // Initialize success to sf_write_short(file, samples, 8000) == 8000.
    bool success = sf_write_short(file, samples, 8000) == 8000;
    /* API: sf_write_sync
     * Documentation: https://libsndfile.github.io/libsndfile/api.html
     * Ask libsndfile to flush pending writes. This function returns void, so check sf_error and the subsequent checked close/synchronization results too.
     */
    // Force writes and then check the library's error state.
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
    // Also finalize the WAV header.
    if (sf_close(file) != 0) success = false;
    /* API: fsync
     * Documentation: https://man7.org/linux/man-pages/man2/fsync.2.html
     * Synchronize this open file descriptor and report 0 or -1 with errno. FileIO checks it before reporting successful recording finalization.
     */
    // Include the finalized header in the sync.
    if (fsync(fd) != 0) success = false;
    // Test the condition close(fd) != 0. If true, set success to false.
    if (close(fd) != 0) success = false;
    // Test the condition !success.
    if (!success) {
        // Print the diagnostic or test result for the operator.
        fprintf(stderr, "FAIL: writing/syncing/closing WAV\n");
        // Return 1 to the caller.
        return 1;
    }
    // Set info to (SF_INFO){0}.
    info = (SF_INFO){0};
    // Set file to sf_open(argv[1], SFM_READ, &info).
    file = sf_open(argv[1], SFM_READ, &info);
    // Test the condition file == NULL.
    if (file == NULL) {
        // Print the diagnostic or test result for the operator.
        fprintf(stderr, "FAIL: reopen WAV: %s\n", sf_strerror(NULL));
        // Return 1 to the caller.
        return 1;
    }
    // Declare readback for this operation.
    short readback[8000];
    // Test the condition info.frames != 8000 || info.samplerate != 8000 || info.channels != 1 ||.
    // Complete this expression or declaration.
    if (info.frames != 8000 || info.samplerate != 8000 || info.channels != 1 ||
        (info.format & SF_FORMAT_SUBMASK) != SF_FORMAT_PCM_16) success = false;
    // API: sf_read_short reads PCM samples; compare them with the originals.
    // Test the condition sf_read_short(file, readback, 8000) != 8000. If true, set success to false.
    if (sf_read_short(file, readback, 8000) != 8000) success = false;
    // Test the condition success.
    if (success) {
        // Visit the specified items/indexes in order.
        for (int i = 0; i < 8000; i++) {
            // Test the condition readback[i] != samples[i]. If true, set success to false.
            if (readback[i] != samples[i]) success = false;
        }
    }
    // Test the condition sf_close(file) != 0. If true, set success to false.
    if (sf_close(file) != 0) success = false;
    // Test the condition !success.
    if (!success) {
        // Print the diagnostic or test result for the operator.
        fprintf(stderr, "FAIL: WAV metadata, samples or read-close result differ\n");
        // Return 1 to the caller.
        return 1;
    }
    // Print the diagnostic or test result for the operator.
    printf("PASS: 8000 samples written/read exactly; 8 kHz mono PCM16, 1 second\nKept test file: %s\n", argv[1]);
    // Return 0 to the caller.
    return 0;
}

/**
 * LedTest.c - checks Led Test with a small repeatable program.
 *
 * CONNECTIONS: 
 * The includes below identify the real project APIs/libraries under test. 
 * Its Makefile or app/CMakeLists.txt builds this test separately from the production server. 
 * Read the neighboring README before running a hardware test.
 *
 * FUNCTIONS:
 * - stop_test(): stop test.
 * - main(): run this standalone test and return success only if its checks pass.
 */

// API DOCUMENTATION FOR THIS FILE:
// POSIX descriptor open/flags; related read/write/close system calls:
// https://man7.org/linux/man-pages/man2/open.2.html
// These links document external library/OS APIs; project class methods are
// implemented in the corresponding project headers and source files.


// Include C bool, true and false.
#include <stdbool.h>
// Test the character-device mask interface and inspect the actual LEDs by eye.
// Include descriptor open flags such as O_CLOEXEC and exclusive creation.
#include <fcntl.h>
// Include POSIX descriptor read/write/close and synchronization calls.
#include <unistd.h>
// Include the signal.h declarations used by this source file.
#include <signal.h>
// Include fixed-width PCM and protocol integer types.
#include <stdint.h>
// Include printf/fprintf/puts console diagnostics.
#include <stdio.h>
// Include memory/string copying, comparisons and strerror diagnostics.
#include <string.h>
// Include nanosleep() for the one-second LED display.
#include <time.h>

// Complete this expression or declaration.
static volatile sig_atomic_t interrupted = 0;
static void stop_test(int) { interrupted = 1; }

// Run this standalone test and return success only if its checks pass.
int main(int argc, char** argv) {
    // Test the condition argc > 2 || (argc == 2 && strcmp(argv[1], "--help") == 0).
    if (argc > 2 || (argc == 2 && strcmp(argv[1], "--help") == 0)) {
        // Call puts with the arguments shown here.
        puts("Usage: LedTest [/dev/phonostethos_leds]\nObserve each LED; Ctrl+C turns all off and exits.");
        // Return 2 to the caller.
        return 2;
    }
    // Initialize path to "/dev/phonostethos_leds".
    const char* path = "/dev/phonostethos_leds";
    // Test the condition argc == 2. If true, set path to argv[1].
    if (argc == 2) path = argv[1];
    // API: open obtains a descriptor for the existing kernel character device.
    // Initialize fd to open(path, O_WRONLY | O_CLOEXEC).
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    // Test the condition fd < 0.
    if (fd < 0) {
        // Call perror with the arguments shown here.
        perror("FAIL: open LED device");
        // Return 1 to the caller.
        return 1;
    }
    /* API: signal
     * Documentation: https://man7.org/linux/man-pages/man2/signal.2.html
     * Register the SIGINT/SIGTERM service-stop callback. The callback only requests stop; ordinary code performs worker/resource teardown.
     */
    // Call signal with the arguments shown here.
    signal(SIGINT, stop_test);
    // Call signal with the arguments shown here.
    signal(SIGTERM, stop_test);
    // Initialize masks to {0x01, 0x02, 0x04, 0x08, 0x0f, 0x00}.
    uint8_t masks[6] = {0x01, 0x02, 0x04, 0x08, 0x0f, 0x00};
    // Initialize expected to {"HEART (GPIO17)", "LUNG (GPIO27)", "GENERAL (GPIO24)".
    const char* expected[6] = {"HEART (GPIO17)", "LUNG (GPIO27)", "GENERAL (GPIO24)",
                               // Complete this expression or declaration.
                               "RECORDING (GPIO22)", "ALL FOUR", "ALL OFF"};
    // Initialize success to true.
    bool success = true;
    // Visit the specified items/indexes in order.
    for (int i = 0; i < 6 && !interrupted; i++) {
        // Print the diagnostic or test result for the operator.
        printf("Mask 0x%02x: expect %s\n", masks[i], expected[i]);
        // Call fflush with the arguments shown here.
        fflush(stdout);
        /* API: write(fd, &mask, 1)
         * Documentation: https://man7.org/linux/man-pages/man2/write.2.html
         * Send one BINARY mask byte. This is not the text "01" or "1".
         * Each write replaces the complete state of all four LEDs.
         */
        // Test the condition write(fd, &masks[i], 1) != 1.
        if (write(fd, &masks[i], 1) != 1) {
            // Call perror with the arguments shown here.
            perror("FAIL: LED write");
            // Set success to false.
            success = false;
            // Leave the current loop or switch branch.
            break;
        }
        // Show this mask for one second or until the stop signal.
        const struct timespec pause = {1, 0};
        nanosleep(&pause, NULL);
    }
    // Initialize off to 0.
    uint8_t off = 0;
    // Test the condition write(fd, &off, 1) != 1. If true, set success to false.
    if (write(fd, &off, 1) != 1) success = false;
    // Test the condition close(fd) != 0. If true, set success to false.
    if (close(fd) != 0) success = false;
    // Test the condition !success. If true, return 1 to the caller.
    if (!success) return 1;
    // Test the condition interrupted.
    if (interrupted) {
        // Call puts with the arguments shown here.
        puts("INCOMPLETE: interrupted; all-off mask submitted");
        // Return 3 to the caller.
        return 3;
    }
    // Call puts with the arguments shown here.
    puts("PASS: mask write/close calls accepted; VISUAL RESULT still requires your observation.");
    // Call puts with the arguments shown here.
    puts("The driver has no electrical feedback and cannot detect a disconnected LED.");
    // Return 0 to the caller.
    return 0;
}

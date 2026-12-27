/**
 * LedTest.c - standalone hardware test for the PhonoStethos LED driver.
 *
 * Opens /dev/phonostethos_leds and sends six binary LED masks, one per second.
 * The driver maps the bits to GPIO17, GPIO27, GPIO24 and GPIO22.
 * The program checks open(), write() and close(); the operator observes the LEDs.
 * Ctrl+C requests an early stop and the test attempts to turn every LED off.
 *
 * stop_test(): mark the test as interrupted when SIGINT or SIGTERM arrives.
 * main(): open the device, send the masks, clean up and return the test status.
 */

// bool, true and false for the test result.
#include <stdbool.h>
// open() and file access flags.
#include <fcntl.h>
// POSIX write() and close().
#include <unistd.h>
// signal(), SIGINT, SIGTERM and sig_atomic_t.
#include <signal.h>
// uint8_t for one-byte LED masks.
#include <stdint.h>
// printf(), puts(), perror(), fflush() and stdout.
#include <stdio.h>
// strcmp() for checking the command-line arguments.
#include <string.h>
// struct timespec and nanosleep() for the display interval.
#include <time.h>

// Signal-safe flag: volatile makes ordinary code observe signal-handler updates.
// sig_atomic_t supports atomic access between the signal handler and main().
static volatile sig_atomic_t interrupted = 0;
// Signal handler. Its int argument is the signal number, which is not used here.
static void stop_test(int) { interrupted = 1; }

// argc counts the command-line arguments; argv contains their strings.
int main(int argc, char** argv) {
    // Accept zero or one extra argument; --help displays usage.
    if (argc > 2 || (argc == 2 && strcmp(argv[1], "--help") == 0)) {
        // puts() prints a string followed by a newline.
        puts("Usage: LedTest [/dev/phonostethos_leds]\nObserve each LED; Ctrl+C turns all off and exits.");
        // Usage or invalid argument status.
        return 2;
    }
    // Default device path. argv[1] can override it for a different test target.
    const char* path = "/dev/phonostethos_leds";
    if (argc == 2) path = argv[1];

    /* API: open(path, flags)
     * Documentation: https://man7.org/linux/man-pages/man2/open.2.html
     * Open the device and return its file descriptor, or -1 on failure.
     * O_WRONLY requests write-only access. O_CLOEXEC closes the descriptor
     * automatically if the process executes another program with exec().
     */
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0) {
        // perror() prints the supplied message and the reason stored in errno.
        perror("FAIL: open LED device");
        return 1;
    }

    /* API: signal(signal_number, handler)
     * Documentation: https://man7.org/linux/man-pages/man2/signal.2.html
     * Register stop_test as the handler for Ctrl+C (SIGINT) and SIGTERM.
     * The handler sets interrupted; main() performs the final write and close.
     */
    signal(SIGINT, stop_test);
    signal(SIGTERM, stop_test);

    // Test each LED individually, then all four on, then all four off.
    uint8_t masks[6] = {0x01, 0x02, 0x04, 0x08, 0x0f, 0x00};
    // Descriptions corresponding to the masks in the same order.
    const char* expected[6] = {"HEART (GPIO17)", "LUNG (GPIO27)", "GENERAL (GPIO24)",
                               "RECORDING (GPIO22)", "ALL FOUR", "ALL OFF"};
    // Assume success until an operation fails.
    bool success = true;
    // Iterate through six masks, stopping if a signal was received.
    for (int i = 0; i < 6 && !interrupted; i++) {
        // %02x prints two hexadecimal digits; %s prints the expected LED state.
        printf("Mask 0x%02x: expect %s\n", masks[i], expected[i]);
        // Flush the standard output so the message is shown immediately.
        fflush(stdout);

        /* API: write(fd, buffer, byte_count)
         * Documentation: https://man7.org/linux/man-pages/man2/write.2.html
         * Send one binary byte from the address of masks[i] to the LED device.
         * Returns the number of bytes accepted, or -1 on error.
         * Each write replaces the complete state of all four LEDs.
         */
        if (write(fd, &masks[i], 1) != 1) {
            perror("FAIL: LED write");
            // Record the failure and leave the loop for cleanup.
            success = false;
            break;
        }

        /* API: nanosleep(&duration, remaining)
         * Documentation: https://man7.org/linux/man-pages/man2/nanosleep.2.html
         * timespec contains seconds and nanoseconds. {1, 0} is one second.
         * NULL means we do not request the remaining time if a signal interrupts the sleep.
         */
        const struct timespec pause = {1, 0};
        nanosleep(&pause, NULL);
    }

    // Always attempt to switch all LEDs off before closing the device.
    uint8_t off = 0;
    if (write(fd, &off, 1) != 1) success = false;

    /* API: close(fd)
     * Documentation: https://man7.org/linux/man-pages/man2/close.2.html
     * Release the file descriptor; returns 0 on success or -1 on failure.
     * The kernel calls led_release() when the last reference is released.
     */
    if (close(fd) != 0) success = false;
    // Report failure before considering the interrupted or successful result.
    if (!success) return 1;
    if (interrupted) {
        puts("INCOMPLETE: interrupted; all-off mask submitted");
        return 3;
    }
    // PASS covers accepted system calls. The operator must verify the physical LEDs.
    puts("PASS: mask write/close calls accepted; VISUAL RESULT still requires your observation.");
    puts("The driver has no electrical feedback and cannot detect a disconnected LED.");
    return 0;
}

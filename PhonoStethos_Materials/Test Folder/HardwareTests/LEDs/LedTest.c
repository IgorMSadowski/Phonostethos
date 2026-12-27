/**
 * LedTest.c - test the four PhonoStethos LEDs using the character device.
 * Sends six masks in sequence and checks that each write succeeds.
 * Observe the LEDs to verify the actual hardware.
 */

// open() and O_WRONLY.
#include <fcntl.h>
// write(), sleep() and close().
#include <unistd.h>
// uint8_t for one-byte LED masks.
#include <stdint.h>
// printf() and perror().
#include <stdio.h>

int main(void) {
    /* API: open(path, flags)
     * https://man7.org/linux/man-pages/man2/open.2.html
     * Open the device for writing. Returns a file descriptor or -1 on error.
     */
    int fd = open("/dev/phonostethos_leds", O_WRONLY);
    if (fd < 0) {
        perror("FAIL: open LED device");
        return 1;
    }

    // Test Heart, Lung, General, Recording, all on and all off.
    const uint8_t masks[6] = {0x01, 0x02, 0x04, 0x08, 0x0F, 0x00};
    const char *expected[6] = {"HEART", "LUNG", "GENERAL", "RECORDING", "ALL ON", "ALL OFF"};

    for (int i = 0; i < 6; i++) {
        printf("Mask 0x%02X: %s\n", masks[i], expected[i]);

        /* API: write(fd, buffer, byte_count)
         * https://man7.org/linux/man-pages/man2/write.2.html
         * Send one binary mask byte. Returns the number of bytes written or -1.
         */
        if (write(fd, &masks[i], 1) != 1) {
            perror("FAIL: LED write");
            // Attempt to turn all LEDs off before closing the device.
            if (write(fd, &masks[5], 1) != 1) perror("FAIL: turn LEDs off");
            close(fd);
            return 1;
        }

        // sleep(seconds) waits one second to observe the current LED state.
        sleep(1);
    }

    /* API: close(fd)
     * https://man7.org/linux/man-pages/man2/close.2.html
     * Release the file descriptor. Returns 0 on success or -1 on error.
     */
    if (close(fd) != 0) {
        perror("FAIL: close LED device");
        return 1;
    }

    // The operator verifies the physical LEDs.
    printf("PASS: all LED masks accepted\n");
    return 0;
}

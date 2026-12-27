/**
 * LedDriver.cpp
 *
 * Implements the LedDriver class declared in LedDriver.h.
 * The SystemController sends a complete LED mask using writeByte().
 * Linux forwards that byte to led_write() in phonostethos_leds.c.
 *
 * openDriver()  - Opens the character device.
 * closeDriver() - Switches off the LEDs and closes the device.
 * writeByte()   - Sends the LED mask and checks the write result.
 */

// Declaration of the LedDriver class.
#include "phonostethos/LedDriver.h"

// errno: error number set when a system call fails.
#include <cerrno>
// strerror(): converts an error number into readable text.
#include <cstring>
// open() and file access flags.
#include <fcntl.h>
// cerr: prints error messages.
#include <iostream>
// write() and close() system calls.
#include <unistd.h>

using namespace std;

// Copy the device path into the object's path_ member.
LedDriver::LedDriver(const std::string& path) : path_(path) {}

// Close the device when this object is destroyed.
LedDriver::~LedDriver() { closeDriver(); }

bool LedDriver::openDriver() {
    /* API: open()
     * https://man7.org/linux/man-pages/man2/open.2.html
     *
     * open(path, flags) opens a file or device and returns its file
     * descriptor (a non-negative integer). Returns -1 on failure.
     * O_WRONLY opens the device for writing only.
     * O_CLOEXEC closes the descriptor if the process launches another
     * program through exec().
     */

    // Open the character device and save its file descriptor.
    fd_ = ::open(path_.c_str(), O_WRONLY | O_CLOEXEC);

    // A non-negative descriptor means the device opened successfully.
    if (fd_ >= 0) {
        return true;
    }

    // strerror(errno) describes the error returned by Linux.
    cerr << "LED driver " << path_ << ": " << strerror(errno) << '\n';
    return false;
}

void LedDriver::closeDriver() {
    // Only close a device that was opened successfully.
    if (fd_ >= 0) {
        // Mask 0 switches off all four LEDs. Ignore the result during shutdown.
        (void)writeByte(0);

        /* API: close()
         * https://man7.org/linux/man-pages/man2/close.2.html
         *
         * close(fd) releases the file descriptor.
         * Returns 0 on success or -1 on failure.
         */

        // Release the LED device descriptor.
        ::close(fd_);

        // Mark the device as closed.
        fd_ = -1;
    }
}

bool LedDriver::writeByte(std::uint8_t mask) {
    // A closed device cannot receive an LED mask.
    if (fd_ < 0) {
        return false;
    }

    /* API: write()
     * https://man7.org/linux/man-pages/man2/write.2.html
     *
     * write(fd, buffer, count) sends count bytes from the buffer
     * to the open device. It returns the number of bytes written,
     * or -1 on error. Here the buffer holds exactly one uint8_t.
     * &mask passes its memory address to the kernel.
     */

    // Send one mask byte to the device.
    const auto count = ::write(fd_, &mask, sizeof(mask));

    // The kernel must report exactly one byte written.
    if (count != static_cast<ssize_t>(sizeof(mask))) {
        cerr << "write " << path_ << ": ";

        // A negative count is a Linux error; a smaller count is a short write.
        if (count < 0) {
            cerr << strerror(errno);
        } else {
            cerr << "short write";
        }

        cerr << '\n';
        return false;
    }

    return true;
}

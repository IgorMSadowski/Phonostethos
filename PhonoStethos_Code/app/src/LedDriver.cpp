/**
 * LedDriver.cpp - wraps the LED character-device descriptor in user space.
 *
 * CONNECTIONS: LedDriver.h declares the wrapper; LedDriver.cpp checks open/write/close. SystemController writes a complete mask. kernel-driver/phonostethos_leds.c maps its four bits to the four fixed GPIO outputs; there is no physical LED feedback.
 *
 * FUNCTIONS:
 * Main methods are listed first; private helpers are implemented at the end.
 * - LedDriver(): connect the owned resources/references used by this class.
 * - ~LedDriver(): release this object's resources after its users have stopped.
 * - openDriver(): open the LED character device and report whether access succeeded.
 * - closeDriver(): turn the LEDs off and release the user-space device descriptor.
 * - writeByte(): send one complete four-bit LED mask and check the returned byte count.
 */

// API DOCUMENTATION FOR THIS FILE:
// POSIX descriptor open/flags; related read/write/close system calls:
// https://man7.org/linux/man-pages/man2/open.2.html
// These links document external library/OS APIs; project class methods are
// implemented in the corresponding project headers and source files.


// Include the LedDriver class/types used here; wraps the LED character-device descriptor in user space.
#include "phonostethos/LedDriver.h"

// Include errno and named system-call error codes.
#include <cerrno>
// Include byte copying/comparison and readable system-error strings.
#include <cstring>
// Include descriptor open flags such as O_CLOEXEC and exclusive creation.
#include <fcntl.h>
// Include console diagnostics and test results.
#include <iostream>
// Include POSIX descriptor read/write/close and synchronization calls.
#include <unistd.h>

// Allow the names in this namespace without repeating its prefix.
using namespace std;

// Keep these declarations in the project namespace and avoid global name collisions.
namespace phono_app {

// Store the configured character-device path; openDriver opens it later.
// ==================== OBJECT SETUP ====================

LedDriver::LedDriver(const std::string& path) : path_(path) {}

// Stop the worker and release owned resources during destruction.
LedDriver::~LedDriver() { closeDriver(); }

// Open the LED character device and report whether access succeeded.
// ==================== MAIN METHODS - REPORT ORDER ====================

bool LedDriver::openDriver() {
    /* API: ::open
     * Documentation: https://man7.org/linux/man-pages/man2/open.2.html
     * Open the LED character device for writing. Returns a descriptor or -1.
     * O_CLOEXEC prevents a child program from inheriting the descriptor.
     */
    // Set fd to ::open(path_.c_str(), O_WRONLY | O_CLOEXEC).
    fd_ = ::open(path_.c_str(), O_WRONLY | O_CLOEXEC);
    // Test the condition fd_ >= 0.
    if (fd_ >= 0) {
        // Report success, readiness or an available result to the caller.
        return true;
    }
    // Print the diagnostic or test result for the operator.
    cerr << "LED driver " << path_ << ": " << strerror(errno)
              << '\n';
    // Report failure or no available item to the caller.
    return false;
}

// Turn the LEDs off and release the user-space device descriptor.
void LedDriver::closeDriver() {
    // Test the condition fd_ >= 0.
    if (fd_ >= 0) {
        // Call  with the arguments shown here.
        (void)writeByte(0);
        /* API: ::close
         * Documentation: https://man7.org/linux/man-pages/man2/close.2.html
         * Release a descriptor after its owner has finished using it. Set the stored descriptor to -1 so it cannot be reused accidentally.
         */
        // Release this POSIX descriptor; the owner resets its stored descriptor to -1.
        ::close(fd_);
        // Set fd to -1.
        fd_ = -1;
    }
}

// Send one complete four-bit LED mask and check the returned byte count.
bool LedDriver::writeByte(std::uint8_t mask) {
    // Test the condition fd_ < 0.
    if (fd_ < 0) {
        // Report failure or no available item to the caller.
        return false;
    }
    /* API: ::write
     * Documentation: https://man7.org/linux/man-pages/man2/write.2.html
     * Copy the requested bytes to the open descriptor. Check the returned count. For the LED device, write exactly one mask byte.
     */
    // Initialize count to ::write(fd_, &mask, sizeof(mask)).
    const auto count = ::write(fd_, &mask, sizeof(mask));
    // Test the condition count != static_cast<ssize_t>(sizeof(mask)).
    if (count != static_cast<ssize_t>(sizeof(mask))) {
        // Print the diagnostic or test result for the operator.
        cerr << "write " << path_ << ": ";
        // Test the condition count < 0.
        if (count < 0) {
            // Print the diagnostic or test result for the operator.
            cerr << strerror(errno);
        // Follow the alternative path when the previous condition is false.
        } else {
            // Print the diagnostic or test result for the operator.
            cerr << "short write";
        }
        // Print the diagnostic or test result for the operator.
        cerr << '\n';
        // Report failure or no available item to the caller.
        return false;
    }
    // Report success, readiness or an available result to the caller.
    return true;
}


}

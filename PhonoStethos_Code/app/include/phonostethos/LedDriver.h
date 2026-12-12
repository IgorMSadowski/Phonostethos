/**
 * LedDriver.h - wraps the LED character-device descriptor in user space.
 *
 * CONNECTIONS: LedDriver.h declares the wrapper; LedDriver.cpp checks open/write/close. SystemController writes a complete mask. kernel-driver/phonostethos_leds.c maps its four bits to the four fixed GPIO outputs; there is no physical LED feedback.
 *
 * FUNCTIONS:
 * - LedDriver(): connect the owned resources/references used by this class.
 * - openDriver(): open the LED character device and report whether access succeeded.
 * - closeDriver(): turn the LEDs off and release the user-space device descriptor.
 * - writeByte(): send one complete four-bit LED mask and check the returned byte count.
 */



// Compile these declarations once per translation unit, even if included repeatedly.
#pragma once

// Include integer types with exact bit widths used by PCM and the binary protocol.
#include <cstdint>
// Include owned filenames, device paths and diagnostic text.
#include <string>

// Keep these declarations in the project namespace and avoid global name collisions.
namespace phono_app {
// Declare LedDriver and its related operations/state.
class LedDriver {
// The class operations callable by other code.
public:
    // Connect the owned resources/references used by this class.
    explicit LedDriver(const std::string& path);

    // Open the LED character device and report whether access succeeded.
    bool openDriver();
    // Turn the LEDs off and release the user-space device descriptor.
    void closeDriver();
    // Send one complete four-bit LED mask and check the returned byte count.
    bool writeByte(std::uint8_t mask);

    ~LedDriver();

// Internal helpers and state used by this class.
private:
    // Declare path for this class instance.
    std::string path_;
    // Initialize fd to -1.
    int fd_ = -1;
};
}

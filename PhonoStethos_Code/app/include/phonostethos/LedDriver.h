/**
 * LedDriver.h
 *
 * Declares the user-space LED driver class.
 * SystemController uses this class to send LED masks to the kernel
 * device /dev/phonostethos_leds.
 */

#pragma once

// Fixed-width integer types, including uint8_t.
#include <cstdint>
// Device path stored as a string.
#include <string>

class LedDriver {
public:
    // Store the device path.
    LedDriver(const std::string& path);

    // Open the LED device for writing.
    bool openDriver();

    // Switch off the LEDs and close the device.
    void closeDriver();

    // Send one byte containing the LED mask.
    bool writeByte(std::uint8_t mask);

    // Close the device when the object is destroyed.
    ~LedDriver();

private:
    // Path to the character device.
    std::string path_;

    // File descriptor: -1 means the device is not open.
    int fd_ = -1;
};

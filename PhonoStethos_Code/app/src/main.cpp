/**
 * main.cpp - Entry point for the Raspberry Pi server.
 *
 * Connections:
 * RuntimeTypes.h declares Options and running; this file defines the running flag.
 * SystemController.h exposes the controller that starts and coordinates the workers.
 *
 * Functions and data:
 * - handle_signal(): request shutdown through the running flag on SIGINT or SIGTERM.
 * - parse_options(): read and validate command-line startup settings.
 * - main(): initialize the system, run Main and return the exit status.
 */

// Implements th_Main: validation, worker coordination, authoritative state and LED masks.
#include "phonostethos/SystemController.h"

// SIGINT/SIGTERM registration for service teardown.
#include <csignal>
// Console diagnostics.
#include <iostream>

using namespace std;

// Shared flag controlling the server and worker loops.
atomic<bool> running{true};

// Keep these helpers local to this source file.
namespace {
/* API: signal
 * Documentation: https://man7.org/linux/man-pages/man2/signal.2.html
 * Register the SIGINT/SIGTERM service-stop callback. The callback only requests stop; ordinary code performs worker/resource teardown.
 */
// Request shutdown by clearing the shared running flag.
void handle_signal(int) { running.store(false); }

// Read and validate the startup command-line options.
bool parse_options(int argc, char** argv, Options& options, bool& show_help) {
    for (int i = 1; i < argc; ++i) {
        const string arg = argv[i];
        // Handle the help option.
        if (arg == "--help") {
            show_help = true;
            cout << "Usage: phonostethos-server [--bind IPv4] [--port PORT] "
                         "[--capture-pcm NAME] [--playback-pcm NAME] "
                         "[--storage PATH] [--led-device PATH] "

                         "[--allow-unmounted-storage]\n";
            return false;
        }
        // Allow the storage directory during standalone testing.
        if (arg == "--allow-unmounted-storage") {
            options.require_mounted_storage = false;
            continue;
        }
        // Check whether the option has a following argument.
        if (i + 1 >= argc) {
            cerr << "Missing value for " << arg << '\n';
            return false;
        }

        const string value = argv[++i];

        if (arg == "--bind") {
            options.bind_address = value;

        } else if (arg == "--capture-pcm") {
            options.capture_pcm = value;

        } else if (arg == "--playback-pcm") {
            options.playback_pcm = value;

        } else if (arg == "--storage") {
            options.storage = value;

        } else if (arg == "--led-device") {
            options.led_device = value;

        } else if (arg == "--port") {
            // Read decimal digits explicitly. Check the range after each digit
            // so even a very long argument cannot overflow the accumulator.
            // TCP server port.
            unsigned port = 0;
            // Reject an empty value.
            if (value.empty()) {
                cerr << "Missing port number\n";
                return false;
            }
            for (char digit : value) {
                // Reject characters outside the decimal digit range.
                if (digit < '0' || digit > '9') {
                    cerr << "Invalid port: " << value << '\n';
                    return false;
                }

                port = port * 10 + (digit - '0');
                // Reject values outside the TCP port range.
                if (port > 65535) {
                    cerr << "Invalid port: " << value << '\n';
                    return false;
                }
            }
            // Reject TCP port zero.
            if (port == 0) {
                cerr << "Port must be between 1 and 65535\n";
                return false;
            }

            options.port = static_cast<uint16_t>(port);

        } else {
            cerr << "Unknown option: " << arg << '\n';
            return false;
        }
    }
    return true;
}
}

// Start the program and hand execution to the application controller or GUI framework.
int main(int argc, char** argv) {
    // Server configuration.
    Options options;

    bool show_help = false;
    // Reject an invalid command-line option.
    if (!parse_options(argc, argv, options, show_help)) {
        // Display the available command-line options.
        if (show_help) {
            return 0;
        }
        return 2;
    }
    // Register a signal handler for graceful shutdown.
    signal(SIGINT, handle_signal);
    // Register a signal handler for graceful shutdown.
    signal(SIGTERM, handle_signal);

    SystemController runtime(options);
    // Check whether the controller could initialize.
    if (!runtime.initSystem()) {
        return 1;
    }
    // Enter the Main event loop.
    runtime.run();
    return 0;
}

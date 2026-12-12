/**
 * main.cpp - starts the server executable.
 *
 * CONNECTIONS: The server creates SystemController from runtime options and runs th_Main; the GUI runner starts MyApplication, which embeds the Flutter view and executes lib/main.dart.
 *
 * FUNCTIONS:
 * - handle_signal(): request a service stop through the shared running flag.
 * - parse_options(): read command-line options and reject invalid values before startup.
 * - main(): start the program and hand execution to the application controller or GUI framework.
 * - runtime(): runtime.
 */



// Include the SystemController class/types used here; implements th_Main: validation, worker coordination, authoritative state and LED masks.
#include "phonostethos/SystemController.h"

// Include SIGINT/SIGTERM registration for service teardown.
#include <csignal>
// Include console diagnostics and test results.
#include <iostream>

// Allow the names in this namespace without repeating its prefix.
using namespace std;

// Keep these declarations in the project namespace and avoid global name collisions.
namespace phono_app {
// Declare running for this operation.
atomic<bool> running{true};
}

// Keep these declarations in the project namespace and avoid global name collisions.
namespace {
/* API: signal
 * Documentation: https://man7.org/linux/man-pages/man2/signal.2.html
 * Register the SIGINT/SIGTERM service-stop callback. The callback only requests stop; ordinary code performs worker/resource teardown.
 */
// Publish the new shared void handle signal(int) { phono app::running value atomically.
void handle_signal(int) { phono_app::running.store(false); }

// Declare show help for this operation.
bool parse_options(int argc, char** argv, phono_app::Options& options, bool& show_help) {
    // Visit the specified items/indexes in order.
    for (int i = 1; i < argc; ++i) {
        // Initialize arg to argv[i].
        const string arg = argv[i];
        // Test the condition arg == "--help".
        if (arg == "--help") {
            // Set show help to true.
            show_help = true;
            // Print the diagnostic or test result for the operator.
            cout << "Usage: phonostethos-server [--bind IPv4] [--port PORT] "
                         "[--capture-pcm NAME] [--playback-pcm NAME] "
                         "[--storage PATH] [--led-device PATH] "
                         // Complete this expression or declaration.
                         "[--allow-unmounted-storage]\n";
            // Report failure or no available item to the caller.
            return false;
        }
        // Test the condition arg == "--allow-unmounted-storage".
        if (arg == "--allow-unmounted-storage") {
            // Set options.require mounted storage to false.
            options.require_mounted_storage = false;
            // Skip the rest of this pass and check the next loop iteration.
            continue;
        }
        // Test the condition i + 1 >= argc.
        if (i + 1 >= argc) {
            // Print the diagnostic or test result for the operator.
            cerr << "Missing value for " << arg << '\n';
            // Report failure or no available item to the caller.
            return false;
        }
        // Initialize value to argv[++i].
        const string value = argv[++i];
        // Test the condition arg == "--bind".
        if (arg == "--bind") {
            // Set options.bind address to value.
            options.bind_address = value;
        // Follow the alternative path when the previous condition is false.
        } else if (arg == "--capture-pcm") {
            // Set options.capture pcm to value.
            options.capture_pcm = value;
        // Follow the alternative path when the previous condition is false.
        } else if (arg == "--playback-pcm") {
            // Set options.playback pcm to value.
            options.playback_pcm = value;
        // Follow the alternative path when the previous condition is false.
        } else if (arg == "--storage") {
            // Set options.storage to value.
            options.storage = value;
        // Follow the alternative path when the previous condition is false.
        } else if (arg == "--led-device") {
            // Set options.led device to value.
            options.led_device = value;
        // Follow the alternative path when the previous condition is false.
        } else if (arg == "--port") {
            // Read decimal digits explicitly. Check the range after each digit
            // so even a very long argument cannot overflow the accumulator.
            // Initialize port to 0.
            unsigned port = 0;
            // Test the condition value.empty().
            if (value.empty()) {
                // Print the diagnostic or test result for the operator.
                cerr << "Missing port number\n";
                // Report failure or no available item to the caller.
                return false;
            }
            // Visit the specified items/indexes in order.
            for (char digit : value) {
                // Test the condition digit < '0' || digit > '9'.
                if (digit < '0' || digit > '9') {
                    // Print the diagnostic or test result for the operator.
                    cerr << "Invalid port: " << value << '\n';
                    // Report failure or no available item to the caller.
                    return false;
                }
                // Set port to port * 10 + (digit - '0').
                port = port * 10 + (digit - '0');
                // Test the condition port > 65535.
                if (port > 65535) {
                    // Print the diagnostic or test result for the operator.
                    cerr << "Invalid port: " << value << '\n';
                    // Report failure or no available item to the caller.
                    return false;
                }
            }
            // Test the condition port == 0.
            if (port == 0) {
                // Print the diagnostic or test result for the operator.
                cerr << "Port must be between 1 and 65535\n";
                // Report failure or no available item to the caller.
                return false;
            }
            // Set options.port to static_cast<uint16_t>(port).
            options.port = static_cast<uint16_t>(port);
        // Follow the alternative path when the previous condition is false.
        } else {
            // Print the diagnostic or test result for the operator.
            cerr << "Unknown option: " << arg << '\n';
            // Report failure or no available item to the caller.
            return false;
        }
    }
    // Report success, readiness or an available result to the caller.
    return true;
}
}

// Start the program and hand execution to the application controller or GUI framework.
int main(int argc, char** argv) {
    // Declare options for this operation.
    phono_app::Options options;
    // Initialize show help to false.
    bool show_help = false;
    // Test the condition !parse_options(argc, argv, options, show_help).
    if (!parse_options(argc, argv, options, show_help)) {
        // Test the condition show_help.
        if (show_help) {
            // Return 0 to the caller.
            return 0;
        }
        // Return 2 to the caller.
        return 2;
    }
    // Call signal with the arguments shown here.
    signal(SIGINT, handle_signal);
    // Call signal with the arguments shown here.
    signal(SIGTERM, handle_signal);

    phono_app::SystemController runtime(options);
    // Test the condition !runtime.initSystem().
    if (!runtime.initSystem()) {
        // Return 1 to the caller.
        return 1;
    }
    // Call runtime.run with the arguments shown here.
    runtime.run();
    // Return 0 to the caller.
    return 0;
}

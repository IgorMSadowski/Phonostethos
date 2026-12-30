/** Main thread: handles GUI commands, audio status and LEDs. */
#include "phonostethos/SystemController.h"
#include <iostream>
#include <cstdlib>
#include <cstring>
#include <sys/resource.h>
#include <sched.h>
using namespace std;
using namespace phono::protocol;
SystemController::SystemController(const Options& options)
    : led_driver_(options.led_device),
      audio_(options, dsp_processor_, mode_, gain_, error_code_, command_queue_, data_queue_, configuration_mutex_, dropped_telemetry_),
      network_(options, command_queue_, data_queue_) {
    if (pthread_mutex_init(&configuration_mutex_, nullptr) != 0) exit(EXIT_FAILURE);
}
SystemController::~SystemController() {
    stop();
    pthread_mutex_destroy(&configuration_mutex_);
}
bool SystemController::initSystem() {
    // Skip initialization if the server is already ready.
    if (initialized_) {
        return true;
    }
    // Request CPU 0 affinity and SCHED_OTHER priority 0 with nice 0.
    set_main_thread_policy();
    // Detect a missing or inaccessible LED device.
    if (!led_driver_.openDriver()) {
        // Update the shared led error atomically.
        led_error_.store(true);
        cerr << "LED status outputs are unavailable; continuing without LEDs\n";
    }
    update_leds();
    // FFTW planning belongs to startup: no worker may execute an unfinished plan.
    // Check whether FFTW initialization succeeded.
    if (!dsp_processor_.initialize()) {
        cerr << "Cannot prepare the FFTW plan\n";
        // Store the system error atomically.
        set_error(static_cast<uint8_t>(phono::protocol::Error::DspError));
        return false;
    }
    // Check whether the audio thread started.
    if (!audio_.start()) {
        return false;
    }

    // Wait at most five seconds for audio initialization.
    const auto deadline = chrono::steady_clock::now() + chrono::seconds(5);
    // Process worker messages until AudioDSP reports readiness or the deadline expires.
    while (!audio_init_complete_.load() && chrono::steady_clock::now() < deadline) {
        // Message to send through CommandQueue.
        MainMessage message;
        // Wait up to 10 ms for a message from a worker or Network.
        if (command_queue_.dequeue(message, chrono::milliseconds(10))) {
            // Route MainMessage by kind to command handling or worker-result handling.
            processMessage(message);
        }
    }
    // Check whether AudioDSP is available.
    if (!audio_init_complete_.load()) {
        cerr << "Audio initialization did not complete before timeout\n";
        // Store the system error atomically.
        set_error(static_cast<uint8_t>(phono::protocol::Error::MicLost));
    }
    // Start the TCP server thread.
    network_.start();

    initialized_ = true;

    return true;
}

void SystemController::run() {
    while (running.load()) {
        MainMessage message;
        if (command_queue_.dequeue(message, chrono::milliseconds(10))) processMessage(message);
    }
    stop();
}
void SystemController::processMessage(const MainMessage& message) {
    if (message.kind == MessageKind::GUI_COMMAND) processCommand(message.command);
    else handleWorkerResult(message);
}
void SystemController::processCommand(const CommandPacket& request) {
    if (!valid_command_value(request)) {
        publish_command_result(request.cmd_type, Result::Rejected, static_cast<uint8_t>(Error::InvalidArgument));
        return;
    }
    switch (request.cmd_type) {
        case CommandType::SET_MODE: setMode(static_cast<FilterMode>(request.value)); break;
        case CommandType::SET_GAIN: setGain(request.value); break;
        default: break;
    }
}
void SystemController::handleWorkerResult(const MainMessage& message) {
    if (message.result_code == WorkerResultCode::NETWORK_FAILED) {
        set_error(message.error_code);
        running.store(false);
    } else if (message.result_code == WorkerResultCode::CLIENT_CONNECTED) {
        broadcastStatus();
    } else if (message.result_code == WorkerResultCode::AUDIO_READY) {
        audio_ready_.store(message.error_code == 0);
        audio_init_complete_.store(true);
        set_error(message.error_code);
        broadcastStatus();
    }
}
void SystemController::setMode(FilterMode mode) {
    using namespace phono::protocol;

    const auto command = CommandType::SET_MODE;
    // Keep the variables in this block local.
    {
        // Lock this shared object until the local scope ends, including an early return.
        if (pthread_mutex_lock(&configuration_mutex_) != 0) std::exit(EXIT_FAILURE);
        // Update the shared mode atomically.
        mode_.store(static_cast<unsigned>(mode));
        pthread_mutex_unlock(&configuration_mutex_);
    }
    update_leds();
    // Queue the updated state for Network.
    broadcastStatus();
    // Queue the command acknowledgement for the GUI.
    publish_command_result(command, Result::Completed, 0);
}

// Publish a validated gain code; AudioDSP converts it to a multiplier.
void SystemController::setGain(int gain) {
    using namespace phono::protocol;

    const auto command = CommandType::SET_GAIN;
    // Keep the variables in this block local.
    {
        // Lock this shared object until the local scope ends, including an early return.
        if (pthread_mutex_lock(&configuration_mutex_) != 0) std::exit(EXIT_FAILURE);
        // Update the shared gain atomically.
        gain_.store(static_cast<unsigned>(gain));
        pthread_mutex_unlock(&configuration_mutex_);
    }
    // Queue the updated state for Network.
    broadcastStatus();
    // Queue the command acknowledgement for the GUI.
    publish_command_result(command, Result::Completed, 0);
}

void SystemController::stop() {
    if (stopping_) return;
    stopping_ = true;
    audio_.stop();
    network_.stop();
    led_driver_.writeByte(0);
}
void SystemController::broadcastStatus() {
    StatusPacket status;
    status.error_code = static_cast<uint8_t>(error_code_.load());
    if (!status.error_code && led_error_.load()) status.error_code = static_cast<uint8_t>(Error::LedDriverError);
    network_.sendStatus(status);
    State state;
    state.transport = audio_ready_.load() ? Transport::Live : Transport::Error;
    state.filter = static_cast<uint8_t>(mode_.load());
    state.gain = static_cast<uint8_t>(gain_.load());
    state.error_code = status.error_code;
    state.dropped_telemetry = dropped_telemetry_.load();
    network_.queue_control(make_state_packet(state));
}
void SystemController::publish_command_result(CommandType command, Result result, uint32_t detail) {
    network_.queue_control(make_command_result_packet({command, result, detail}));
}
void SystemController::update_leds() {
    const uint8_t masks[] = {0x04, 0x01, 0x02};
    led_error_.store(!led_driver_.writeByte(masks[mode_.load()]));
}
void SystemController::set_error(uint8_t error) { error_code_.store(error); }
void SystemController::set_main_thread_policy() {
    // Main and Network are peers: SCHED_OTHER priority 0, nice 0.
    sched_param normal_priority{};
    /* API: pthread_setschedparam
     * Documentation: https://man7.org/linux/man-pages/man7/pthreads.7.html
     * Request the scheduling policy and sched_priority stored in sched_param. FIFO 80 is AudioDSP. SCHED_OTHER requires priority 0.
     */
    /* API: pthread_self
     * Documentation: https://man7.org/linux/man-pages/man7/pthreads.7.html
     * Return the calling pthread handle, used when setting this worker's affinity or scheduling policy.
     */

    const int policy_error = pthread_setschedparam(pthread_self(), SCHED_OTHER, &normal_priority);
    // Check whether the scheduling policy was applied.
    if (policy_error != 0) cerr << "Cannot set normal scheduling: " << strerror(policy_error) << '\n';
    /* API: setpriority
     * Documentation: https://man7.org/linux/man-pages/man2/setpriority.2.html
     * Set the calling Linux thread's nice value with PRIO_PROCESS and ID 0. Nice 0 is normal SCHED_OTHER weight; it is distinct from FIFO priority 80. Returns 0 or -1 with errno.
     */

    if (setpriority(PRIO_PROCESS, 0, 0) != 0) cerr << "Cannot set nice 0: " << strerror(errno) << '\n';

    cpu_set_t cpus;

    CPU_ZERO(&cpus);

    CPU_SET(0, &cpus);
    const int result =
        /* API: pthread_setaffinity_np
         * Documentation: https://man7.org/linux/man-pages/man3/pthread_setaffinity_np.3.html
         * Ask Linux to run this pthread on the CPUs in cpu_set_t. pthread_self identifies the current worker. Check the returned error number.
         */

        pthread_setaffinity_np(pthread_self(), sizeof(cpus), &cpus);
    if (result != 0) {
        cerr << "Main thread CPU affinity not set: " << strerror(result)
                  << '\n';
    }
}

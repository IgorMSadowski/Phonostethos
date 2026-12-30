/** Main owns shared audio configuration and coordinates the two worker threads. */
#pragma once
#include "phonostethos/AudioEngine.h"
#include "phonostethos/LedDriver.h"
#include "phonostethos/NetworkManager.h"
class SystemController {
public:
    explicit SystemController(const Options& options);
    ~SystemController();
    bool initSystem();
    void run();
    void stop();
    void processCommand(const phono::protocol::CommandPacket& request);
    void handleWorkerResult(const MainMessage& message);
    void setMode(FilterMode mode);
    void setGain(int gain);
    void broadcastStatus();
private:
    atomic<unsigned> mode_{0}, gain_{1}, error_code_{0};
    atomic<bool> led_error_{false}, audio_ready_{false}, audio_init_complete_{false};
    atomic<uint32_t> dropped_telemetry_{0};
    pthread_mutex_t configuration_mutex_{};
    CommandQueue command_queue_;
    DataQueue data_queue_;
    LedDriver led_driver_;
    DspProcessor dsp_processor_;
    AudioEngine audio_;
    NetworkManager network_;
    bool initialized_ = false, stopping_ = false;
    void processMessage(const MainMessage& message);
    void publish_command_result(phono::protocol::CommandType command, phono::protocol::Result result, uint32_t detail);
    void update_leds();
    void set_error(uint8_t error);
    void set_main_thread_policy();
};

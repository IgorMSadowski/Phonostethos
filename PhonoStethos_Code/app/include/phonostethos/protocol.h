/**
 * protocol.h - Binary TCP protocol used by the Raspberry Pi server and Flutter GUI.
 *
 * Connections:
 * protocol.cpp implements the declared functions.
 * NetworkManager uses these functions to decode commands and serialize replies.
 * SystemController uses the command, state and error types.
 * Flutter protocol.dart implements the same packet layouts and gain code mapping.
 *
 * - decode_command() and valid_command_value(): read and validate GUI commands.
 * - gain_multiplier(): obtain the actual amplification factor.
 * - make_*_packet(): build status, state, command result and audio packets.
 */

// Prevent repeated inclusion of this header.
#pragma once

// Fixed-size waveform and spectrum arrays.
#include <array>
// std::size_t for packet sizes.
#include <cstddef>
// Fixed-width integer types for packet fields.
#include <cstdint>
// Variable-length byte arrays for TCP packets.
#include <vector>

// Wire type 0x01 identifies a waveform/FFT frame.
const std::uint8_t DATA = 0x01;
// Wire type 0x02 identifies the fixed five-byte capability frame.
const std::uint8_t STATUS = 0x02;
// Wire type 0x04 identifies authoritative server state.
const std::uint8_t STATE = 0x04;
// Wire type 0x05 identifies a command acknowledgement/result.
const std::uint8_t COMMAND_RESULT = 0x05;
// A framed reply has a one-byte type followed by a four-byte payload length.
const std::size_t HEADER_BYTES = 5;
// Every GUI command has exactly one type byte and four big-endian argument bytes.
const std::size_t COMMAND_BYTES = 5;
// Number of waveform samples in a telemetry packet.
const std::size_t WAVEFORM_SAMPLES = 1024;
// Number of FFT magnitudes in a telemetry packet.
const std::size_t SPECTRUM_SAMPLES = 512;
// Waveform and spectrum payload size in bytes.
const std::size_t DATA_PAYLOAD_BYTES = (WAVEFORM_SAMPLES + SPECTRUM_SAMPLES) * sizeof(float);
// The versioned State payload contains 20 bytes, excluding its five-byte header.
const std::size_t STATE_PAYLOAD_BYTES = 20;
// CommandResult contains eight payload bytes, excluding framing.
const std::size_t COMMAND_RESULT_PAYLOAD_BYTES = 8;
// Reject an oversized payload before retaining/decoding more data.
const std::size_t MAX_PAYLOAD_BYTES = 16384;
// State version 1; the GUI rejects unsupported layouts.
const std::uint8_t PROTOCOL_VERSION = 1;

// SET_GAIN has an unsigned integer value and State stores the gain in one byte.
// The original codes 1..20 already mean 1x..20x. They cannot represent 0.5/0.75/0.8.
// We reserve unused codes 101..103 for those three choices without changing any
// packet layout. They are identifiers, NOT amplification factors of 101x..103x.
// gain_multiplier() below translates them to 0.5f, 0.75f and 0.8f before DSP.
// The GUI uses the same codes but displays the actual multipliers on the slider.
// 0.5x volume.
const std::uint8_t GAIN_HALF = 101;
// 0.75x volume.
const std::uint8_t GAIN_THREE_QUARTERS = 102;
// 0.8x volume.
const std::uint8_t GAIN_FOUR_FIFTHS = 103;

// Command byte values sent by the GUI.
enum CommandType : std::uint8_t {
    // Set the selected filter profile.
    SET_MODE = 1,
    // Set the gain code.
    SET_GAIN = 2,
};

// Audio transport state shared with the GUI.
enum Transport : std::uint8_t {
    // Capture and process microphone audio.
    Live = 0,
    // An operation or audio error has left the system in an error state.
    AudioError = 5,
};

// Outcomes returned to the GUI for a command.
enum Result : std::uint8_t {
    // Command finished successfully.
    Completed = 0,
    // Command accepted; completion will arrive later.
    AcceptedPending = 1,
    // Command rejected before execution.
    Rejected = 2,
    // An accepted operation failed.
    Failed = 3,
};

// Error codes transmitted to the GUI.
enum Error : std::uint8_t {
    // No error.
    None = 0,
    // Microphone capture unavailable.
    MicLost = 3,
    // TCP server or connection error.
    NetworkError = 10,
    // DSP initialization or processing error.
    DspError = 11,
    // Reserved power fault error code.
    PowerFault = 12,
    // Invalid protocol data.
    ProtocolError = 14,
    // ALSA output failed.
    OutputError = 15,
    // Another operation is in progress.
    Busy = 16,
    // Command value is invalid.
    InvalidArgument = 17,
    // LED device interface failed.
    LedDriverError = 19,
};

struct CommandPacket {
    // Command identifier received from the GUI.
    CommandType cmd_type{};
    // Four-byte command argument.
    std::uint32_t value = 0;
};

struct StatusPacket {
    // Current system error (zero means no error).
    std::uint8_t error_code = 0;
};

struct State {
    // Current audio state.
    Transport transport = Transport::Live;
    // Selected filter and gain codes.
    std::uint8_t filter = 0;
    std::uint8_t gain = 1;
    // Current system error.
    std::uint8_t error_code = 0;
    // Number of visualization packets discarded before transmission.
    std::uint32_t dropped_telemetry = 0;
};

struct CommandResult {
    // Command that was processed and its outcome.
    CommandType command{};
    Result result = Result::Completed;
    // Additional result information, such as an error code.
    std::uint32_t detail = 0;
};

// Commands received from the GUI.
bool decode_command(const std::uint8_t* bytes, std::size_t size, CommandPacket& command);
bool valid_command_value(const CommandPacket& command);

// Translate a gain code into the actual volume multiplier.
bool valid_gain_code(std::uint32_t code);
float gain_multiplier(std::uint32_t code);

// Packets sent to the GUI.
std::vector<std::uint8_t> make_status_packet(const StatusPacket& status);
std::vector<std::uint8_t> make_state_packet(const State& state);
std::vector<std::uint8_t> make_command_result_packet(const CommandResult& result);
std::vector<std::uint8_t> make_data_packet(const std::array<float, WAVEFORM_SAMPLES>& waveform, const std::array<float, SPECTRUM_SAMPLES>& spectrum);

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
 * - make_*_packet(): build state, command result and audio packets.
 */

// Prevent repeated inclusion of this header.
#pragma once

// Fixed-size waveform and spectrum arrays.
#include <array>
// size_t for packet sizes.
#include <cstddef>
// Fixed-width integer types for packet fields.
#include <cstdint>
// Variable-length byte arrays for TCP packets.
#include <vector>

using namespace std;

// Server message identifiers.
const uint8_t DATA = 1;
const uint8_t STATE = 2;
const uint8_t COMMAND_RESULT = 3;
// All server messages start with a type byte and a four-byte payload length.
const size_t HEADER_BYTES = 5;
// Commands contain a type byte and a four-byte value.
const size_t COMMAND_BYTES = 5;
const size_t WAVEFORM_SAMPLES = 1024;
const size_t SPECTRUM_SAMPLES = 512;
const size_t DATA_PAYLOAD_BYTES = (WAVEFORM_SAMPLES + SPECTRUM_SAMPLES) * sizeof(float);
// State: audio_ready, filter mode, gain, error (one byte each).
const size_t STATE_PAYLOAD_BYTES = 4;
// Command result: command identifier and error (one byte each).
const size_t COMMAND_RESULT_PAYLOAD_BYTES = 2;

// SET_GAIN has an unsigned integer value and State stores the gain in one byte.
// The original codes 1..20 already mean 1x..20x. They cannot represent 0.5/0.75/0.8.
// We reserve unused codes 101..103 for those three choices without changing any
// packet layout. They are identifiers, NOT amplification factors of 101x..103x.
// gain_multiplier() below translates them to 0.5f, 0.75f and 0.8f before DSP.
// The GUI uses the same codes but displays the actual multipliers on the slider.
// 0.5x volume.
const uint8_t GAIN_HALF = 101;
// 0.75x volume.
const uint8_t GAIN_THREE_QUARTERS = 102;
// 0.8x volume.
const uint8_t GAIN_FOUR_FIFTHS = 103;

// Command byte values sent by the GUI.
enum CommandType : uint8_t {
    // Set the selected filter profile.
    SET_MODE = 1,
    // Set the gain code.
    SET_GAIN = 2,
};

// System and command error codes. Zero means success.
enum Error : uint8_t {
    None = 0,
    MicLost = 1,
    NetworkError = 2,
    DspError = 3,
    ProtocolError = 4,
    OutputError = 5,
    InvalidArgument = 6,
    LedDriverError = 7,
};

struct CommandPacket {
    // Command identifier received from the GUI.
    CommandType cmd_type{};
    // Four-byte command argument.
    uint32_t value = 0;
};

struct State {
    // True when live audio is available.
    bool audio_ready = false;
    uint8_t filter = 0;
    uint8_t gain = 1;
    uint8_t error_code = None;
};

struct CommandResult {
    CommandType command{};
    // Zero means the command was executed successfully.
    uint8_t error_code = None;
};

// Commands received from the GUI.
bool decode_command(const uint8_t* bytes, size_t size, CommandPacket& command);
bool valid_command_value(const CommandPacket& command);

// Translate a gain code into the actual volume multiplier.
bool valid_gain_code(uint32_t code);
float gain_multiplier(uint32_t code);

// Packets sent to the GUI.
vector<uint8_t> make_state_packet(const State& state);
vector<uint8_t> make_command_result_packet(const CommandResult& result);
// An empty vector indicates invalid waveform or spectrum values.
vector<uint8_t> make_data_packet(const array<float, WAVEFORM_SAMPLES>& waveform, const array<float, SPECTRUM_SAMPLES>& spectrum);

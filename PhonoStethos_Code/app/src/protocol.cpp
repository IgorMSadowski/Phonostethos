/**
 * protocol.cpp - Binary TCP protocol used by the Raspberry Pi server and Flutter GUI.
 *
 * Connections:
 * protocol.h declares the interface.
 * NetworkManager uses these functions to decode commands and serialize replies.
 * SystemController uses the command, state and error types.
 * Flutter protocol.dart implements the same packet layouts and gain code mapping.
 *
 * - decode_command(): read commands from the GUI.
 * - valid_command_value() and gain_multiplier(): validate and interpret command arguments.
 * - make_*_packet(): serialize server replies for the GUI.
 * - Byte-order helpers: convert integers and floats into network byte order.
 */

// The packet types and function declarations implemented here.
#include "phonostethos/protocol.h"

// Htons(), htonl(), ntohs() and ntohl() for TCP byte order.
#include <arpa/inet.h>
// Isfinite for checking waveform and FFT values.
#include <cmath>
// Memcpy for reading integer and floating-point bit patterns.
#include <cstring>
// The floating-point format checks used by serialization.
#include <limits>
// Invalid_argument for invalid outgoing packets.
#include <stdexcept>

// Use standard library names locally in this source file.
using namespace std;

// Byte order used on the TCP connection.

// Decode a four-byte network-order integer.
static uint32_t read_u32_be(const uint8_t* bytes) {
    // Local storage; the incoming byte address need not be aligned.
    uint32_t network_value = 0;
    /* API: memcpy(destination, source, byte_count)
     * Copy the four bytes into an aligned integer without dereferencing an
     * unaligned integer pointer or violating the C++ aliasing rules.
     */
    // Preserve the received bit pattern.
    memcpy(&network_value, bytes, sizeof(network_value));
    /* API: ntohl(network_value)
     * Documentation: https://man7.org/linux/man-pages/man3/ntohl.3.html
     * Convert an unsigned 32-bit integer from network (big-endian) byte order
     * to this CPU's byte order. It is a pure conversion and reports no error.
     */
    // Return the same numeric value on either CPU byte order.
    return ntohl(network_value);
}

// Append a 16-bit integer in network order.
static void append_u16_be(vector<uint8_t>& out, uint16_t value) {
    // htons() arranges the bytes in big-endian order for transmission.
    const uint16_t network_value = htons(value);
    // Make room at the end of the packet, then copy the converted bytes there.
    const size_t offset = out.size();
    out.resize(offset + sizeof(network_value));
    memcpy(out.data() + offset, &network_value, sizeof(network_value));
}

// Append a 32-bit integer in network order.
static void append_u32_be(vector<uint8_t>& out, uint32_t value) {
    // htonl() is the 32-bit version of htons().
    const uint32_t network_value = htonl(value);
    // Make room at the end of the packet, then copy the converted bytes there.
    const size_t offset = out.size();
    out.resize(offset + sizeof(network_value));
    memcpy(out.data() + offset, &network_value, sizeof(network_value));
}

// Serialize a float using its 32-bit representation in network byte order.
static void append_float_be(vector<uint8_t>& out, float value) {
    static_assert(sizeof(float) == 4 && numeric_limits<float>::is_iec559,
                  "protocol requires IEEE-754 binary32");

    uint32_t bits = 0;

    memcpy(&bits, &value, sizeof(bits));
    // Append a 32-bit value in network byte order.
    append_u32_be(out, bits);
}

// GUI commands and gain codes.
// Decode a five-byte command and validate its command type.
bool decode_command(const uint8_t* bytes, size_t size, CommandPacket& command) {
    if (size != COMMAND_BYTES || bytes[0] < 1 || bytes[0] > 2) return false;

    command.cmd_type = static_cast<CommandType>(bytes[0]);

    command.value = read_u32_be(bytes + 1);
    return true;
}

// Check whether the received gain code is supported.
bool valid_gain_code(uint32_t code) {
    return (code >= 1 && code <= 20) || code == GAIN_HALF ||
           code == GAIN_THREE_QUARTERS || code == GAIN_FOUR_FIFTHS;
}

// Convert the wire gain code into the actual volume multiplier.
float gain_multiplier(uint32_t code) {
    switch (code) {
        // Handle GAIN_HALF.
        case GAIN_HALF: return 0.5F;
        // Handle GAIN_THREE_QUARTERS.
        case GAIN_THREE_QUARTERS: return 0.75F;
        // Handle GAIN_FOUR_FIFTHS.
        case GAIN_FOUR_FIFTHS: return 0.8F;
        // Handle values not matched by an earlier case.
        default:

            if (valid_gain_code(code)) return static_cast<float>(code);
            return 1.0F;
    }
}

// Validate the argument for the selected command type.
bool valid_command_value(const CommandPacket& command) {
    switch (command.cmd_type) {
        // Handle SET_MODE.
        case CommandType::SET_MODE: return command.value <= 2;
        // Handle SET_GAIN.
        case CommandType::SET_GAIN: return valid_gain_code(command.value);
    }
    return false;
}

// Frames sent back to the GUI.
static vector<uint8_t> make_frame(uint8_t type, const vector<uint8_t>& payload) {
    if (type == STATUS || payload.size() > MAX_PAYLOAD_BYTES) {
        // Reject invalid input.
        throw invalid_argument("invalid length-prefixed frame");
    }

    vector<uint8_t> packet;

    packet.reserve(HEADER_BYTES + payload.size());
    // The first byte identifies the packet type.
    packet.push_back(type);
    // Append a 32-bit value in network byte order.
    append_u32_be(packet, static_cast<uint32_t>(payload.size()));

    packet.insert(packet.end(), payload.begin(), payload.end());
    return packet;
}

vector<uint8_t> make_status_packet(const StatusPacket& status) {
    return {STATUS, 0, 0, 0, status.error_code};
}

// Encode the current system state with its frame header.
vector<uint8_t> make_state_packet(const State& state) {
    vector<uint8_t> payload;
    payload.reserve(STATE_PAYLOAD_BYTES);
    // The first four bytes identify the layout, audio state, filter and gain.
    payload.push_back(PROTOCOL_VERSION);
    payload.push_back(state.transport);
    payload.push_back(state.filter);
    payload.push_back(state.gain);
    // Reserved byte, error code and two reserved bytes.
    payload.push_back(0);
    payload.push_back(state.error_code);
    append_u16_be(payload, 0);
    // Reserved field, dropped telemetry count and final reserved field.
    append_u32_be(payload, 0);
    append_u32_be(payload, state.dropped_telemetry);
    append_u32_be(payload, 0);
    return make_frame(STATE, payload);
}

// Encode a command outcome and its detail code.
vector<uint8_t> make_command_result_packet(const CommandResult& result) {
    vector<uint8_t> payload;
    payload.reserve(COMMAND_RESULT_PAYLOAD_BYTES);
    // Command identifier and its outcome.
    payload.push_back(result.command);
    payload.push_back(result.result);
    // Reserved bytes followed by the four-byte detail value.
    append_u16_be(payload, 0);
    append_u32_be(payload, result.detail);
    return make_frame(COMMAND_RESULT, payload);
}

// Encode the waveform followed by the FFT magnitudes.
vector<uint8_t> make_data_packet(
    const array<float, WAVEFORM_SAMPLES>& waveform,
    const array<float, SPECTRUM_SAMPLES>& spectrum) {
    vector<uint8_t> payload;

    payload.reserve(DATA_PAYLOAD_BYTES);
    for (const float sample : waveform) {
        if (!isfinite(sample)) {
            // Reject invalid input.
            throw invalid_argument("non-finite waveform sample");
        }

        append_float_be(payload, sample);
    }
    for (const float magnitude : spectrum) {
        if (!isfinite(magnitude) || magnitude < 0.0F) {
            // Reject invalid input.
            throw invalid_argument("invalid spectrum magnitude");
        }

        append_float_be(payload, magnitude);
    }
    return make_frame(DATA, payload);
}

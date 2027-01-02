/**
 * protocol.cpp - Binary TCP protocol used by the Raspberry Pi server and Flutter GUI.
 *
 * Connections:
 * protocol.h declares the interface.
 * NetworkManager uses these functions to decode commands and serialize replies.
 * SystemController uses the command, state and error types.
 * Flutter protocol.dart implements the same packet layouts and gain code mapping.
 *
 * Functions and data:
 * - read_u16_be(), read_u32_be(), append_u16_be(), append_u32_be(): convert network byte order.
 * - read_float_be(), append_float_be(): encode and decode IEEE 754 float values.
 * - make_command_packet(), decode_command(), valid_command_value(): encode and validate commands.
 * - valid_gain_code(), gain_multiplier(): validate and convert gain codes.
 * - make_frame(), make_status_packet(), make_state_packet(): encode server packet formats.
 * - make_command_result_packet(), make_file_list_packet(), make_data_packet(): encode replies and plots.
 * - valid_utf8(), valid_frame_payload(): check the received text and payload sizes.
 * - FrameDecoder::append(), next(), failed(), buffered_bytes(): collect and validate stream frames.
 * - parse_decimal_id(), parse_file_list(), decode_state(), decode_command_result(): decode packet payloads.
 */

// The packet types and function declarations implemented here.
#include "phonostethos/protocol.h"

// Htons(), htonl(), ntohs() and ntohl() for TCP byte order.
#include <arpa/inet.h>
#include <algorithm>
// Isfinite for checking waveform and FFT values.
#include <cmath>
// Memcpy for reading integer and floating-point bit patterns.
#include <cstring>
// The floating-point format checks used by serialization.
#include <limits>
// Invalid_argument for invalid outgoing packets.
#include <stdexcept>

namespace phono::protocol {
// Use standard library names locally in this source file.
using namespace std;

// Byte order used on the TCP connection.

// Decode a four-byte network-order integer.
uint32_t read_u32_be(const uint8_t* bytes) {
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

// Read a 16-bit integer from two bytes in network order.
uint16_t read_u16_be(const uint8_t* bytes) {
    // Copy the bytes before converting, so the input can start at any address.
    uint16_t network_value = 0;
    memcpy(&network_value, bytes, sizeof(network_value));
    return ntohs(network_value);
}

// Append a 16-bit integer in network order.
void append_u16_be(vector<uint8_t>& out, uint16_t value) {
    // htons() arranges the bytes in big-endian order for transmission.
    const uint16_t network_value = htons(value);
    // Make room at the end of the packet, then copy the converted bytes there.
    const size_t offset = out.size();
    out.resize(offset + sizeof(network_value));
    memcpy(out.data() + offset, &network_value, sizeof(network_value));
}

// Append a 32-bit integer in network order.
void append_u32_be(vector<uint8_t>& out, uint32_t value) {
    // htonl() is the 32-bit version of htons().
    const uint32_t network_value = htonl(value);
    // Make room at the end of the packet, then copy the converted bytes there.
    const size_t offset = out.size();
    out.resize(offset + sizeof(network_value));
    memcpy(out.data() + offset, &network_value, sizeof(network_value));
}

// Preserve the IEEE-754 bit pattern when converting network bytes to a float.
float read_float_be(const uint8_t* bytes) {
    static_assert(sizeof(float) == 4 && numeric_limits<float>::is_iec559,
                  "protocol requires IEEE-754 binary32");

    const uint32_t bits = read_u32_be(bytes);

    float value = 0.0F;

    memcpy(&value, &bits, sizeof(value));
    return value;
}

// Serialize a float using its 32-bit representation in network byte order.
void append_float_be(vector<uint8_t>& out, float value) {
    static_assert(sizeof(float) == 4 && numeric_limits<float>::is_iec559,
                  "protocol requires IEEE-754 binary32");

    uint32_t bits = 0;

    memcpy(&bits, &value, sizeof(bits));
    // Append a 32-bit value in network byte order.
    append_u32_be(out, bits);
}

// GUI commands and gain codes.
vector<uint8_t> make_command_packet(CommandPacket command) {
    vector<uint8_t> packet;

    packet.reserve(COMMAND_BYTES);
    // Append the item.
    packet.push_back(static_cast<uint8_t>(command.cmd_type));
    // Append a 32-bit value in network byte order.
    append_u32_be(packet, command.value);
    return packet;
}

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
vector<uint8_t> make_frame(uint8_t type, const vector<uint8_t>& payload) {
    if (type == STATUS || payload.size() > MAX_PAYLOAD_BYTES) {
        // Reject invalid input.
        throw invalid_argument("invalid length-prefixed frame");
    }

    vector<uint8_t> packet;

    packet.reserve(HEADER_BYTES + payload.size());
    // Append the item.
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
    // Append the item.
    payload.push_back(PROTOCOL_VERSION);
    // Append the item.
    payload.push_back(static_cast<uint8_t>(state.transport));
    // Append the item.
    payload.push_back(state.filter);
    // Append the item.
    payload.push_back(state.gain);
    // Append the item.
    payload.push_back(0);
    // Append the item.
    payload.push_back(state.error_code);
    // Append a 16-bit value in network byte order.
    append_u16_be(payload, 0);
    // Append a 32-bit value in network byte order.
    append_u32_be(payload, 0);
    // Append a 32-bit value in network byte order.
    append_u32_be(payload, state.dropped_telemetry);
    // Append a 32-bit value in network byte order.
    append_u32_be(payload, 0);
    return make_frame(STATE, payload);
}

// Encode a command outcome and its detail code.
vector<uint8_t> make_command_result_packet(const CommandResult& result) {
    vector<uint8_t> payload;

    payload.reserve(COMMAND_RESULT_PAYLOAD_BYTES);
    // Append the item.
    payload.push_back(static_cast<uint8_t>(result.command));
    // Append the item.
    payload.push_back(static_cast<uint8_t>(result.result));
    // Append a 16-bit value in network byte order.
    append_u16_be(payload, 0);
    // Append a 32-bit value in network byte order.
    append_u32_be(payload, result.detail);
    return make_frame(COMMAND_RESULT, payload);
}

vector<uint8_t> make_data_packet(
    const array<float, WAVEFORM_SAMPLES>& waveform,
    const array<float, SPECTRUM_SAMPLES>& spectrum) {
    vector<uint8_t> payload;

    payload.reserve(DATA_PAYLOAD_BYTES);
    for (const auto sample : waveform) {
        if (!isfinite(sample)) {
            // Reject invalid input.
            throw invalid_argument("non-finite waveform sample");
        }

        append_float_be(payload, sample);
    }
    for (const auto magnitude : spectrum) {
        if (!isfinite(magnitude) || magnitude < 0.0F) {
            // Reject invalid input.
            throw invalid_argument("invalid spectrum magnitude");
        }

        append_float_be(payload, magnitude);
    }
    return make_frame(DATA, payload);
}

// Frame validation and decoding.
bool valid_frame_payload(uint8_t type, size_t length) {
    switch (type) {
        // Handle DATA.
        case DATA: return length == DATA_PAYLOAD_BYTES;
        // Handle STATE.
        case STATE: return length == STATE_PAYLOAD_BYTES;
        // Handle COMMAND_RESULT.
        case COMMAND_RESULT: return length == COMMAND_RESULT_PAYLOAD_BYTES;
        // Handle values not matched by an earlier case.
        default: return false;
    }
}

bool FrameDecoder::append(const uint8_t* bytes, size_t size) {
    constexpr size_t MAX_BUFFERED_BYTES = 1024 * 1024;

    if (size > MAX_BUFFERED_BYTES || buffer_.size() > MAX_BUFFERED_BYTES - size) {
        failed_ = true;
        return false;
    }

    buffer_.insert(buffer_.end(), bytes, bytes + size);
    return true;
}

// Extract and validate one complete server frame when enough bytes exist.
bool FrameDecoder::next(Frame& frame) {
    if (failed_ || buffer_.empty()) return false;

    const auto type = buffer_[0];

    if (type == STATUS) {
        if (buffer_.size() < STATUS_FRAME_BYTES) return false;

        frame.type = type;

        frame.payload.assign(buffer_.begin() + 1, buffer_.begin() + STATUS_FRAME_BYTES);

        buffer_.erase(buffer_.begin(), buffer_.begin() + STATUS_FRAME_BYTES);
        return true;
    }

    if (buffer_.size() < HEADER_BYTES) return false;

    const auto length = read_u32_be(buffer_.data() + 1);

    if (length > MAX_PAYLOAD_BYTES || !valid_frame_payload(type, length)) {
        failed_ = true;
        return false;
    }

    const auto frame_size = HEADER_BYTES + static_cast<size_t>(length);

    if (buffer_.size() < frame_size) return false;

    frame.type = type;

    frame.payload.assign(buffer_.begin() + HEADER_BYTES, buffer_.begin() + frame_size);

    buffer_.erase(buffer_.begin(), buffer_.begin() + frame_size);
    return true;
}

// Report whether a malformed frame stopped the decoder.
bool FrameDecoder::failed() const {
    // Return the decoder's current failure flag.
    return failed_;
}

// Report how many received bytes are still buffered.
size_t FrameDecoder::buffered_bytes() const {
    // Count bytes that have not yet been consumed.
    return buffer_.size();
}

// Decoded message contents.
bool decode_state(const vector<uint8_t>& payload, State& state) {
    if (payload.size() != STATE_PAYLOAD_BYTES ||
        payload[0] != PROTOCOL_VERSION || (payload[1] != 0 && payload[1] != 5) ||
        payload[2] > 2 || !valid_gain_code(payload[3]) ||
        payload[4] != 0 || payload[5] > 19 ||
        read_u16_be(payload.data() + 6) != 0) {
        return false;
    }

    state.transport = static_cast<Transport>(payload[1]);

    state.filter = payload[2];

    state.gain = payload[3];


    state.error_code = payload[5];


    state.dropped_telemetry = read_u32_be(payload.data() + 12);

    return true;
}

// Decode and validate a command outcome payload.
bool decode_command_result(const vector<uint8_t>& payload, CommandResult& result) {
    if (payload.size() != COMMAND_RESULT_PAYLOAD_BYTES ||
        payload[0] < 1 || payload[0] > 2 || payload[1] > 3 ||
        read_u16_be(payload.data() + 2) != 0) {
        return false;
    }

    result.command = static_cast<CommandType>(payload[0]);

    result.result = static_cast<Result>(payload[1]);

    result.detail = read_u32_be(payload.data() + 4);
    return true;
}
}

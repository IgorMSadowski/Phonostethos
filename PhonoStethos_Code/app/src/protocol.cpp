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
// Find for checking duplicate archive IDs.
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

    packet.reserve(kCommandBytes);
    // Append the item.
    packet.push_back(static_cast<uint8_t>(command.cmd_type));
    // Append a 32-bit value in network byte order.
    append_u32_be(packet, command.value);
    return packet;
}

// Decode a five-byte command and validate its command type.
bool decode_command(const uint8_t* bytes, size_t size, CommandPacket& command) {
    if (size != kCommandBytes || bytes[0] < 1 || bytes[0] > 9) return false;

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
        // Handle PLAY_AUDIO.
        case CommandType::PLAY_AUDIO:
        // Handle GET_ARCHIVE.
        case CommandType::GET_ARCHIVE:
        // Handle DELETE_RECORDING.
        case CommandType::DELETE_RECORDING:
            return true;
        // Handle START_REC.
        case CommandType::START_REC:
        // Handle STOP_REC.
        case CommandType::STOP_REC:
        // Handle STOP_PLAYBACK.
        case CommandType::STOP_PLAYBACK:
        // Handle EJECT_USB.
        case CommandType::EJECT_USB:
            return command.value == 0;
    }
    return false;
}

// Frames sent back to the GUI.
vector<uint8_t> make_frame(uint8_t type, const vector<uint8_t>& payload) {
    if (type == kStatus || payload.size() > kMaxPayloadBytes) {
        // Reject invalid input.
        throw invalid_argument("invalid length-prefixed frame");
    }

    vector<uint8_t> packet;

    packet.reserve(kHeaderBytes + payload.size());
    // Append the item.
    packet.push_back(type);
    // Append a 32-bit value in network byte order.
    append_u32_be(packet, static_cast<uint32_t>(payload.size()));

    packet.insert(packet.end(), payload.begin(), payload.end());
    return packet;
}

// Encode the fixed five-byte storage capability and error packet.
vector<uint8_t> make_status_packet(const StatusPacket& status) {
    return {kStatus, status.storage_mounted, status.allow_record,

            status.allow_playback, status.error_code};
}

// Encode the current system state with its frame header.
vector<uint8_t> make_state_packet(const State& state) {
    vector<uint8_t> payload;

    payload.reserve(kStatePayloadBytes);
    // Append the item.
    payload.push_back(kProtocolVersion);
    // Append the item.
    payload.push_back(static_cast<uint8_t>(state.transport));
    // Append the item.
    payload.push_back(state.filter);
    // Append the item.
    payload.push_back(state.gain);
    // Append the item.
    payload.push_back(state.storage_flags);
    // Append the item.
    payload.push_back(state.error_code);
    // Append a 16-bit value in network byte order.
    append_u16_be(payload, 0);
    // Append a 32-bit value in network byte order.
    append_u32_be(payload, state.active_session);
    // Append a 32-bit value in network byte order.
    append_u32_be(payload, state.dropped_telemetry);
    // Append a 32-bit value in network byte order.
    append_u32_be(payload, state.recording_overruns);
    return make_frame(kState, payload);
}

// Encode a command outcome and its detail code.
vector<uint8_t> make_command_result_packet(const CommandResult& result) {
    vector<uint8_t> payload;

    payload.reserve(kCommandResultPayloadBytes);
    // Append the item.
    payload.push_back(static_cast<uint8_t>(result.command));
    // Append the item.
    payload.push_back(static_cast<uint8_t>(result.result));
    // Append a 16-bit value in network byte order.
    append_u16_be(payload, 0);
    // Append a 32-bit value in network byte order.
    append_u32_be(payload, result.detail);
    return make_frame(kCommandResult, payload);
}

// Encode an archive page with its file IDs, names and next cursor.
vector<uint8_t> make_file_list_packet(uint32_t next_cursor, const vector<FileEntry>& entries) {
    if (entries.size() > kMaxFileListEntries) {
        // Reject invalid input.
        throw invalid_argument("too many file-list entries");
    }

    string text = "next_cursor=" + to_string(next_cursor) + "\n";
    for (const auto& entry : entries) {
        if (entry.id == 0 || entry.basename.empty() ||
            entry.basename.size() > kMaxBasenameBytes ||
            !valid_utf8(entry.basename) ||
            entry.basename.size() < 4 ||
            entry.basename.compare(entry.basename.size() - 4, 4, ".wav") != 0 ||
            entry.basename.find_first_of("\t\r\n/\\") != string::npos ||
            entry.basename == "." || entry.basename == "..") {
            // Reject invalid input.
            throw invalid_argument("invalid archive basename");
        }
        text += to_string(entry.id) + "\t" + entry.basename + "\n";

        if (text.size() > kMaxFileListPayloadBytes) {
            // Reject invalid input.
            throw invalid_argument("file-list page exceeds payload limit");
        }
    }

    return make_frame(kFileList, vector<uint8_t>(text.begin(), text.end()));
}

// Encode waveform samples and spectrum magnitudes in a telemetry frame.
vector<uint8_t> make_data_packet(
    const array<float, kWaveformSamples>& waveform,
    const array<float, kSpectrumSamples>& spectrum) {
    vector<uint8_t> payload;

    payload.reserve(kDataPayloadBytes);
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
    return make_frame(kData, payload);
}

// Frame validation and decoding.
bool valid_frame_payload(uint8_t type, size_t length) {
    switch (type) {
        // Handle kData.
        case kData: return length == kDataPayloadBytes;
        // Handle kFileList.
        case kFileList: return length <= kMaxFileListPayloadBytes;
        // Handle kState.
        case kState: return length == kStatePayloadBytes;
        // Handle kCommandResult.
        case kCommandResult: return length == kCommandResultPayloadBytes;
        // Handle values not matched by an earlier case.
        default: return false;
    }
}

// Validate that the archive filename uses valid UTF-8.
bool valid_utf8(const string& value) {
    size_t index = 0;
    while (index < value.size()) {
        const auto first = static_cast<unsigned char>(value[index]);

        size_t continuation_count = 0;

        uint32_t code_point = 0;

        if (first <= 0x7f) {
            // Advance this index/counter for the next item.
            ++index;
            continue;
        }

        if (first >= 0xc2 && first <= 0xdf) {
            continuation_count = 1;

            code_point = first & 0x1f;

        } else if (first >= 0xe0 && first <= 0xef) {
            continuation_count = 2;

            code_point = first & 0x0f;

        } else if (first >= 0xf0 && first <= 0xf4) {
            continuation_count = 3;

            code_point = first & 0x07;

        } else {
            return false;
        }

        if (index + continuation_count >= value.size()) return false;
        for (size_t offset = 1; offset <= continuation_count; ++offset) {
            const auto next = static_cast<unsigned char>(value[index + offset]);

            if ((next & 0xc0) != 0x80) return false;

            code_point = (code_point << 6) | (next & 0x3f);
        }

        if ((continuation_count == 2 && code_point < 0x800) ||
            (continuation_count == 3 && code_point < 0x10000) ||
            (code_point >= 0xd800 && code_point <= 0xdfff) ||
            code_point > 0x10ffff) {
            return false;
        }
        index += continuation_count + 1;
    }
    return true;
}

// Collect bytes received from the TCP stream.
bool FrameDecoder::append(const uint8_t* bytes, size_t size) {
    constexpr size_t kMaxBufferedBytes = 1024 * 1024;

    if (size > kMaxBufferedBytes || buffer_.size() > kMaxBufferedBytes - size) {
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

    if (type == kStatus) {
        if (buffer_.size() < kStatusFrameBytes) return false;

        frame.type = type;

        frame.payload.assign(buffer_.begin() + 1, buffer_.begin() + kStatusFrameBytes);

        buffer_.erase(buffer_.begin(), buffer_.begin() + kStatusFrameBytes);
        return true;
    }

    if (buffer_.size() < kHeaderBytes) return false;

    const auto length = read_u32_be(buffer_.data() + 1);

    if (length > kMaxPayloadBytes || !valid_frame_payload(type, length)) {
        failed_ = true;
        return false;
    }

    const auto frame_size = kHeaderBytes + static_cast<size_t>(length);

    if (buffer_.size() < frame_size) return false;

    frame.type = type;

    frame.payload.assign(buffer_.begin() + kHeaderBytes, buffer_.begin() + frame_size);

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
bool parse_decimal_id(const string& text, uint32_t& value) {
    if (text.empty()) return false;

    value = 0;
    for (char character : text) {
        if (character < '0' || character > '9') return false;

        unsigned digit = character - '0';

        if (value > (UINT32_MAX - digit) / 10) return false;

        value = value * 10 + digit;
    }
    return true;
}

// Decode the archive cursor and validated file entries.
bool parse_file_list(const vector<uint8_t>& payload, FileListPacket& result) {
    if (payload.size() > kMaxFileListPayloadBytes) return false;
    const string text(payload.begin(), payload.end());

    if (!valid_utf8(text)) return false;

    const auto first_newline = text.find('\n');

    if (first_newline == string::npos || text.compare(0, 12, "next_cursor=") != 0) {
        return false;
    }

    string cursor_text = text.substr(12, first_newline - 12);

    if (!parse_decimal_id(cursor_text, result.next_cursor)) return false;

    // Clear the previous contents.
    result.entries.clear();

    vector<uint32_t> seen_ids;

    size_t start = first_newline + 1;
    while (start < text.size()) {
        const auto end = text.find('\n', start);

        if (end == string::npos) return false;

        const auto tab = text.find('\t', start);

        if (tab == string::npos || tab >= end) return false;

        uint32_t id = 0;

        string id_text = text.substr(start, tab - start);

        if (!parse_decimal_id(id_text, id) || id == 0) return false;

        const auto name = text.substr(tab + 1, end - tab - 1);

        if (name.empty() || name.size() > kMaxBasenameBytes ||
            name.find_first_of("\t\r/\\") != string::npos ||
            name == "." || name == ".." ||
            result.entries.size() == kMaxFileListEntries ||
            find(seen_ids.begin(), seen_ids.end(), id) != seen_ids.end()) {
            return false;
        }
        // Append the item.
        seen_ids.push_back(id);
        // Append the item.
        result.entries.push_back({id, name});

        start = end + 1;
    }
    return true;
}

// Decode and validate the versioned system state payload.
bool decode_state(const vector<uint8_t>& payload, State& state) {
    if (payload.size() != kStatePayloadBytes ||
        payload[0] != kProtocolVersion || payload[1] > 5 ||
        payload[2] > 2 || !valid_gain_code(payload[3]) ||
        payload[4] > 0x1f || payload[5] > 19 ||
        read_u16_be(payload.data() + 6) != 0) {
        return false;
    }

    state.transport = static_cast<Transport>(payload[1]);

    state.filter = payload[2];

    state.gain = payload[3];

    state.storage_flags = payload[4];

    state.error_code = payload[5];

    state.active_session = read_u32_be(payload.data() + 8);

    state.dropped_telemetry = read_u32_be(payload.data() + 12);

    state.recording_overruns = read_u32_be(payload.data() + 16);
    return true;
}

// Decode and validate a command outcome payload.
bool decode_command_result(const vector<uint8_t>& payload, CommandResult& result) {
    if (payload.size() != kCommandResultPayloadBytes ||
        payload[0] < 1 || payload[0] > 9 || payload[1] > 3 ||
        read_u16_be(payload.data() + 2) != 0) {
        return false;
    }

    result.command = static_cast<CommandType>(payload[0]);

    result.result = static_cast<Result>(payload[1]);

    result.detail = read_u32_be(payload.data() + 4);
    return true;
}
}

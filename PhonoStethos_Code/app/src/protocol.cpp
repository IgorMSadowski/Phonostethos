/**
 * protocol.cpp implements the binary protocol declared in protocol.h.
 * The server calls these functions to build and read TCP packets.
 * The GUI's protocol.dart uses the same byte layout.
 */

// Include the packet types and function declarations implemented here.
#include "phonostethos/protocol.h"

// Provide htons(), htonl(), ntohs() and ntohl() for TCP byte order.
#include <arpa/inet.h>
// Provide find for checking duplicate archive IDs.
#include <algorithm>
// Provide isfinite for checking waveform and FFT values.
#include <cmath>
// Provide memcpy for reading integer and floating-point bit patterns.
#include <cstring>
// Provide the floating-point format checks used by serialization.
#include <limits>
// Provide invalid_argument for invalid outgoing packets.
#include <stdexcept>

namespace phono::protocol {
// Use standard library names locally in this source file.
using namespace std;

// Byte order used on the TCP connection.

// Decode the four-byte network-order value named in the Network flowchart.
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
// End the big-endian 32-bit decoder. // End this block, declaration or argument list.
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
    // Call static_assert with the arguments shown here.
    static_assert(sizeof(float) == 4 && numeric_limits<float>::is_iec559,
                  "protocol requires IEEE-754 binary32");
    // Initialize bits to read_u32_be(bytes).
    const uint32_t bits = read_u32_be(bytes);
    // Initialize value to 0.0F.
    float value = 0.0F;
    // Call memcpy with the arguments shown here.
    memcpy(&value, &bits, sizeof(value));
    // Return value to the caller.
    return value;
}

void append_float_be(vector<uint8_t>& out, float value) {
    // Call static_assert with the arguments shown here.
    static_assert(sizeof(float) == 4 && numeric_limits<float>::is_iec559,
                  "protocol requires IEEE-754 binary32");
    // Initialize bits to 0.
    uint32_t bits = 0;
    // Call memcpy with the arguments shown here.
    memcpy(&bits, &value, sizeof(bits));
    // Call append_u32_be with the arguments shown here.
    append_u32_be(out, bits);
}

// GUI commands and gain codes.

vector<uint8_t> make_command_packet(CommandPacket command) {
    // Declare packet for this operation.
    vector<uint8_t> packet;
    // Call packet.reserve with the arguments shown here.
    packet.reserve(kCommandBytes);
    // Append the owned item at the back of this container.
    packet.push_back(static_cast<uint8_t>(command.cmd_type));
    // Call append_u32_be with the arguments shown here.
    append_u32_be(packet, command.value);
    // Return packet to the caller.
    return packet;
}

// Declare command for this operation.
bool decode_command(const uint8_t* bytes, size_t size, CommandPacket& command) {
    // Test the condition size != kCommandBytes || bytes[0] < 1 || bytes[0] > 9. If true, report failure or no available item to the caller.
    if (size != kCommandBytes || bytes[0] < 1 || bytes[0] > 9) return false;
    // Set command.cmd type to static_cast<CommandType>(bytes[0]).
    command.cmd_type = static_cast<CommandType>(bytes[0]);
    // Set command.value to read_u32_be(bytes + 1).
    command.value = read_u32_be(bytes + 1);
    // Report success, readiness or an available result to the caller.
    return true;
}

bool valid_gain_code(uint32_t code) {
    // Return (code >= 1 && code <= 20) || code == GAIN_HALF || to the caller.
    return (code >= 1 && code <= 20) || code == GAIN_HALF ||
           code == GAIN_THREE_QUARTERS || code == GAIN_FOUR_FIFTHS;
}

float gain_multiplier(uint32_t code) {
    // Choose one branch from the supplied command/state value.
    switch (code) {
        // Handle the GAIN_HALF choice in this switch.
        case GAIN_HALF: return 0.5F;
        // Handle the GAIN_THREE_QUARTERS choice in this switch.
        case GAIN_THREE_QUARTERS: return 0.75F;
        // Handle the GAIN_FOUR_FIFTHS choice in this switch.
        case GAIN_FOUR_FIFTHS: return 0.8F;
        // Handle values not matched by an earlier case.
        default:
            // Test the condition valid_gain_code(code). If true, return static_cast<float>(code) to the caller.
            if (valid_gain_code(code)) return static_cast<float>(code);
            // Return 1.0F to the caller.
            return 1.0F;
    }
}

bool valid_command_value(const CommandPacket& command) {
    // Choose one branch from the supplied command/state value.
    switch (command.cmd_type) {
        // Handle the CommandType::SET_MODE choice in this switch.
        case CommandType::SET_MODE: return command.value <= 2;
        // Handle the CommandType::SET_GAIN choice in this switch.
        case CommandType::SET_GAIN: return valid_gain_code(command.value);
        // Handle the CommandType::PLAY_AUDIO choice in this switch.
        case CommandType::PLAY_AUDIO:
        // Handle the CommandType::GET_ARCHIVE choice in this switch.
        case CommandType::GET_ARCHIVE:
        // Handle the CommandType::DELETE_RECORDING choice in this switch.
        case CommandType::DELETE_RECORDING:
            // Report success, readiness or an available result to the caller.
            return true;
        // Handle the CommandType::START_REC choice in this switch.
        case CommandType::START_REC:
        // Handle the CommandType::STOP_REC choice in this switch.
        case CommandType::STOP_REC:
        // Handle the CommandType::STOP_PLAYBACK choice in this switch.
        case CommandType::STOP_PLAYBACK:
        // Handle the CommandType::EJECT_USB choice in this switch.
        case CommandType::EJECT_USB:
            // Return command.value == 0 to the caller.
            return command.value == 0;
    }
    // Report failure or no available item to the caller.
    return false;
}

// Frames sent back to the GUI.

// Declare type for this operation.
vector<uint8_t> make_frame(uint8_t type, const vector<uint8_t>& payload) {
    // Test the condition type == kStatus || payload.size() > kMaxPayloadBytes.
    if (type == kStatus || payload.size() > kMaxPayloadBytes) {
        // Reject the invalid input by reporting this exception.
        throw invalid_argument("invalid length-prefixed frame");
    }
    // Declare packet for this operation.
    vector<uint8_t> packet;
    // Call packet.reserve with the arguments shown here.
    packet.reserve(kHeaderBytes + payload.size());
    // Append the owned item at the back of this container.
    packet.push_back(type);
    // Call append_u32_be with the arguments shown here.
    append_u32_be(packet, static_cast<uint32_t>(payload.size()));
    // Call packet.insert with the arguments shown here.
    packet.insert(packet.end(), payload.begin(), payload.end());
    // Return packet to the caller.
    return packet;
}

vector<uint8_t> make_status_packet(const StatusPacket& status) {
    // Return {kStatus, status.storage_mounted, status.allow_record, to the caller.
    return {kStatus, status.storage_mounted, status.allow_record,
            // Complete this expression or declaration.
            status.allow_playback, status.error_code};
}

vector<uint8_t> make_state_packet(const State& state) {
    // Declare payload for this operation.
    vector<uint8_t> payload;
    // Call payload.reserve with the arguments shown here.
    payload.reserve(kStatePayloadBytes);
    // Append the owned item at the back of this container.
    payload.push_back(kProtocolVersion);
    // Append the owned item at the back of this container.
    payload.push_back(static_cast<uint8_t>(state.transport));
    // Append the owned item at the back of this container.
    payload.push_back(state.filter);
    // Append the owned item at the back of this container.
    payload.push_back(state.gain);
    // Append the owned item at the back of this container.
    payload.push_back(state.storage_flags);
    // Append the owned item at the back of this container.
    payload.push_back(state.error_code);
    // Call append_u16_be with the arguments shown here.
    append_u16_be(payload, 0);
    // Call append_u32_be with the arguments shown here.
    append_u32_be(payload, state.active_session);
    // Call append_u32_be with the arguments shown here.
    append_u32_be(payload, state.dropped_telemetry);
    // Call append_u32_be with the arguments shown here.
    append_u32_be(payload, state.recording_overruns);
    // Return make_frame(kState, payload) to the caller.
    return make_frame(kState, payload);
}

// Declare result for this operation.
vector<uint8_t> make_command_result_packet(const CommandResult& result) {
    // Declare payload for this operation.
    vector<uint8_t> payload;
    // Call payload.reserve with the arguments shown here.
    payload.reserve(kCommandResultPayloadBytes);
    // Append the owned item at the back of this container.
    payload.push_back(static_cast<uint8_t>(result.command));
    // Append the owned item at the back of this container.
    payload.push_back(static_cast<uint8_t>(result.result));
    // Call append_u16_be with the arguments shown here.
    append_u16_be(payload, 0);
    // Call append_u32_be with the arguments shown here.
    append_u32_be(payload, result.detail);
    // Return make_frame(kCommandResult, payload) to the caller.
    return make_frame(kCommandResult, payload);
}

// Declare next cursor for this operation.
vector<uint8_t> make_file_list_packet(uint32_t next_cursor, const vector<FileEntry>& entries) {
    // Test the condition entries.size() > kMaxFileListEntries.
    if (entries.size() > kMaxFileListEntries) {
        // Reject the invalid input by reporting this exception.
        throw invalid_argument("too many file-list entries");
    }
    // Initialize text to "next_cursor=" + to_string(next_cursor) + "\n".
    string text = "next_cursor=" + to_string(next_cursor) + "\n";
    // Visit the specified items/indexes in order.
    for (const auto& entry : entries) {
        // Test the condition entry.id == 0 || entry.basename.empty() ||.
        if (entry.id == 0 || entry.basename.empty() ||
            entry.basename.size() > kMaxBasenameBytes ||
            !valid_utf8(entry.basename) ||
            entry.basename.size() < 4 ||
            entry.basename.compare(entry.basename.size() - 4, 4, ".wav") != 0 ||
            entry.basename.find_first_of("\t\r\n/\\") != string::npos ||
            entry.basename == "." || entry.basename == "..") {
            // Reject the invalid input by reporting this exception.
            throw invalid_argument("invalid archive basename");
        }
        // Update text using += to_string(entry.id) + "\t" + entry.basename + "\n".
        text += to_string(entry.id) + "\t" + entry.basename + "\n";
        // Test the condition text.size() > kMaxFileListPayloadBytes.
        if (text.size() > kMaxFileListPayloadBytes) {
            // Reject the invalid input by reporting this exception.
            throw invalid_argument("file-list page exceeds payload limit");
        }
    }
    // Return make_frame( to the caller.
    // Name this field, choice or argument: k File List.
    return make_frame(kFileList, vector<uint8_t>(text.begin(), text.end()));
}

vector<uint8_t> make_data_packet(
    const array<float, kWaveformSamples>& waveform,
    const array<float, kSpectrumSamples>& spectrum) {
    // Declare payload for this operation.
    vector<uint8_t> payload;
    // Call payload.reserve with the arguments shown here.
    payload.reserve(kDataPayloadBytes);
    // Visit the specified items/indexes in order.
    for (const auto sample : waveform) {
        // Test the condition !isfinite(sample).
        if (!isfinite(sample)) {
            // Reject the invalid input by reporting this exception.
            throw invalid_argument("non-finite waveform sample");
        }
        // Call append_float_be with the arguments shown here.
        append_float_be(payload, sample);
    }
    // Visit the specified items/indexes in order.
    for (const auto magnitude : spectrum) {
        // Test the condition !isfinite(magnitude) || magnitude < 0.0F.
        if (!isfinite(magnitude) || magnitude < 0.0F) {
            // Reject the invalid input by reporting this exception.
            throw invalid_argument("invalid spectrum magnitude");
        }
        // Call append_float_be with the arguments shown here.
        append_float_be(payload, magnitude);
    }
    // Return make_frame(kData, payload) to the caller.
    return make_frame(kData, payload);
}

// Frame validation and decoding.

bool valid_frame_payload(uint8_t type, size_t length) {
    // Choose one branch from the supplied command/state value.
    switch (type) {
        // Handle the kData choice in this switch.
        case kData: return length == kDataPayloadBytes;
        // Handle the kFileList choice in this switch.
        case kFileList: return length <= kMaxFileListPayloadBytes;
        // Handle the kState choice in this switch.
        case kState: return length == kStatePayloadBytes;
        // Handle the kCommandResult choice in this switch.
        case kCommandResult: return length == kCommandResultPayloadBytes;
        // Handle values not matched by an earlier case.
        default: return false;
    }
}

bool valid_utf8(const string& value) {
    // Initialize index to 0.
    size_t index = 0;
    // Repeat this block while its condition remains true; recheck shared state on each pass.
    while (index < value.size()) {
        // Initialize first to static_cast<unsigned char>(value[index]).
        const auto first = static_cast<unsigned char>(value[index]);
        // Initialize continuation count to 0.
        size_t continuation_count = 0;
        // Initialize code point to 0.
        uint32_t code_point = 0;
        // Test the condition first <= 0x7f.
        if (first <= 0x7f) {
            // Advance this index/counter for the next item.
            ++index;
            // Skip the rest of this pass and check the next loop iteration.
            continue;
        }
        // Test the condition first >= 0xc2 && first <= 0xdf.
        if (first >= 0xc2 && first <= 0xdf) {
            // Set continuation count to 1.
            continuation_count = 1;
            // Set code point to first & 0x1f.
            code_point = first & 0x1f;
        // Follow the alternative path when the previous condition is false.
        } else if (first >= 0xe0 && first <= 0xef) {
            // Set continuation count to 2.
            continuation_count = 2;
            // Set code point to first & 0x0f.
            code_point = first & 0x0f;
        // Follow the alternative path when the previous condition is false.
        } else if (first >= 0xf0 && first <= 0xf4) {
            // Set continuation count to 3.
            continuation_count = 3;
            // Set code point to first & 0x07.
            code_point = first & 0x07;
        // Follow the alternative path when the previous condition is false.
        } else {
            // Report failure or no available item to the caller.
            return false;
        }
        // Test the condition index + continuation_count >= value.size(). If true, report failure or no available item to the caller.
        if (index + continuation_count >= value.size()) return false;
        // Visit the specified items/indexes in order.
        for (size_t offset = 1; offset <= continuation_count; ++offset) {
            // Initialize next to static_cast<unsigned char>(value[index + offset]).
            const auto next = static_cast<unsigned char>(value[index + offset]);
            // Test the condition (next & 0xc0) != 0x80. If true, report failure or no available item to the caller.
            if ((next & 0xc0) != 0x80) return false;
            // Set code point to (code_point << 6) | (next & 0x3f).
            code_point = (code_point << 6) | (next & 0x3f);
        }
        // Test the condition (continuation_count == 2 && code_point < 0x800) ||.
        if ((continuation_count == 2 && code_point < 0x800) ||
            (continuation_count == 3 && code_point < 0x10000) ||
            (code_point >= 0xd800 && code_point <= 0xdfff) ||
            code_point > 0x10ffff) {
            // Report failure or no available item to the caller.
            return false;
        }
        // Update index using += continuation_count + 1.
        index += continuation_count + 1;
    }
    // Report success, readiness or an available result to the caller.
    return true;
}

bool FrameDecoder::append(const uint8_t* bytes, size_t size) {
    // Initialize k Max Buffered Bytes to 1024 * 1024.
    constexpr size_t kMaxBufferedBytes = 1024 * 1024;
    // Test the condition size > kMaxBufferedBytes ||.
    // Call buffer_.size with the arguments shown here.
    if (size > kMaxBufferedBytes || buffer_.size() > kMaxBufferedBytes - size) {
        // Set failed to true.
        failed_ = true;
        // Report failure or no available item to the caller.
        return false;
    }
    // Call buffer_.insert with the arguments shown here.
    buffer_.insert(buffer_.end(), bytes, bytes + size);
    // Report success, readiness or an available result to the caller.
    return true;
}

bool FrameDecoder::next(Frame& frame) {
    // Test the condition failed_ || buffer_.empty(). If true, report failure or no available item to the caller.
    if (failed_ || buffer_.empty()) return false;
    // Initialize type to buffer_[0].
    const auto type = buffer_[0];
    // Test the condition type == kStatus.
    if (type == kStatus) {
        // Test the condition buffer_.size() < kStatusFrameBytes. If true, report failure or no available item to the caller.
        if (buffer_.size() < kStatusFrameBytes) return false;
        // Set frame.type to type.
        frame.type = type;
        // Call buffer_.begin with the arguments shown here.
        frame.payload.assign(buffer_.begin() + 1, buffer_.begin() + kStatusFrameBytes);
        // Call buffer_.erase with the arguments shown here.
        // Call buffer_.begin with the arguments shown here.
        buffer_.erase(buffer_.begin(), buffer_.begin() + kStatusFrameBytes);
        // Report success, readiness or an available result to the caller.
        return true;
    }
    // Test the condition buffer_.size() < kHeaderBytes. If true, report failure or no available item to the caller.
    if (buffer_.size() < kHeaderBytes) return false;
    // Initialize length to read_u32_be(buffer_.data() + 1).
    const auto length = read_u32_be(buffer_.data() + 1);
    // Test the condition length > kMaxPayloadBytes || !valid_frame_payload(type, length).
    if (length > kMaxPayloadBytes || !valid_frame_payload(type, length)) {
        // Set failed to true.
        failed_ = true;
        // Report failure or no available item to the caller.
        return false;
    }
    // Initialize frame size to kHeaderBytes + static_cast<size_t>(length).
    const auto frame_size = kHeaderBytes + static_cast<size_t>(length);
    // Test the condition buffer_.size() < frame_size. If true, report failure or no available item to the caller.
    if (buffer_.size() < frame_size) return false;
    // Set frame.type to type.
    frame.type = type;
    // Call buffer_.begin with the arguments shown here.
    frame.payload.assign(buffer_.begin() + kHeaderBytes, buffer_.begin() + frame_size);
    // Call buffer_.erase with the arguments shown here.
    buffer_.erase(buffer_.begin(), buffer_.begin() + frame_size);
    // Report success, readiness or an available result to the caller.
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
    // Test the condition text.empty(). If true, report failure or no available item to the caller.
    if (text.empty()) return false;
    // Set value to 0.
    value = 0;
    // Visit the specified items/indexes in order.
    for (char character : text) {
        // Test the condition character < '0' || character > '9'. If true, report failure or no available item to the caller.
        if (character < '0' || character > '9') return false;
        // Initialize digit to character - '0'.
        unsigned digit = character - '0';
        // Test the condition value > (UINT32_MAX - digit) / 10. If true, report failure or no available item to the caller.
        if (value > (UINT32_MAX - digit) / 10) return false;
        // Set value to value * 10 + digit.
        value = value * 10 + digit;
    }
    // Report success, readiness or an available result to the caller.
    return true;
}

// Declare result for this operation.
bool parse_file_list(const vector<uint8_t>& payload, FileListPacket& result) {
    // Test the condition payload.size() > kMaxFileListPayloadBytes. If true, report failure or no available item to the caller.
    if (payload.size() > kMaxFileListPayloadBytes) return false;
    const string text(payload.begin(), payload.end());
    // Test the condition !valid_utf8(text). If true, report failure or no available item to the caller.
    if (!valid_utf8(text)) return false;
    // Initialize first newline to text.find('\n').
    const auto first_newline = text.find('\n');
    // Test the condition first_newline == string::npos ||.
    // Call text.compare with the arguments shown here.
    if (first_newline == string::npos || text.compare(0, 12, "next_cursor=") != 0) {
        // Report failure or no available item to the caller.
        return false;
    }
    // Initialize cursor text to text.substr(12, first_newline - 12).
    string cursor_text = text.substr(12, first_newline - 12);
    // Test the condition !parse_decimal_id(cursor_text, result.next_cursor). If true, report failure or no available item to the caller.
    if (!parse_decimal_id(cursor_text, result.next_cursor)) return false;

    // Discard the previous contents/state of this object.
    result.entries.clear();
    // Declare seen ids for this operation.
    vector<uint32_t> seen_ids;
    // Initialize start to first_newline + 1.
    size_t start = first_newline + 1;
    // Repeat this block while its condition remains true; recheck shared state on each pass.
    while (start < text.size()) {
        // Initialize end to text.find('\n', start).
        const auto end = text.find('\n', start);
        // Test the condition end == string::npos. If true, report failure or no available item to the caller.
        if (end == string::npos) return false;
        // Initialize tab to text.find('\t', start).
        const auto tab = text.find('\t', start);
        // Test the condition tab == string::npos || tab >= end. If true, report failure or no available item to the caller.
        if (tab == string::npos || tab >= end) return false;
        // Initialize id to 0.
        uint32_t id = 0;
        // Initialize id text to text.substr(start, tab - start).
        string id_text = text.substr(start, tab - start);
        // Test the condition !parse_decimal_id(id_text, id) || id == 0. If true, report failure or no available item to the caller.
        if (!parse_decimal_id(id_text, id) || id == 0) return false;
        // Initialize name to text.substr(tab + 1, end - tab - 1).
        const auto name = text.substr(tab + 1, end - tab - 1);
        // Test the condition name.empty() || name.size() > kMaxBasenameBytes ||.
        // Call name.find_first_of with the arguments shown here.
        // Call find with the arguments shown here.
        if (name.empty() || name.size() > kMaxBasenameBytes ||
            name.find_first_of("\t\r/\\") != string::npos ||
            name == "." || name == ".." ||
            result.entries.size() == kMaxFileListEntries ||
            find(seen_ids.begin(), seen_ids.end(), id) != seen_ids.end()) {
            // Report failure or no available item to the caller.
            return false;
        }
        // Append the owned item at the back of this container.
        seen_ids.push_back(id);
        // Append the owned item at the back of this container.
        result.entries.push_back({id, name});
        // Set start to end + 1.
        start = end + 1;
    }
    // Report success, readiness or an available result to the caller.
    return true;
}

// Declare state for this operation.
bool decode_state(const vector<uint8_t>& payload, State& state) {
    // Test the condition payload.size() != kStatePayloadBytes ||.
    // Call read_u16_be with the arguments shown here.
    if (payload.size() != kStatePayloadBytes ||
        payload[0] != kProtocolVersion || payload[1] > 5 ||
        payload[2] > 2 || !valid_gain_code(payload[3]) ||
        payload[4] > 0x1f || payload[5] > 19 ||
        read_u16_be(payload.data() + 6) != 0) {
        // Report failure or no available item to the caller.
        return false;
    }
    // Set state.transport to static_cast<Transport>(payload[1]).
    state.transport = static_cast<Transport>(payload[1]);
    // Set state.filter to payload[2].
    state.filter = payload[2];
    // Set state.gain to payload[3].
    state.gain = payload[3];
    // Set state.storage flags to payload[4].
    state.storage_flags = payload[4];
    // Set state.error code to payload[5].
    state.error_code = payload[5];
    // Set state.active session to read_u32_be(payload.data() + 8).
    state.active_session = read_u32_be(payload.data() + 8);
    // Set state.dropped telemetry to read_u32_be(payload.data() + 12).
    state.dropped_telemetry = read_u32_be(payload.data() + 12);
    // Set state.recording overruns to read_u32_be(payload.data() + 16).
    state.recording_overruns = read_u32_be(payload.data() + 16);
    // Report success, readiness or an available result to the caller.
    return true;
}

// Declare result for this operation.
bool decode_command_result(const vector<uint8_t>& payload, CommandResult& result) {
    // Test the condition payload.size() != kCommandResultPayloadBytes ||.
    // Call read_u16_be with the arguments shown here.
    if (payload.size() != kCommandResultPayloadBytes ||
        payload[0] < 1 || payload[0] > 9 || payload[1] > 3 ||
        read_u16_be(payload.data() + 2) != 0) {
        // Report failure or no available item to the caller.
        return false;
    }
    // Set result.command to static_cast<CommandType>(payload[0]).
    result.command = static_cast<CommandType>(payload[0]);
    // Set result.result to static_cast<Result>(payload[1]).
    result.result = static_cast<Result>(payload[1]);
    // Set result.detail to read_u32_be(payload.data() + 4).
    result.detail = read_u32_be(payload.data() + 4);
    // Report success, readiness or an available result to the caller.
    return true;
}

}

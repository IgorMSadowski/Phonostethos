/**
 * protocol.cpp implements the binary protocol declared in protocol.h.
 * The server calls these functions to build and read TCP packets.
 * The GUI's protocol.dart uses the same byte layout.
 */

#include "phonostethos/protocol.h" // Include the packet types and function declarations implemented here.

#include <arpa/inet.h> // Provide ntohl for converting a network-order integer.
#include <algorithm> // Provide find for checking duplicate archive IDs.
#include <cmath> // Provide isfinite for checking waveform and FFT values.
#include <cstring> // Provide memcpy for reading integer and floating-point bit patterns.
#include <limits> // Provide the floating-point format checks used by serialization.
#include <stdexcept> // Provide invalid_argument for invalid outgoing packets.

namespace phono::protocol {
using namespace std; // Use standard library names locally in this source file.

// Byte order used on the TCP connection.

uint32_t read_u32_be(const uint8_t* bytes) { // Decode the four-byte network-order value named in the Network flowchart.
    uint32_t network_value = 0; // Local storage; the incoming byte address need not be aligned.
    /* API: memcpy(destination, source, byte_count)
     * Copy the four bytes into an aligned integer without dereferencing an
     * unaligned integer pointer or violating the C++ aliasing rules.
     */
    memcpy(&network_value, bytes, sizeof(network_value)); // Preserve the received bit pattern.
    /* API: ntohl(network_value)
     * Documentation: https://man7.org/linux/man-pages/man3/ntohl.3.html
     * Convert an unsigned 32-bit integer from network (big-endian) byte order
     * to this CPU's byte order. It is a pure conversion and reports no error.
     */
    return ntohl(network_value); // Return the same numeric value on either CPU byte order.
} // End the big-endian 32-bit decoder. // End this block, declaration or argument list.

uint16_t read_u16_be(const uint8_t* bytes) { // Finish the parameters/condition and enter the block below.
    return static_cast<uint16_t>( // Return static_cast<uint16_t>( to the caller.
        (static_cast<uint16_t>(bytes[0]) << 8) | bytes[1]); // Complete the call above with these remaining arguments.
} // End this block, declaration or argument list.

void append_u16_be(vector<uint8_t>& out, // Pass this next argument/value to the call or initializer above.
                          uint16_t value) { // Declare value for this operation.
    out.push_back(static_cast<uint8_t>(value >> 8)); // Append the owned item at the back of this container.
    out.push_back(static_cast<uint8_t>(value)); // Append the owned item at the back of this container.
} // End this block, declaration or argument list.

void append_u32_be(vector<uint8_t>& out, uint32_t value) { // Append a 32-bit value in big-endian order.
    out.push_back(static_cast<uint8_t>(value >> 24)); // Write bits 31 through 24 first.
    out.push_back(static_cast<uint8_t>(value >> 16)); // Write bits 23 through 16.
    out.push_back(static_cast<uint8_t>(value >> 8)); // Write bits 15 through 8.
    out.push_back(static_cast<uint8_t>(value)); // Write bits 7 through 0 last.
}

// Preserve the IEEE-754 bit pattern when converting network bytes to a float.
float read_float_be(const uint8_t* bytes) { // Finish the parameters/condition and enter the block below.
    static_assert(sizeof(float) == 4 && numeric_limits<float>::is_iec559, // Call static_assert with the arguments shown here.
                  "protocol requires IEEE-754 binary32"); // Complete the call above with these remaining arguments.
    const uint32_t bits = read_u32_be(bytes); // Initialize bits to read_u32_be(bytes).
    float value = 0.0F; // Initialize value to 0.0F.
    memcpy(&value, &bits, sizeof(value)); // Call memcpy with the arguments shown here.
    return value; // Return value to the caller.
} // End this block, declaration or argument list.

void append_float_be(vector<uint8_t>& out, float value) { // Finish the parameters/condition and enter the block below.
    static_assert(sizeof(float) == 4 && numeric_limits<float>::is_iec559, // Call static_assert with the arguments shown here.
                  "protocol requires IEEE-754 binary32"); // Complete the call above with these remaining arguments.
    uint32_t bits = 0; // Initialize bits to 0.
    memcpy(&bits, &value, sizeof(bits)); // Call memcpy with the arguments shown here.
    append_u32_be(out, bits); // Call append_u32_be with the arguments shown here.
} // End this block, declaration or argument list.

// GUI commands and gain codes.

vector<uint8_t> make_command_packet(CommandPacket command) { // Finish the parameters/condition and enter the block below.
    vector<uint8_t> packet; // Declare packet for this operation.
    packet.reserve(kCommandBytes); // Call packet.reserve with the arguments shown here.
    packet.push_back(static_cast<uint8_t>(command.cmd_type)); // Append the owned item at the back of this container.
    append_u32_be(packet, command.value); // Call append_u32_be with the arguments shown here.
    return packet; // Return packet to the caller.
} // End this block, declaration or argument list.

bool decode_command(const uint8_t* bytes, size_t size, // Pass this next argument/value to the call or initializer above.
                           CommandPacket& command) { // Declare command for this operation.
    if (size != kCommandBytes || bytes[0] < 1 || bytes[0] > 9) return false; // Test the condition size != kCommandBytes || bytes[0] < 1 || bytes[0] > 9. If true, report failure or no available item to the caller.
    command.cmd_type = static_cast<CommandType>(bytes[0]); // Set command.cmd type to static_cast<CommandType>(bytes[0]).
    command.value = read_u32_be(bytes + 1); // Set command.value to read_u32_be(bytes + 1).
    return true; // Report success, readiness or an available result to the caller.
} // End this block, declaration or argument list.

bool valid_gain_code(uint32_t code) { // Finish the parameters/condition and enter the block below.
    return (code >= 1 && code <= 20) || code == GAIN_HALF || // Return (code >= 1 && code <= 20) || code == GAIN_HALF || to the caller.
           code == GAIN_THREE_QUARTERS || code == GAIN_FOUR_FIFTHS; // Continue checking the file/state comparison; no value is assigned here.
} // End this block, declaration or argument list.

float gain_multiplier(uint32_t code) { // Finish the parameters/condition and enter the block below.
    switch (code) { // Choose one branch from the supplied command/state value.
        case GAIN_HALF: return 0.5F; // Handle the GAIN_HALF choice in this switch.
        case GAIN_THREE_QUARTERS: return 0.75F; // Handle the GAIN_THREE_QUARTERS choice in this switch.
        case GAIN_FOUR_FIFTHS: return 0.8F; // Handle the GAIN_FOUR_FIFTHS choice in this switch.
        default: // Handle values not matched by an earlier case.
            if (valid_gain_code(code)) return static_cast<float>(code); // Test the condition valid_gain_code(code). If true, return static_cast<float>(code) to the caller.
            return 1.0F; // Return 1.0F to the caller.
    } // End this block, declaration or argument list.
} // End this block, declaration or argument list.

bool valid_command_value(const CommandPacket& command) { // Finish the parameters/condition and enter the block below.
    switch (command.cmd_type) { // Choose one branch from the supplied command/state value.
        case CommandType::SET_MODE: return command.value <= 2; // Handle the CommandType::SET_MODE choice in this switch.
        case CommandType::SET_GAIN: return valid_gain_code(command.value); // Handle the CommandType::SET_GAIN choice in this switch.
        case CommandType::PLAY_AUDIO: // Handle the CommandType::PLAY_AUDIO choice in this switch.
        case CommandType::GET_ARCHIVE: // Handle the CommandType::GET_ARCHIVE choice in this switch.
        case CommandType::DELETE_RECORDING: // Handle the CommandType::DELETE_RECORDING choice in this switch.
            return true; // Report success, readiness or an available result to the caller.
        case CommandType::START_REC: // Handle the CommandType::START_REC choice in this switch.
        case CommandType::STOP_REC: // Handle the CommandType::STOP_REC choice in this switch.
        case CommandType::STOP_PLAYBACK: // Handle the CommandType::STOP_PLAYBACK choice in this switch.
        case CommandType::EJECT_USB: // Handle the CommandType::EJECT_USB choice in this switch.
            return command.value == 0; // Return command.value == 0 to the caller.
    } // End this block, declaration or argument list.
    return false; // Report failure or no available item to the caller.
} // End this block, declaration or argument list.

// Frames sent back to the GUI.

vector<uint8_t> make_frame( // Begin this function/widget call; its arguments follow below.
    uint8_t type, const vector<uint8_t>& payload) { // Declare type for this operation.
    if (type == kStatus || payload.size() > kMaxPayloadBytes) { // Test the condition type == kStatus || payload.size() > kMaxPayloadBytes.
        throw invalid_argument("invalid length-prefixed frame"); // Reject the invalid input by reporting this exception.
    } // End this block, declaration or argument list.
    vector<uint8_t> packet; // Declare packet for this operation.
    packet.reserve(kHeaderBytes + payload.size()); // Call packet.reserve with the arguments shown here.
    packet.push_back(type); // Append the owned item at the back of this container.
    append_u32_be(packet, static_cast<uint32_t>(payload.size())); // Call append_u32_be with the arguments shown here.
    packet.insert(packet.end(), payload.begin(), payload.end()); // Call packet.insert with the arguments shown here.
    return packet; // Return packet to the caller.
} // End this block, declaration or argument list.

vector<uint8_t> make_status_packet(const StatusPacket& status) { // Finish the parameters/condition and enter the block below.
    return {kStatus, status.storage_mounted, status.allow_record, // Return {kStatus, status.storage_mounted, status.allow_record, to the caller.
            status.allow_playback, status.error_code}; // Complete this expression or declaration.
} // End this block, declaration or argument list.

vector<uint8_t> make_state_packet(const State& state) { // Finish the parameters/condition and enter the block below.
    vector<uint8_t> payload; // Declare payload for this operation.
    payload.reserve(kStatePayloadBytes); // Call payload.reserve with the arguments shown here.
    payload.push_back(kProtocolVersion); // Append the owned item at the back of this container.
    payload.push_back(static_cast<uint8_t>(state.transport)); // Append the owned item at the back of this container.
    payload.push_back(state.filter); // Append the owned item at the back of this container.
    payload.push_back(state.gain); // Append the owned item at the back of this container.
    payload.push_back(state.storage_flags); // Append the owned item at the back of this container.
    payload.push_back(state.error_code); // Append the owned item at the back of this container.
    append_u16_be(payload, 0); // Call append_u16_be with the arguments shown here.
    append_u32_be(payload, state.active_session); // Call append_u32_be with the arguments shown here.
    append_u32_be(payload, state.dropped_telemetry); // Call append_u32_be with the arguments shown here.
    append_u32_be(payload, state.recording_overruns); // Call append_u32_be with the arguments shown here.
    return make_frame(kState, payload); // Return make_frame(kState, payload) to the caller.
} // End this block, declaration or argument list.

vector<uint8_t> make_command_result_packet( // Begin this function/widget call; its arguments follow below.
    const CommandResult& result) { // Declare result for this operation.
    vector<uint8_t> payload; // Declare payload for this operation.
    payload.reserve(kCommandResultPayloadBytes); // Call payload.reserve with the arguments shown here.
    payload.push_back(static_cast<uint8_t>(result.command)); // Append the owned item at the back of this container.
    payload.push_back(static_cast<uint8_t>(result.result)); // Append the owned item at the back of this container.
    append_u16_be(payload, 0); // Call append_u16_be with the arguments shown here.
    append_u32_be(payload, result.detail); // Call append_u32_be with the arguments shown here.
    return make_frame(kCommandResult, payload); // Return make_frame(kCommandResult, payload) to the caller.
} // End this block, declaration or argument list.

vector<uint8_t> make_file_list_packet( // Begin this function/widget call; its arguments follow below.
    uint32_t next_cursor, const vector<FileEntry>& entries) { // Declare next cursor for this operation.
    if (entries.size() > kMaxFileListEntries) { // Test the condition entries.size() > kMaxFileListEntries.
        throw invalid_argument("too many file-list entries"); // Reject the invalid input by reporting this exception.
    } // End this block, declaration or argument list.
    string text = "next_cursor=" + to_string(next_cursor) + "\n"; // Initialize text to "next_cursor=" + to_string(next_cursor) + "\n".
    for (const auto& entry : entries) { // Visit the specified items/indexes in order.
        if (entry.id == 0 || entry.basename.empty() || // Test the condition entry.id == 0 || entry.basename.empty() ||.
            entry.basename.size() > kMaxBasenameBytes || // Continue this calculation/condition with the next line.
            !valid_utf8(entry.basename) || // Continue this calculation/condition with the next line.
            entry.basename.size() < 4 || // Continue this calculation/condition with the next line.
            entry.basename.compare(entry.basename.size() - 4, 4, ".wav") != 0 || // Continue this calculation/condition with the next line.
            entry.basename.find_first_of("\t\r\n/\\") != string::npos || // Continue this calculation/condition with the next line.
            entry.basename == "." || entry.basename == "..") { // Continue checking the file/state comparison; no value is assigned here.
            throw invalid_argument("invalid archive basename"); // Reject the invalid input by reporting this exception.
        } // End this block, declaration or argument list.
        text += to_string(entry.id) + "\t" + entry.basename + "\n"; // Update text using += to_string(entry.id) + "\t" + entry.basename + "\n".
        if (text.size() > kMaxFileListPayloadBytes) { // Test the condition text.size() > kMaxFileListPayloadBytes.
            throw invalid_argument("file-list page exceeds payload limit"); // Reject the invalid input by reporting this exception.
        } // End this block, declaration or argument list.
    } // End this block, declaration or argument list.
    return make_frame( // Return make_frame( to the caller.
        kFileList, // Name this field, choice or argument: k File List.
        vector<uint8_t>(text.begin(), text.end())); // Complete the call above with these remaining arguments.
} // End this block, declaration or argument list.

vector<uint8_t> make_data_packet( // Begin this function/widget call; its arguments follow below.
    const array<float, kWaveformSamples>& waveform, // Pass this next argument/value to the call or initializer above.
    const array<float, kSpectrumSamples>& spectrum) { // Finish the parameters/condition and enter the block below.
    vector<uint8_t> payload; // Declare payload for this operation.
    payload.reserve(kDataPayloadBytes); // Call payload.reserve with the arguments shown here.
    for (const auto sample : waveform) { // Visit the specified items/indexes in order.
        if (!isfinite(sample)) { // Test the condition !isfinite(sample).
            throw invalid_argument("non-finite waveform sample"); // Reject the invalid input by reporting this exception.
        } // End this block, declaration or argument list.
        append_float_be(payload, sample); // Call append_float_be with the arguments shown here.
    } // End this block, declaration or argument list.
    for (const auto magnitude : spectrum) { // Visit the specified items/indexes in order.
        if (!isfinite(magnitude) || magnitude < 0.0F) { // Test the condition !isfinite(magnitude) || magnitude < 0.0F.
            throw invalid_argument("invalid spectrum magnitude"); // Reject the invalid input by reporting this exception.
        } // End this block, declaration or argument list.
        append_float_be(payload, magnitude); // Call append_float_be with the arguments shown here.
    } // End this block, declaration or argument list.
    return make_frame(kData, payload); // Return make_frame(kData, payload) to the caller.
} // End this block, declaration or argument list.

// Frame validation and decoding.

bool valid_frame_payload(uint8_t type, size_t length) { // Finish the parameters/condition and enter the block below.
    switch (type) { // Choose one branch from the supplied command/state value.
        case kData: return length == kDataPayloadBytes; // Handle the kData choice in this switch.
        case kFileList: return length <= kMaxFileListPayloadBytes; // Handle the kFileList choice in this switch.
        case kState: return length == kStatePayloadBytes; // Handle the kState choice in this switch.
        case kCommandResult: return length == kCommandResultPayloadBytes; // Handle the kCommandResult choice in this switch.
        default: return false; // Handle values not matched by an earlier case.
    } // End this block, declaration or argument list.
} // End this block, declaration or argument list.

bool valid_utf8(const string& value) { // Finish the parameters/condition and enter the block below.
    size_t index = 0; // Initialize index to 0.
    while (index < value.size()) { // Repeat this block while its condition remains true; recheck shared state on each pass.
        const auto first = static_cast<unsigned char>(value[index]); // Initialize first to static_cast<unsigned char>(value[index]).
        size_t continuation_count = 0; // Initialize continuation count to 0.
        uint32_t code_point = 0; // Initialize code point to 0.
        if (first <= 0x7f) { // Test the condition first <= 0x7f.
            ++index; // Advance this index/counter for the next item.
            continue; // Skip the rest of this pass and check the next loop iteration.
        } // End this block, declaration or argument list.
        if (first >= 0xc2 && first <= 0xdf) { // Test the condition first >= 0xc2 && first <= 0xdf.
            continuation_count = 1; // Set continuation count to 1.
            code_point = first & 0x1f; // Set code point to first & 0x1f.
        } else if (first >= 0xe0 && first <= 0xef) { // Follow the alternative path when the previous condition is false.
            continuation_count = 2; // Set continuation count to 2.
            code_point = first & 0x0f; // Set code point to first & 0x0f.
        } else if (first >= 0xf0 && first <= 0xf4) { // Follow the alternative path when the previous condition is false.
            continuation_count = 3; // Set continuation count to 3.
            code_point = first & 0x07; // Set code point to first & 0x07.
        } else { // Follow the alternative path when the previous condition is false.
            return false; // Report failure or no available item to the caller.
        } // End this block, declaration or argument list.
        if (index + continuation_count >= value.size()) return false; // Test the condition index + continuation_count >= value.size(). If true, report failure or no available item to the caller.
        for (size_t offset = 1; offset <= continuation_count; ++offset) { // Visit the specified items/indexes in order.
            const auto next = static_cast<unsigned char>(value[index + offset]); // Initialize next to static_cast<unsigned char>(value[index + offset]).
            if ((next & 0xc0) != 0x80) return false; // Test the condition (next & 0xc0) != 0x80. If true, report failure or no available item to the caller.
            code_point = (code_point << 6) | (next & 0x3f); // Set code point to (code_point << 6) | (next & 0x3f).
        } // End this block, declaration or argument list.
        if ((continuation_count == 2 && code_point < 0x800) || // Test the condition (continuation_count == 2 && code_point < 0x800) ||.
            (continuation_count == 3 && code_point < 0x10000) || // Continue this calculation/condition with the next line.
            (code_point >= 0xd800 && code_point <= 0xdfff) || // Continue this calculation/condition with the next line.
            code_point > 0x10ffff) { // Finish the parameters/condition and enter the block below.
            return false; // Report failure or no available item to the caller.
        } // End this block, declaration or argument list.
        index += continuation_count + 1; // Update index using += continuation_count + 1.
    } // End this block, declaration or argument list.
    return true; // Report success, readiness or an available result to the caller.
} // End this block, declaration or argument list.

bool FrameDecoder::append(const uint8_t* bytes, size_t size) { // Finish the parameters/condition and enter the block below.
    constexpr size_t kMaxBufferedBytes = 1024 * 1024; // Initialize k Max Buffered Bytes to 1024 * 1024.
    if (size > kMaxBufferedBytes || // Test the condition size > kMaxBufferedBytes ||.
        buffer_.size() > kMaxBufferedBytes - size) { // Call buffer_.size with the arguments shown here.
        failed_ = true; // Set failed to true.
        return false; // Report failure or no available item to the caller.
    } // End this block, declaration or argument list.
    buffer_.insert(buffer_.end(), bytes, bytes + size); // Call buffer_.insert with the arguments shown here.
    return true; // Report success, readiness or an available result to the caller.
} // End this block, declaration or argument list.

bool FrameDecoder::next(Frame& frame) { // Finish the parameters/condition and enter the block below.
    if (failed_ || buffer_.empty()) return false; // Test the condition failed_ || buffer_.empty(). If true, report failure or no available item to the caller.
    const auto type = buffer_[0]; // Initialize type to buffer_[0].
    if (type == kStatus) { // Test the condition type == kStatus.
        if (buffer_.size() < kStatusFrameBytes) return false; // Test the condition buffer_.size() < kStatusFrameBytes. If true, report failure or no available item to the caller.
        frame.type = type; // Set frame.type to type.
        frame.payload.assign(buffer_.begin() + 1, // Pass this next argument/value to the call or initializer above.
                             buffer_.begin() + kStatusFrameBytes); // Call buffer_.begin with the arguments shown here.
        buffer_.erase(buffer_.begin(), // Call buffer_.erase with the arguments shown here.
                      buffer_.begin() + kStatusFrameBytes); // Call buffer_.begin with the arguments shown here.
        return true; // Report success, readiness or an available result to the caller.
    } // End this block, declaration or argument list.
    if (buffer_.size() < kHeaderBytes) return false; // Test the condition buffer_.size() < kHeaderBytes. If true, report failure or no available item to the caller.
    const auto length = read_u32_be(buffer_.data() + 1); // Initialize length to read_u32_be(buffer_.data() + 1).
    if (length > kMaxPayloadBytes || !valid_frame_payload(type, length)) { // Test the condition length > kMaxPayloadBytes || !valid_frame_payload(type, length).
        failed_ = true; // Set failed to true.
        return false; // Report failure or no available item to the caller.
    } // End this block, declaration or argument list.
    const auto frame_size = kHeaderBytes + static_cast<size_t>(length); // Initialize frame size to kHeaderBytes + static_cast<size_t>(length).
    if (buffer_.size() < frame_size) return false; // Test the condition buffer_.size() < frame_size. If true, report failure or no available item to the caller.
    frame.type = type; // Set frame.type to type.
    frame.payload.assign(buffer_.begin() + kHeaderBytes, // Pass this next argument/value to the call or initializer above.
                         buffer_.begin() + frame_size); // Call buffer_.begin with the arguments shown here.
    buffer_.erase(buffer_.begin(), buffer_.begin() + frame_size); // Call buffer_.erase with the arguments shown here.
    return true; // Report success, readiness or an available result to the caller.
} // End this block, declaration or argument list.

bool FrameDecoder::failed() const { // Report whether a malformed frame stopped the decoder.
    return failed_; // Return the decoder's current failure flag.
}

size_t FrameDecoder::buffered_bytes() const { // Report how many received bytes are still buffered.
    return buffer_.size(); // Count bytes that have not yet been consumed.
}

// Decoded message contents.

bool parse_decimal_id(const string& text, uint32_t& value) { // Finish the parameters/condition and enter the block below.
    if (text.empty()) return false; // Test the condition text.empty(). If true, report failure or no available item to the caller.
    value = 0; // Set value to 0.
    for (char character : text) { // Visit the specified items/indexes in order.
        if (character < '0' || character > '9') return false; // Test the condition character < '0' || character > '9'. If true, report failure or no available item to the caller.
        unsigned digit = character - '0'; // Initialize digit to character - '0'.
        if (value > (UINT32_MAX - digit) / 10) return false; // Test the condition value > (UINT32_MAX - digit) / 10. If true, report failure or no available item to the caller.
        value = value * 10 + digit; // Set value to value * 10 + digit.
    } // End this block, declaration or argument list.
    return true; // Report success, readiness or an available result to the caller.
} // End this block, declaration or argument list.

bool parse_file_list(const vector<uint8_t>& payload, // Pass this next argument/value to the call or initializer above.
                            FileListPacket& result) { // Declare result for this operation.
    if (payload.size() > kMaxFileListPayloadBytes) return false; // Test the condition payload.size() > kMaxFileListPayloadBytes. If true, report failure or no available item to the caller.
    const string text(payload.begin(), payload.end()); // Complete the call above with these remaining arguments.
    if (!valid_utf8(text)) return false; // Test the condition !valid_utf8(text). If true, report failure or no available item to the caller.
    const auto first_newline = text.find('\n'); // Initialize first newline to text.find('\n').
    if (first_newline == string::npos || // Test the condition first_newline == string::npos ||.
        text.compare(0, 12, "next_cursor=") != 0) { // Call text.compare with the arguments shown here.
        return false; // Report failure or no available item to the caller.
    } // End this block, declaration or argument list.
    string cursor_text = text.substr(12, first_newline - 12); // Initialize cursor text to text.substr(12, first_newline - 12).
    if (!parse_decimal_id(cursor_text, result.next_cursor)) return false; // Test the condition !parse_decimal_id(cursor_text, result.next_cursor). If true, report failure or no available item to the caller.

    result.entries.clear(); // Discard the previous contents/state of this object.
    vector<uint32_t> seen_ids; // Declare seen ids for this operation.
    size_t start = first_newline + 1; // Initialize start to first_newline + 1.
    while (start < text.size()) { // Repeat this block while its condition remains true; recheck shared state on each pass.
        const auto end = text.find('\n', start); // Initialize end to text.find('\n', start).
        if (end == string::npos) return false; // Test the condition end == string::npos. If true, report failure or no available item to the caller.
        const auto tab = text.find('\t', start); // Initialize tab to text.find('\t', start).
        if (tab == string::npos || tab >= end) return false; // Test the condition tab == string::npos || tab >= end. If true, report failure or no available item to the caller.
        uint32_t id = 0; // Initialize id to 0.
        string id_text = text.substr(start, tab - start); // Initialize id text to text.substr(start, tab - start).
        if (!parse_decimal_id(id_text, id) || id == 0) return false; // Test the condition !parse_decimal_id(id_text, id) || id == 0. If true, report failure or no available item to the caller.
        const auto name = text.substr(tab + 1, end - tab - 1); // Initialize name to text.substr(tab + 1, end - tab - 1).
        if (name.empty() || name.size() > kMaxBasenameBytes || // Test the condition name.empty() || name.size() > kMaxBasenameBytes ||.
            name.find_first_of("\t\r/\\") != string::npos || // Call name.find_first_of with the arguments shown here.
            name == "." || name == ".." || // Continue checking the file/state comparison; no value is assigned here.
            result.entries.size() == kMaxFileListEntries || // Continue this calculation/condition with the next line.
            find(seen_ids.begin(), seen_ids.end(), id) != seen_ids.end()) { // Call find with the arguments shown here.
            return false; // Report failure or no available item to the caller.
        } // End this block, declaration or argument list.
        seen_ids.push_back(id); // Append the owned item at the back of this container.
        result.entries.push_back({id, name}); // Append the owned item at the back of this container.
        start = end + 1; // Set start to end + 1.
    } // End this block, declaration or argument list.
    return true; // Report success, readiness or an available result to the caller.
} // End this block, declaration or argument list.

bool decode_state(const vector<uint8_t>& payload, // Pass this next argument/value to the call or initializer above.
                         State& state) { // Declare state for this operation.
    if (payload.size() != kStatePayloadBytes || // Test the condition payload.size() != kStatePayloadBytes ||.
        payload[0] != kProtocolVersion || payload[1] > 5 || // Continue this calculation/condition with the next line.
        payload[2] > 2 || !valid_gain_code(payload[3]) || // Continue this calculation/condition with the next line.
        payload[4] > 0x1f || payload[5] > 19 || // Continue this calculation/condition with the next line.
        read_u16_be(payload.data() + 6) != 0) { // Call read_u16_be with the arguments shown here.
        return false; // Report failure or no available item to the caller.
    } // End this block, declaration or argument list.
    state.transport = static_cast<Transport>(payload[1]); // Set state.transport to static_cast<Transport>(payload[1]).
    state.filter = payload[2]; // Set state.filter to payload[2].
    state.gain = payload[3]; // Set state.gain to payload[3].
    state.storage_flags = payload[4]; // Set state.storage flags to payload[4].
    state.error_code = payload[5]; // Set state.error code to payload[5].
    state.active_session = read_u32_be(payload.data() + 8); // Set state.active session to read_u32_be(payload.data() + 8).
    state.dropped_telemetry = read_u32_be(payload.data() + 12); // Set state.dropped telemetry to read_u32_be(payload.data() + 12).
    state.recording_overruns = read_u32_be(payload.data() + 16); // Set state.recording overruns to read_u32_be(payload.data() + 16).
    return true; // Report success, readiness or an available result to the caller.
} // End this block, declaration or argument list.

bool decode_command_result(const vector<uint8_t>& payload, // Pass this next argument/value to the call or initializer above.
                                  CommandResult& result) { // Declare result for this operation.
    if (payload.size() != kCommandResultPayloadBytes || // Test the condition payload.size() != kCommandResultPayloadBytes ||.
        payload[0] < 1 || payload[0] > 9 || payload[1] > 3 || // Continue this calculation/condition with the next line.
        read_u16_be(payload.data() + 2) != 0) { // Call read_u16_be with the arguments shown here.
        return false; // Report failure or no available item to the caller.
    } // End this block, declaration or argument list.
    result.command = static_cast<CommandType>(payload[0]); // Set result.command to static_cast<CommandType>(payload[0]).
    result.result = static_cast<Result>(payload[1]); // Set result.result to static_cast<Result>(payload[1]).
    result.detail = read_u32_be(payload.data() + 4); // Set result.detail to read_u32_be(payload.data() + 4).
    return true; // Report success, readiness or an available result to the caller.
} // End this block, declaration or argument list.

} // namespace phono::protocol

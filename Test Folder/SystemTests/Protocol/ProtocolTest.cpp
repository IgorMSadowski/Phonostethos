/**
 * ProtocolTest.cpp - checks Protocol Test with a small repeatable program.
 *
 * CONNECTIONS: The includes below identify the real project APIs/libraries under test. Its Makefile or app/CMakeLists.txt builds this test separately from the production server. Read the neighboring README before running a hardware test.
 *
 * FUNCTIONS:
 * - main(): run this standalone test and return success only if its checks pass.
 */



// Test the actual C++ wire helpers; no socket, microphone or GUI is required.
// Include the protocol class/types used here; defines and validates the client/server binary protocol.
#include "phonostethos/protocol.h"
// Include C-style file/console formatting used by this file.
#include <cstdio>

// Allow the names in this namespace without repeating its prefix.
using namespace phono::protocol;

// Run this standalone test and return success only if its checks pass.
int main() {
    // Declare requested for this operation.
    CommandPacket requested;
    // Set requested.cmd type to CommandType::SET_GAIN.
    requested.cmd_type = CommandType::SET_GAIN;
    // Set requested.value to GAIN_HALF.
    requested.value = GAIN_HALF;
    // Initialize bytes to make_command_packet(requested).
    auto bytes = make_command_packet(requested);
    // Initialize expected to {2, 0, 0, 0, 101}.
    uint8_t expected[5] = {2, 0, 0, 0, 101};
    // Test the condition bytes.size() != 5. If true, return 1 to the caller.
    if (bytes.size() != 5) return 1;
    // Visit the specified items/indexes in order.
    for (int i = 0; i < 5; i++) {
        // Test the condition bytes[i] != expected[i]. If true, return 1 to the caller.
        if (bytes[i] != expected[i]) return 1;
    }
    // Declare decoded for this operation.
    CommandPacket decoded;
    // Test the condition !decode_command(bytes.data(), bytes.size(), decoded) ||.
    // Complete this expression or declaration.
    if (!decode_command(bytes.data(), bytes.size(), decoded) ||
        decoded.value != requested.value || decoded.cmd_type != requested.cmd_type) return 1;
    // Test the condition decode_command(bytes.data(), 4, decoded). If true, return 1 to the caller.
    if (decode_command(bytes.data(), 4, decoded)) return 1;
    std::puts("PASS: five-byte command, big-endian integer and incomplete-command rejection");

    // Initialize codes to {1, 20, GAIN_HALF, GAIN_THREE_QUARTERS, GAIN_FOUR_FIFTHS}.
    unsigned codes[5] = {1, 20, GAIN_HALF, GAIN_THREE_QUARTERS, GAIN_FOUR_FIFTHS};
    // Visit the specified items/indexes in order.
    for (unsigned code : codes) {
        // Declare state for this operation.
        State state;
        // Set state.gain to static_cast<uint8_t>(code).
        state.gain = static_cast<uint8_t>(code);
        // Set state.active session to 0x01020304.
        state.active_session = 0x01020304;
        // Initialize frame bytes to make_state_packet(state).
        auto frame_bytes = make_state_packet(state);
        // Declare decoder for this operation.
        FrameDecoder decoder;
        // Declare frame for this operation.
        Frame frame;
        // Mimic a TCP read containing only the beginning of a header.
        // Test the condition !decoder.append(frame_bytes.data(), 3) || decoder.next(frame). If true, return 1 to the caller.
        if (!decoder.append(frame_bytes.data(), 3) || decoder.next(frame)) return 1;
        // Test the condition !decoder.append(frame_bytes.data() + 3, frame_bytes.size() - 3) ||.
        // Complete this expression or declaration.
        if (!decoder.append(frame_bytes.data() + 3, frame_bytes.size() - 3) ||
            !decoder.next(frame) || frame.type != kState) return 1;
        // Declare result for this operation.
        State result;
        // Test the condition !decode_state(frame.payload, result) || result.gain != code ||.
        // Complete this expression or declaration.
        if (!decode_state(frame.payload, result) || result.gain != code ||
            result.active_session != 0x01020304) return 1;
    }
    // Test the condition valid_gain_code(0) || valid_gain_code(99) || valid_gain_code(104). If true, return 1 to the caller.
    if (valid_gain_code(0) || valid_gain_code(99) || valid_gain_code(104)) return 1;
    std::puts("PASS: fragmented State frame, counters and supported gain codes");

    // Declare status for this operation.
    StatusPacket status;
    // Set status.storage mounted to 1.
    status.storage_mounted = 1;
    // Initialize status bytes to make_status_packet(status).
    auto status_bytes = make_status_packet(status);
    // Declare outcome for this operation.
    CommandResult outcome;
    // Set outcome.command to CommandType::START_REC.
    outcome.command = CommandType::START_REC;
    // Set outcome.result to Result::AcceptedPending.
    outcome.result = Result::AcceptedPending;
    // Initialize result bytes to make_command_result_packet(outcome).
    auto result_bytes = make_command_result_packet(outcome);
    // Call status_bytes.insert with the arguments shown here.
    status_bytes.insert(status_bytes.end(), result_bytes.begin(), result_bytes.end());
    // Declare decoder for this operation.
    FrameDecoder decoder;
    // Declare frame for this operation.
    Frame frame;
    // Test the condition !decoder.append(status_bytes.data(), status_bytes.size()) ||.
    // Complete this expression or declaration.
    if (!decoder.append(status_bytes.data(), status_bytes.size()) ||
        !decoder.next(frame) || frame.type != kStatus || frame.payload.size() != 4 ||
        !decoder.next(frame) || frame.type != kCommandResult) return 1;
    // Declare reply for this operation.
    CommandResult reply;
    // Test the condition !decode_command_result(frame.payload, reply) || reply.result != Result::AcceptedPending ||.
    // Call decoder.next with the arguments shown here.
    if (!decode_command_result(frame.payload, reply) || reply.result != Result::AcceptedPending ||
        decoder.next(frame) || decoder.failed()) return 1;
    std::puts("PASS: combined TCP frames, fixed-size StatusPacket and pending CommandResult");

    // Declare entries for this operation.
    std::vector<FileEntry> entries;
    // Append the owned item at the back of this container.
    entries.push_back({7, "HEART_20261123_120000_000001.wav"});
    // Initialize archive bytes to make_file_list_packet(0, entries).
    auto archive_bytes = make_file_list_packet(0, entries);
    // Declare archive decoder for this operation.
    FrameDecoder archive_decoder;
    // Test the condition !archive_decoder.append(archive_bytes.data(), archive_bytes.size()) ||.
    // Complete this expression or declaration.
    if (!archive_decoder.append(archive_bytes.data(), archive_bytes.size()) ||
        !archive_decoder.next(frame)) return 1;
    // Declare listing for this operation.
    FileListPacket listing;
    // Test the condition !parse_file_list(frame.payload, listing) || listing.entries.size() != 1 ||.
    // Complete this expression or declaration.
    if (!parse_file_list(frame.payload, listing) || listing.entries.size() != 1 ||
        listing.entries[0].id != 7) return 1;
    std::puts("PASS: archive preserves the server's file ID");
    // Return 0 to the caller.
    return 0;
}

/**
 * protocol_test.cpp - checks protocol with a small repeatable program.
 *
 * CONNECTIONS: The includes below identify the real project APIs/libraries under test. Its Makefile or app/CMakeLists.txt builds this test separately from the production server. Read the neighboring README before running a hardware test.
 *
 * FUNCTIONS:
 * - main(): run this standalone test and return success only if its checks pass.
 */



// Include the protocol class/types used here; defines and validates the client/server binary protocol.
#include "phonostethos/protocol.h"

// Include min/max, copying, sorting and other standard algorithms used in this file.
#include <algorithm>
// Include fixed-size sample and byte arrays whose capacity is known at compile time.
#include <array>
// Include trigonometry, square roots, logarithms and finite-value checks.
#include <cmath>
// Include integer types with exact bit widths used by PCM and the binary protocol.
#include <cstdint>
// Include numeric bounds and IEEE-754 representation checks.
#include <limits>
// Provide std::invalid_argument for testing packet validation.
#include <stdexcept>
// Include variable-size byte frames and archive entry lists.
#include <vector>

// Allow the names in this namespace without repeating its prefix.
using namespace std;

// Run this standalone test and return success only if its checks pass.
int main() {
    // Allow the names in this namespace without repeating its prefix.
    using namespace phono::protocol;

    // Initialize length bytes to {0, 0, 0x18, 0}.
    const uint8_t length_bytes[] = {0, 0, 0x18, 0};
    // Test the condition read_u32_be(length_bytes) != 6144. If true, return 1 to the caller.
    if (read_u32_be(length_bytes) != 6144) return 1;

    // Declare integer for this operation.
    vector<uint8_t> integer;
    // Call append_u32_be with the arguments shown here.
    append_u32_be(integer, 0x12345678);
    // Test the condition integer != vector<uint8_t>{0x12, 0x34, 0x56, 0x78}.
    if (integer != vector<uint8_t>{0x12, 0x34, 0x56, 0x78}) {
        // Return 2 to the caller.
        return 2;
    }

    // Declare command for this operation.
    CommandPacket command{};
    // Complete this expression or declaration.
    const array<uint8_t, 5> gain_command{2, 0, 0, 0, 2};
    // Test the condition !decode_command(gain_command.data(), gain_command.size(), command) ||.
    if (!decode_command(gain_command.data(), gain_command.size(), command) ||
        command.cmd_type != CommandType::SET_GAIN || command.value != 2) {
        // Return 3 to the caller.
        return 3;
    }
    // Test the condition decode_command(gain_command.data(), gain_command.size() - 1, command).
    if (decode_command(gain_command.data(), gain_command.size() - 1, command)) {
        // Return 4 to the caller.
        return 4;
    }

    // Initialize status to make_status_packet(StatusPacket{0}).
    const auto status = make_status_packet(StatusPacket{0});
    // Test the condition status != vector<uint8_t>{kStatus, 0, 0, 0, 0}. If true, return 5 to the caller.
    if (status != vector<uint8_t>{kStatus, 0, 0, 0, 0}) return 5;

    // Complete this expression or declaration.
    array<float, kWaveformSamples> waveform{};
    // Complete this expression or declaration.
    array<float, kSpectrumSamples> spectrum{};
    // Set waveform[0] to 1.0F.
    waveform[0] = 1.0F;
    // Set waveform[1] to -1.0F.
    waveform[1] = -1.0F;
    // Set spectrum[0] to 0.5F.
    spectrum[0] = 0.5F;
    // Initialize data to make_data_packet(waveform, spectrum).
    const auto data = make_data_packet(waveform, spectrum);
    // Test the condition data.size() != kHeaderBytes + kDataPayloadBytes ||.
    // Call read_u32_be with the arguments shown here.
    if (data.size() != kHeaderBytes + kDataPayloadBytes ||
        read_u32_be(data.data() + 1) != kDataPayloadBytes ||
        data[5] != 0x3f || data[6] != 0x80 || data[7] != 0 ||
        data[8] != 0 || data[9] != 0xbf || data[10] != 0x80 ||
        data[11] != 0 || data[12] != 0) {
        // Return 9 to the caller.
        return 9;
    }

    // Declare state for this operation.
    State state;
    // Set state.transport to Transport::Live.
    state.transport = Transport::Live;
    // Set state.filter to 1.
    state.filter = 1;
    // Set state.gain to 3.
    state.gain = 3;
    // Initialize state packet to make_state_packet(state).
    const auto state_packet = make_state_packet(state);
    // Test the condition state_packet.size() != 25 || state_packet[0] != kState ||.
    // Call read_u32_be with the arguments shown here.
    if (state_packet.size() != 25 || state_packet[0] != kState ||
        read_u32_be(state_packet.data() + 1) != kStatePayloadBytes) {
        // Return 10 to the caller.
        return 10;
    }
    // Declare state decoder for this operation.
    FrameDecoder state_decoder;
    // Declare state frame for this operation.
    Frame state_frame;
    // Visit the specified items/indexes in order.
    for (size_t offset = 0; offset < state_packet.size();) {
        // Initialize count to offset == 0 ? 2 : 3.
        const size_t count = offset == 0 ? 2 : 3;
        // Initialize copied to min(count, state_packet.size() - offset).
        const auto copied = min(count, state_packet.size() - offset);
        // Test the condition !state_decoder.append(state_packet.data() + offset, copied). If true, return 11 to the caller.
        if (!state_decoder.append(state_packet.data() + offset, copied)) return 11;
        // Update offset using += copied.
        offset += copied;
    }
    // Test the condition !state_decoder.next(state_frame) || state_frame.type != kState ||.
    if (!state_decoder.next(state_frame) || state_frame.type != kState ||
        !decode_state(state_frame.payload, state) ||
        state.transport != Transport::Live || state.filter != 1 ||
        state.gain != 3) {
        // Return 12 to the caller.
        return 12;
    }

    // Visit the specified items/indexes in order.
    for (const uint8_t gain : {11, 20, 101, 102, 103}) {
        // Set state frame.payload[3] to gain.
        state_frame.payload[3] = gain;
        // Test the condition !decode_state(state_frame.payload, state) || state.gain != gain.
        if (!decode_state(state_frame.payload, state) || state.gain != gain) {
            // Return 18 to the caller.
            return 18;
        }
    }
    // Set state frame.payload[3] to 21.
    state_frame.payload[3] = 21;
    // Test the condition decode_state(state_frame.payload, state). If true, return 19 to the caller.
    if (decode_state(state_frame.payload, state)) return 19;

    // Initialize result packet to make_command_result_packet(.
    const auto result_packet = make_command_result_packet(
        {CommandType::SET_MODE, Result::Completed, 0});
    // Test the condition result_packet.size() != 13 || result_packet[0] != kCommandResult ||.
    // Call read_u32_be with the arguments shown here.
    if (result_packet.size() != 13 || result_packet[0] != kCommandResult ||
        read_u32_be(result_packet.data() + 1) != 8) {
        // Return 13 to the caller.
        return 13;
    }
    // Declare result decoder for this operation.
    FrameDecoder result_decoder;
    // Declare result frame for this operation.
    Frame result_frame;
    // Test the condition !result_decoder.append(result_packet.data(), result_packet.size()) ||.
    if (!result_decoder.append(result_packet.data(), result_packet.size()) ||
        !result_decoder.next(result_frame)) {
        // Return 14 to the caller.
        return 14;
    }
    // Declare result for this operation.
    CommandResult result;
    // Test the condition !decode_command_result(result_frame.payload, result) ||.
    if (!decode_command_result(result_frame.payload, result) ||
        result.command != CommandType::SET_MODE ||
        result.result != Result::Completed) {
        // Return 15 to the caller.
        return 15;
    }

    // Initialize invalid float to numeric_limits<float>::infinity().
    const auto invalid_float = numeric_limits<float>::infinity();
    // Set waveform[0] to invalid_float.
    waveform[0] = invalid_float;
    // Catch failures from the operations in this block.
    try {
        // Call  with the arguments shown here.
        (void)make_data_packet(waveform, spectrum);
        // Return 16 to the caller.
        return 16;
    // Handle the stated exception instead of continuing with an invalid result.
    } catch (const invalid_argument&) {
    }

    // Declare malformed for this operation.
    const vector<uint8_t> malformed{kState, 0, 0, 0, 19};
    // Declare malformed decoder for this operation.
    FrameDecoder malformed_decoder;
    // Declare malformed frame for this operation.
    Frame malformed_frame;
    // Test the condition !malformed_decoder.append(malformed.data(), malformed.size()) ||.
    // Call malformed_decoder.next with the arguments shown here.
    if (!malformed_decoder.append(malformed.data(), malformed.size()) ||
        malformed_decoder.next(malformed_frame) || !malformed_decoder.failed()) {
        // Return 17 to the caller.
        return 17;
    }

    // Return 0 to the caller.
    return 0;
}

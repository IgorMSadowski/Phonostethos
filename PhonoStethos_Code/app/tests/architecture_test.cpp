/**
 * architecture_test.cpp - checks architecture with a small repeatable program.
 *
 * CONNECTIONS: The includes below identify the real project APIs/libraries under test. Its Makefile or app/CMakeLists.txt builds this test separately from the production server. Read the neighboring README before running a hardware test.
 *
 * FUNCTIONS:
 * - main(): run this standalone test and return success only if its checks pass.
 */



// Include the CircularBuffer class/types used here; implements the shared PCM16 circular sample buffer.
#include "phonostethos/CircularBuffer.h"
// Include the shared message queues and their payload types.
#include "phonostethos/Queues.h"

// Include fixed-size sample and byte arrays whose capacity is known at compile time.
#include <array>
// Include assertions that stop a test when an expected result is false.
#include <cassert>

// Allow the names in this namespace without repeating its prefix.
using namespace std;

// Run this standalone test and return success only if its checks pass.
int main() {
    // Declare buffer for this operation.
    phono_app::CircularBuffer buffer{3};
    // Complete this expression or declaration.
    const array<int16_t, 1> rejected{0};
    // Verify this expected result; fail the test if it is not satisfied.
    assert(!buffer.push(rejected.data(), rejected.size()));
    // Verify this expected result; fail the test if it is not satisfied.
    assert(buffer.begin_session());
    // Complete this expression or declaration.
    const array<int16_t, 3> input{1, 2, 3};
    // Verify this expected result; fail the test if it is not satisfied.
    assert(buffer.push(input.data(), input.size()));
    // Verify this expected result; fail the test if it is not satisfied.
    assert(!buffer.begin_session());
    // Verify this expected result; fail the test if it is not satisfied.
    assert(!buffer.push(input.data(), 1));
    // Close this sample buffer's production gate while preserving accepted samples for draining.
    buffer.stop_producing();
    // Complete this expression or declaration.
    array<int16_t, 3> ordered{};
    // Verify this expected result; fail the test if it is not satisfied.
    assert(buffer.pop(ordered.data(), ordered.size()) == ordered.size());
    // Verify this expected result; fail the test if it is not satisfied.
    assert((ordered == input));
    // Verify this expected result; fail the test if it is not satisfied.
    assert(buffer.isEmpty());
    // Verify this expected result; fail the test if it is not satisfied.
    assert(buffer.begin_session());

    // Declare commands for this operation.
    phono_app::CommandQueue commands;
    // Declare command for this operation.
    const phono::protocol::CommandPacket command{
        // Complete this expression or declaration.
        phono::protocol::CommandType::SET_GAIN, 4};
    // Send this record through the named protected queue; the receiver handles it later.
    commands.enqueue(command);
    // Declare received for this operation.
    phono_app::MainMessage received;
    // Verify this expected result; fail the test if it is not satisfied.
    assert(commands.dequeue(received, chrono::milliseconds(0)));
    // Verify this expected result; fail the test if it is not satisfied.
    assert(received.kind == phono_app::MessageKind::GUI_COMMAND);
    // Verify this expected result; fail the test if it is not satisfied.
    assert(received.command.cmd_type == command.cmd_type && received.command.value == command.value);
    // Declare result for this operation.
    phono_app::MainMessage result;
    // Set result.kind to phono_app::MessageKind::WORKER_RESULT.
    result.kind = phono_app::MessageKind::WORKER_RESULT;
    // Set result.result code to phono_app::WorkerResultCode::OPEN_READY.
    result.result_code = phono_app::WorkerResultCode::OPEN_READY;
    // Set result.operation id to 17.
    result.operation_id = 17;
    // Verify this expected result; fail the test if it is not satisfied.
    assert(commands.enqueue(result));
    // Verify this expected result; fail the test if it is not satisfied.
    assert(commands.dequeue(received, chrono::milliseconds(0)));
    // Verify this expected result; fail the test if it is not satisfied.
    assert(received.kind == phono_app::MessageKind::WORKER_RESULT);
    // Verify this expected result; fail the test if it is not satisfied.
    assert(received.operation_id == 17);
    // Call commands.close with the arguments shown here.
    commands.close();
    // Verify this expected result; fail the test if it is not satisfied.
    assert(!commands.enqueue(command));

    // Declare data for this operation.
    phono_app::DataQueue data;
    // Call data.set_connected with the arguments shown here.
    data.set_connected(true);
    // Declare first for this operation.
    phono_app::DataPacket first;
    // Declare latest for this operation.
    phono_app::DataPacket latest;
    // Set first.waveform[0] to 1.0F.
    first.waveform[0] = 1.0F;
    // Set latest.waveform[0] to 2.0F.
    latest.waveform[0] = 2.0F;
    // Verify this expected result; fail the test if it is not satisfied.
    assert(data.enqueue(first));
    // Verify this expected result; fail the test if it is not satisfied.
    assert(data.enqueue(latest));
    // Declare consumed for this operation.
    phono_app::DataPacket consumed;
    // Verify this expected result; fail the test if it is not satisfied.
    assert(data.dequeue(consumed));
    // Verify this expected result; fail the test if it is not satisfied.
    assert(consumed.waveform[0] == 2.0F);
    // Call data.set_connected with the arguments shown here.
    data.set_connected(false);
    // Verify this expected result; fail the test if it is not satisfied.
    assert(!data.enqueue(first));
    // Verify this expected result; fail the test if it is not satisfied.
    assert(!data.dequeue(consumed));
}

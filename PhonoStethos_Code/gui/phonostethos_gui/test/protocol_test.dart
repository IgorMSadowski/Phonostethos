/*
 * protocol_test.dart - checks GUI protocol behavior with repeatable tests.
 *
 * CONNECTIONS: This test imports the handwritten Dart protocol code. It checks frame boundaries and validation without connecting to Raspberry Pi hardware.
 *
 * FUNCTIONS:
 * - main(): start the program and hand execution to the application controller or GUI framework.
 * - _frame(): frame.
 */

// API DOCUMENTATION FOR THIS FILE:
// Dart ByteData: explicit-width integers/floats and byte order:
// https://api.dart.dev/dart-typed_data/ByteData-class.html
// Flutter testing and matchers:
// https://api.flutter.dev/flutter/flutter_test/
// These links document external library/OS APIs; project class methods are
// implemented in the corresponding project headers and source files.


// Import byte arrays and explicit big-endian integer/float access.
import 'dart:typed_data';

// Import Flutter test assertions and test registration.
import 'package:flutter_test/flutter_test.dart';
// Import the matching command encoder, frame decoder and message records.
import 'package:phonostethos/protocol.dart';

// Start the program and hand execution to the application controller or GUI framework.
void main() {
  // Call test with the arguments shown here.
  test('commands use five bytes and big-endian values', () {
    // Verify this expected result; fail the test if it is not satisfied.
    expect(encodeCommand(Command.setGain, 2), <int>[2, 0, 0, 0, 2]);
  });

  // Call test with the arguments shown here.
  test('decoder retains a fragmented frame and parses status exception', () {
    // Initialize decoder to FrameDecoder().
    final decoder = FrameDecoder();
    // Verify this expected result; fail the test if it is not satisfied.
    expect(decoder.add(<int>[statusType, 1, 1]), isEmpty);
    // Initialize messages to decoder.add(<int>[0, 0]).
    final messages = decoder.add(<int>[0, 0]);
    // Verify this expected result; fail the test if it is not satisfied.
    expect(messages, hasLength(1));
    // Verify this expected result; fail the test if it is not satisfied.
    expect((messages.first as StatusMessage).storageMounted, isTrue);
  });

  // Call test with the arguments shown here.
  test('state validates fixed layout and network-order counters', () {
    // Initialize payload to ByteData(20).
    final payload = ByteData(20)
      ..setUint8(0, 1)
      ..setUint8(1, Transport.recording.index)
      ..setUint8(2, 1)
      ..setUint8(3, 3)
      ..setUint8(4, 0x1b)
      ..setUint8(5, 0)
      ..setUint16(6, 0, Endian.big)
      ..setUint32(8, 0x12345678, Endian.big)
      ..setUint32(12, 4, Endian.big)
      ..setUint32(16, 2, Endian.big);
    // Initialize decoder to FrameDecoder().
    final decoder = FrameDecoder();
    // Initialize message to decoder.
    final message = decoder
        .add(_frame(stateType, payload.buffer.asUint8List()))
        // Complete this expression or declaration.
        .single as StateMessage;
    // Verify this expected result; fail the test if it is not satisfied.
    expect(message.transport, Transport.recording);
    // Verify this expected result; fail the test if it is not satisfied.
    expect(message.activeSession, 0x12345678);
    // Verify this expected result; fail the test if it is not satisfied.
    expect(message.droppedTelemetry, 4);
    // Verify this expected result; fail the test if it is not satisfied.
    expect(message.recordingOverruns, 2);
  });

  // Call test with the arguments shown here.
  test('state accepts all supported gain codes and rejects unknown codes', () {
    // Initialize valid Codes to [1, 10, 11, 20, 101, 102, 103].
    final validCodes = [1, 10, 11, 20, 101, 102, 103];
    // Visit the specified items/indexes in order.
    for (final code in validCodes) {
      // Initialize payload to Uint8List(20).
      final payload = Uint8List(20);
      // Protocol version.
      payload[0] = 1;
      // Set payload[3] to code.
      payload[3] = code;
      // Initialize messages to FrameDecoder().add(_frame(stateType, payload)).
      final messages = FrameDecoder().add(_frame(stateType, payload));
      // Verify this expected result; fail the test if it is not satisfied.
      expect((messages.single as StateMessage).gain, code);
    }
    // Initialize invalid Payload to Uint8List(20).
    final invalidPayload = Uint8List(20);
    // Set invalid Payload[0] to 1.
    invalidPayload[0] = 1;
    // Set invalid Payload[3] to 21.
    invalidPayload[3] = 21;
    // Verify this expected result; fail the test if it is not satisfied.
    // Name this field, choice or argument: throws Format Exception.
    expect(() => FrameDecoder().add(_frame(stateType, invalidPayload)), throwsFormatException,);
  });

  // Call test with the arguments shown here.
  test('file lists retain opaque server file IDs', () {
    // Initialize text to 'next_cursor=91\n44\tHEART_20261101_143022_000001.wav\n'.
    const text = 'next_cursor=91\n44\tHEART_20261101_143022_000001.wav\n';
    // Initialize decoder to FrameDecoder().
    final decoder = FrameDecoder();
    // Initialize message to decoder.
    final message = decoder
        .add(_frame(fileListType, Uint8List.fromList(text.codeUnits)))
        // Complete this expression or declaration.
        .single as FileListMessage;
    // Verify this expected result; fail the test if it is not satisfied.
    expect(message.nextCursor, 91);
    // Verify this expected result; fail the test if it is not satisfied.
    expect(message.entries.single.id, 44);
    // Verify this expected result; fail the test if it is not satisfied.
    expect(message.entries.single.basename, startsWith('HEART_'));
  });

  // Call test with the arguments shown here.
  test('data floats are decoded as big-endian normalized values', () {
    // Initialize payload to ByteData((waveformLength + spectrumLength) * 4).
    final payload = ByteData((waveformLength + spectrumLength) * 4)
      ..setFloat32(0, 1, Endian.big)
      ..setFloat32(4, -1, Endian.big)
      ..setFloat32(waveformLength * 4, 0.5, Endian.big);
    // Initialize decoder to FrameDecoder().
    final decoder = FrameDecoder();
    // Initialize message to decoder.
    final message = decoder
        .add(_frame(dataType, payload.buffer.asUint8List()))
        // Complete this expression or declaration.
        .single as DataMessage;
    // Verify this expected result; fail the test if it is not satisfied.
    expect(message.waveform[0], 1);
    // Verify this expected result; fail the test if it is not satisfied.
    expect(message.waveform[1], -1);
    // Verify this expected result; fail the test if it is not satisfied.
    expect(message.spectrum[0], 0.5);
    // Verify this expected result; fail the test if it is not satisfied.
    expect(spectrumDbfs(1), closeTo(0, 1e-9));
    // Verify this expected result; fail the test if it is not satisfied.
    expect(spectrumDbfs(0), -120);
  });

  // Call test with the arguments shown here.
  test('unknown or wrongly sized frames are rejected', () {
    // Verify this expected result; fail the test if it is not satisfied.
    // Name this field, choice or argument: throws Format Exception.
    expect(() => FrameDecoder().add(<int>[0xff, 0, 0, 0, 0]), throwsFormatException,);
    // Verify this expected result; fail the test if it is not satisfied.
    // Name this field, choice or argument: throws Format Exception.
    expect(() => FrameDecoder().add(<int>[stateType, 0, 0, 0, 19]), throwsFormatException,);
  });
}

Uint8List _frame(int type, Uint8List payload) {
  // Initialize header to ByteData(5).
  final header = ByteData(5)
    ..setUint8(0, type)
    ..setUint32(1, payload.length, Endian.big);
  // Return Uint8List.fromList(<int>[ to the caller.
  return Uint8List.fromList(<int>[ ...header.buffer.asUint8List(), ...payload, ]);
}

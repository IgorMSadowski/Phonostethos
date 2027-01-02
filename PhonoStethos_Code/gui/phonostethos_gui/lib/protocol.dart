/*
 * protocol.dart - binary TCP messages shared with protocol.h on the Pi.
 * main.dart sends commands and passes received socket bytes to FrameDecoder.
 */
import 'dart:math' as math;
// ByteData reads and writes integers and floats in network byte order.
// https://api.dart.dev/dart-typed_data/ByteData-class.html
import 'dart:typed_data';

const int dataType = 1;
const int stateType = 2;
const int commandResultType = 3;
const int waveformLength = 1024;
const int spectrumLength = 512;
const int gainHalf = 101;
const int gainThreeQuarters = 102;
const int gainFourFifths = 103;

// Commands sent to the server.
enum Command {
  setMode(1),
  setGain(2);
  const Command(this.value);
  final int value;
}

abstract class ServerMessage {
  const ServerMessage();
}

class StateMessage extends ServerMessage {
  const StateMessage({required this.audioReady, required this.filter, required this.gain, required this.errorCode});
  // True when the server reports that audio is available.
  final bool audioReady;
  final int filter;
  final int gain;
  final int errorCode;
}

class CommandResultMessage extends ServerMessage {
  const CommandResultMessage({required this.command, required this.errorCode});
  final Command command;
  // Zero means success.
  final int errorCode;
}

class DataMessage extends ServerMessage {
  const DataMessage({required this.waveform, required this.spectrum});
  final List<double> waveform;
  final List<double> spectrum;
}

// TCP can split or combine packets. Retain incomplete bytes until a full packet arrives.
class FrameDecoder {
  final List<int> _buffer = [];
  bool _failed = false;

  void clear() {
    _buffer.clear();
    _failed = false;
  }

  List<ServerMessage> add(List<int> bytes) {
    if (_failed) throw const FormatException('Protocol decoder failed');
    if (_buffer.length + bytes.length > 1024 * 1024) _fail('Receive buffer exceeds its safety limit');
    _buffer.addAll(bytes);
    final messages = <ServerMessage>[];

    // Every server packet starts with type and length (five bytes).
    while (_buffer.length >= 5) {
      final type = _buffer[0];
      final header = ByteData.sublistView(Uint8List.fromList(_buffer.sublist(0, 5)));
      final length = header.getUint32(1, Endian.big);
      int expected;
      switch (type) {
        case dataType: expected = (waveformLength + spectrumLength) * 4; break;
        case stateType: expected = 4; break;
        case commandResultType: expected = 2; break;
        default: _fail('Unknown server message type');
      }
      if (length != expected) _fail('Invalid payload length');
      if (_buffer.length < 5 + length) break;
      final payload = Uint8List.fromList(_buffer.sublist(5, 5 + length));
      _buffer.removeRange(0, 5 + length);
      switch (type) {
        case dataType: messages.add(_decodeData(payload)); break;
        case stateType: messages.add(_decodeState(payload)); break;
        case commandResultType: messages.add(_decodeCommandResult(payload)); break;
      }
    }
    return messages;
  }

  Never _fail(String message) {
    _failed = true;
    throw FormatException(message);
  }

  StateMessage _decodeState(Uint8List bytes) {
    final gain = bytes[2];
    final validGain = (gain >= 1 && gain <= 20) || gain == gainHalf || gain == gainThreeQuarters || gain == gainFourFifths;
    if (bytes[0] > 1 || bytes[1] > 2 || !validGain || bytes[3] > 7) _fail('Invalid State payload');
    return StateMessage(audioReady: bytes[0] == 1, filter: bytes[1], gain: gain, errorCode: bytes[3]);
  }

  CommandResultMessage _decodeCommandResult(Uint8List bytes) {
    if (bytes[0] < 1 || bytes[0] > Command.values.length || bytes[1] > 7) _fail('Invalid CommandResult payload');
    return CommandResultMessage(command: Command.values[bytes[0] - 1], errorCode: bytes[1]);
  }

  // Decode finite big-endian waveform samples and nonnegative FFT magnitudes.
  DataMessage _decodeData(Uint8List payload) {
    // Initialize bytes to ByteData.sublistView(payload).
    final bytes = ByteData.sublistView(payload);
    // Dart API: ByteData.getFloat32(offset, Endian.big).
    // Each value occupies four bytes. Decode waveform first, then FFT bins.
    // Initialize waveform to <double>[].
    final waveform = <double>[];
    // Initialize spectrum to <double>[].
    final spectrum = <double>[];
    // Visit the specified items/indexes in order.
    for (int i = 0; i < waveformLength; i++) {
      // Initialize sample to bytes.getFloat32(i * 4, Endian.big).
      double sample = bytes.getFloat32(i * 4, Endian.big);
      // Test the condition !sample.isFinite. If true, mark the frame decoder failed and reject the malformed stream.
      if (!sample.isFinite) _fail('Telemetry contains invalid waveform values');
      // Call waveform.add with the arguments shown here.
      waveform.add(sample);
    }
    // Visit the specified items/indexes in order.
    for (int i = 0; i < spectrumLength; i++) {
      // Initialize offset to (waveformLength + i) * 4.
      int offset = (waveformLength + i) * 4;
      // Initialize magnitude to bytes.getFloat32(offset, Endian.big).
      double magnitude = bytes.getFloat32(offset, Endian.big);
      // Test the condition !magnitude.isFinite || magnitude < 0.
      if (!magnitude.isFinite || magnitude < 0) {
        // Mark the frame decoder failed and reject the malformed stream.
        _fail('Telemetry contains invalid spectrum values');
      }
      // Call spectrum.add with the arguments shown here.
      spectrum.add(magnitude);
    }
    // Return DataMessage(waveform: waveform, spectrum: spectrum) to the caller.
    return DataMessage(waveform: waveform, spectrum: spectrum);
  }
}

// Encode a command ID and unsigned big-endian argument into exactly five bytes.
Uint8List encodeCommand(Command command, int value) {
  // Test the condition value < 0 || value > 0xffffffff.
  if (value < 0 || value > 0xffffffff) {
    // Reject the invalid input by reporting this exception.
    throw RangeError.range(value, 0, 0xffffffff, 'value');
  }
  // Dart API: ByteData stores explicitly sized binary fields.
  // Put the command in byte 0 and its unsigned argument in bytes 1 to 4.
  // Initialize bytes to ByteData(5).
  final bytes = ByteData(5);
  // Call bytes.setUint8 with the arguments shown here.
  bytes.setUint8(0, command.value);
  // Call bytes.setUint32 with the arguments shown here.
  bytes.setUint32(1, value, Endian.big);
  // Return bytes.buffer.asUint8List() to the caller.
  return bytes.buffer.asUint8List();
}

// Convert linear peak amplitude to dBFS with a -120 dBFS display floor.
double spectrumDbfs(double magnitude) {
  // Test the condition !magnitude.isFinite || magnitude < 0.
  if (!magnitude.isFinite || magnitude < 0) {
    // Reject the invalid input by reporting this exception.
    throw ArgumentError.value(magnitude, 'magnitude');
  }
  // Test the condition magnitude <= 1e-6. If true, return -120 to the caller.
  if (magnitude <= 1e-6) return -120;
  // Return 20 * math.log(magnitude) / math.ln10 to the caller.
  return 20 * math.log(magnitude) / math.ln10;
}

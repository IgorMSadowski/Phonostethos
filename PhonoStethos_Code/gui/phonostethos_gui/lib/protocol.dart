/*
 * protocol.dart - implements the Dart side of the binary TCP protocol.
 *
 * CONNECTIONS: main.dart feeds socket chunks to FrameDecoder and uses encodeCommand before Socket.add. This file mirrors app/include/phonostethos/protocol.h; it does not open sockets or perform DSP filtering.
 *
 * FUNCTIONS:
 * - _readUint32(): read Uint32.
 * - Command(): Command.
 * - ServerMessage(): Server Message.
 * - clear(): discard waiting channel data and reset its state under its owner's rules.
 * - add(): retain incomplete TCP bytes and return only complete decoded messages.
 * - _fail(): mark the frame decoder failed and reject the malformed stream.
 * - _decodeStatus(): validate and decode the fixed-size capability frame.
 * - _decodeState(): validate and decode the versioned transport/configuration state frame.
 * - _decodeCommandResult(): validate and decode the server's command acknowledgement.
 * - _decodeFileList(): validate archive text records, unique IDs, names and pagination.
 * - _decodeData(): decode finite big-endian waveform samples and nonnegative FFT magnitudes.
 * - encodeCommand(): encode a command ID and unsigned big-endian argument into exactly five bytes.
 * - spectrumDbfs(): convert linear peak amplitude to dBFS with a -120 dBFS display floor.
 */

// API DOCUMENTATION FOR THIS FILE:
// Dart ByteData: explicit-width integers/floats and byte order:
// https://api.dart.dev/dart-typed_data/ByteData-class.html
// Dart UTF-8 encoding/decoding:
// https://api.dart.dev/dart-convert/Utf8Codec-class.html
// Dart math: sqrt/log and numeric calculations:
// https://api.dart.dev/dart-math/dart-math-library.html
// These links document external library/OS APIs; project class methods are
// implemented in the corresponding project headers and source files.


// Import strict UTF-8 decoding of archive names.
import 'dart:convert';
// Import square-root/logarithm functions used to display spectrum amplitudes.
import 'dart:math' as math;
// Import byte arrays and explicit big-endian integer/float access.
import 'dart:typed_data';

// Initialize data Type to 0x01.
const int dataType = 0x01;
// Initialize status Type to 0x02.
const int statusType = 0x02;
// Initialize file List Type to 0x03.
const int fileListType = 0x03;
// Initialize state Type to 0x04.
const int stateType = 0x04;
// Initialize command Result Type to 0x05.
const int commandResultType = 0x05;
// Initialize max Payload Bytes to 16384.
const int maxPayloadBytes = 16384;
// Initialize max File List Payload Bytes to 8192.
const int maxFileListPayloadBytes = 8192;
// Initialize waveform Length to 1024.
const int waveformLength = 1024;
// Initialize spectrum Length to 512.
const int spectrumLength = 512;

// The TCP gain field is an integer; its existing codes 1..20 mean 1x..20x.
// Fractional values cannot be put directly in that field, so unused codes
// 101..103 identify 0.5x, 0.75x and 0.8x without changing the packet layout.
// These match protocol.h on the Pi. Its gain_multiplier() converts the code
// before processing audio. _gainLabel() in main.dart shows the actual volume.
// 0.5x.
const int gainHalf = 101;
// 0.75x.
const int gainThreeQuarters = 102;
// 0.8x.
const int gainFourFifths = 103;

int _readUint32(List<int> bytes, int offset) =>
    ((bytes[offset] & 0xff) << 24) |
    ((bytes[offset + 1] & 0xff) << 16) |
    ((bytes[offset + 2] & 0xff) << 8) |
    (bytes[offset + 3] & 0xff);

// Give the following named choices distinct typed values.
enum Command {
  // Call setMode with the arguments shown here.
  setMode(1),
  // Call setGain with the arguments shown here.
  setGain(2),
  // Call startRecording with the arguments shown here.
  startRecording(3),
  // Call stopRecording with the arguments shown here.
  stopRecording(4),
  // Call playAudio with the arguments shown here.
  playAudio(5),
  // Call stopPlayback with the arguments shown here.
  stopPlayback(6),
  // Call ejectStorage with the arguments shown here.
  ejectStorage(7),
  // Call getArchive with the arguments shown here.
  getArchive(8),
  // Resolve the selected file ID and request deletion in FileIO.
  deleteRecording(9);

  const Command(this.value);
  // Declare value for this operation.
  final int value;
}

// Give the following named choices distinct typed values.
enum Transport { live, recording, playback, stopping, ejecting, error }

// Give the following named choices distinct typed values.
enum CommandOutcome { completed, acceptedPending, rejected, failed }

abstract class ServerMessage {
  const ServerMessage();
}

// Declare StatusMessage and its related operations/state.
class StatusMessage extends ServerMessage {
  const StatusMessage({
    required this.storageMounted,
    required this.allowRecord,
    required this.allowPlayback,
    required this.errorCode,
  });

  // Declare storage Mounted for this operation.
  final bool storageMounted;
  // Declare allow Record for this operation.
  final bool allowRecord;
  // Declare allow Playback for this operation.
  final bool allowPlayback;
  // Declare error Code for this operation.
  final int errorCode;
}

// Declare StateMessage and its related operations/state.
class StateMessage extends ServerMessage {
  const StateMessage({
    required this.transport,
    required this.filter,
    required this.gain,
    required this.storageFlags,
    required this.errorCode,
    required this.activeSession,
    required this.droppedTelemetry,
    required this.recordingOverruns,
  });

  // Declare transport for this operation.
  final Transport transport;
  // Declare filter for this operation.
  final int filter;
  // Declare gain for this operation.
  final int gain;
  // Declare storage Flags for this operation.
  final int storageFlags;
  // Declare error Code for this operation.
  final int errorCode;
  // Declare active Session for this operation.
  final int activeSession;
  // Declare dropped Telemetry for this operation.
  final int droppedTelemetry;
  // Declare recording Overruns for this operation.
  final int recordingOverruns;
}

// Declare CommandResultMessage and its related operations/state.
class CommandResultMessage extends ServerMessage {
  const CommandResultMessage({ required this.command, required this.outcome, required this.detail, });

  // Declare command for this operation.
  final Command command;
  // Declare outcome for this operation.
  final CommandOutcome outcome;
  // Declare detail for this operation.
  final int detail;
}

// Declare FileEntry and its related operations/state.
class FileEntry {
  const FileEntry({required this.id, required this.basename});

  // Declare id for this operation.
  final int id;
  // Declare basename for this operation.
  final String basename;
}

// Declare FileListMessage and its related operations/state.
class FileListMessage extends ServerMessage {
  const FileListMessage({required this.nextCursor, required this.entries});

  // Declare next Cursor for this operation.
  final int nextCursor;
  // Declare entries for this operation.
  final List<FileEntry> entries;
}

// Declare DataMessage and its related operations/state.
class DataMessage extends ServerMessage {
  const DataMessage({required this.waveform, required this.spectrum});

  // Declare waveform for this operation.
  final List<double> waveform;
  // Declare spectrum for this operation.
  final List<double> spectrum;
}

// TCP may split a frame or put several frames in one chunk.
// Keep bytes until the complete header and payload can be decoded.
// Declare FrameDecoder and its related operations/state.
class FrameDecoder {
  // Initialize buffer to <int>[].
  final List<int> _buffer = <int>[];
  // Initialize failed to false.
  bool _failed = false;

  // Discard waiting channel data and reset its state under its owner's rules.
  void clear() {
    // Discard the previous contents/state of this object.
    _buffer.clear();
    // Set failed to false.
    _failed = false;
  }

  // Returns only complete messages. Unfinished bytes stay in _buffer.
  // Retain incomplete TCP bytes and return only complete decoded messages.
  List<ServerMessage> add(List<int> bytes) {
    // Test the condition _failed.
    if (_failed) {
      // Reject the invalid input by reporting this exception.
      throw const FormatException('Protocol decoder is already in a failed state');
    }
    // Test the condition _buffer.length + bytes.length > 1024 * 1024.
    if (_buffer.length + bytes.length > 1024 * 1024) {
      // Set failed to true.
      _failed = true;
      // Reject the invalid input by reporting this exception.
      throw const FormatException('Receive buffer exceeds its safety limit');
    }
    // Call _buffer.addAll with the arguments shown here.
    _buffer.addAll(bytes);
    // Initialize messages to <ServerMessage>[].
    final messages = <ServerMessage>[];
    // Repeat this block while its condition remains true; recheck shared state on each pass.
    while (_buffer.isNotEmpty) {
      // Initialize type to _buffer.first.
      final type = _buffer.first;
      // Test the condition type == statusType.
      if (type == statusType) {
        // Test the condition _buffer.length < 5. If true, leave the current loop or switch branch.
        if (_buffer.length < 5) break;
        // Initialize payload to _buffer.sublist(1, 5).
        final payload = _buffer.sublist(1, 5);
        // Call _buffer.removeRange with the arguments shown here.
        _buffer.removeRange(0, 5);
        // Call messages.add with the arguments shown here.
        messages.add(_decodeStatus(payload));
        // Skip the rest of this pass and check the next loop iteration.
        continue;
      }
      // Test the condition type < dataType || type > commandResultType.
      if (type < dataType || type > commandResultType) {
        // Mark the frame decoder failed and reject the malformed stream.
        _fail('Unknown server frame type: $type');
      }
      // Test the condition _buffer.length < 5. If true, leave the current loop or switch branch.
      if (_buffer.length < 5) break;
      // Initialize length to _readUint32(_buffer, 1).
      final length = _readUint32(_buffer, 1);
      // Test the condition length > maxPayloadBytes.
      if (length > maxPayloadBytes) {
        // Mark the frame decoder failed and reject the malformed stream.
        _fail('Frame payload exceeds the protocol maximum');
      }
      // Initialize expected to -1.
      int expected = -1;
      // Choose one branch from the supplied command/state value.
      switch (type) {
        // Handle the dataType choice in this switch.
        case dataType:
          // Set expected to (waveformLength + spectrumLength) * 4.
          expected = (waveformLength + spectrumLength) * 4;
          // Leave the current loop or switch branch.
          break;
        // Handle the fileListType choice in this switch.
        case fileListType:
          // Set expected to maxFileListPayloadBytes.
          expected = maxFileListPayloadBytes;
          // Leave the current loop or switch branch.
          break;
        // Handle the stateType choice in this switch.
        case stateType:
          // Set expected to 20.
          expected = 20;
          // Leave the current loop or switch branch.
          break;
        // Handle the commandResultType choice in this switch.
        case commandResultType:
          // Set expected to 8.
          expected = 8;
          // Leave the current loop or switch branch.
          break;
      }
      // Initialize wrong Length to length != expected.
      bool wrongLength = length != expected;
      // Test the condition type == fileListType.
      if (type == fileListType) {
        // Archive payloads have variable length.
        wrongLength =
            length > expected;
      }
      // Test the condition expected < 0 || wrongLength.
      if (expected < 0 || wrongLength) {
        // Mark the frame decoder failed and reject the malformed stream.
        _fail('Invalid payload length for frame type $type');
      }
      // Initialize frame Length to 5 + length.
      final frameLength = 5 + length;
      // Test the condition _buffer.length < frameLength. If true, leave the current loop or switch branch.
      if (_buffer.length < frameLength) break;
      // Initialize payload to Uint8List.fromList(_buffer.sublist(5, frameLength)).
      final payload = Uint8List.fromList(_buffer.sublist(5, frameLength));
      // Call _buffer.removeRange with the arguments shown here.
      _buffer.removeRange(0, frameLength);
      // Choose one branch from the supplied command/state value.
      switch (type) {
        // Handle the dataType choice in this switch.
        case dataType:
          // Call messages.add with the arguments shown here.
          messages.add(_decodeData(payload));
          // Leave the current loop or switch branch.
          break;
        // Handle the fileListType choice in this switch.
        case fileListType:
          // Call messages.add with the arguments shown here.
          messages.add(_decodeFileList(payload));
          // Leave the current loop or switch branch.
          break;
        // Handle the stateType choice in this switch.
        case stateType:
          // Call messages.add with the arguments shown here.
          messages.add(_decodeState(payload));
          // Leave the current loop or switch branch.
          break;
        // Handle the commandResultType choice in this switch.
        case commandResultType:
          // Call messages.add with the arguments shown here.
          messages.add(_decodeCommandResult(payload));
          // Leave the current loop or switch branch.
          break;
        // Handle values not matched by an earlier case.
        default:
          // Mark the frame decoder failed and reject the malformed stream.
          _fail('Unsupported server frame');
      }
    }
    // Return messages to the caller.
    return messages;
  }

  // Mark the frame decoder failed and reject the malformed stream.
  Never _fail(String message) {
    // Set failed to true.
    _failed = true;
    // Reject the invalid input by reporting this exception.
    throw FormatException(message);
  }

  // Validate and decode the fixed-size capability frame.
  StatusMessage _decodeStatus(List<int> bytes) {
    // Test the condition bytes[0] > 1 || bytes[1] > 1 || bytes[2] > 1 || bytes[3] > 19.
    if (bytes[0] > 1 || bytes[1] > 1 || bytes[2] > 1 || bytes[3] > 19) {
      // Mark the frame decoder failed and reject the malformed stream.
      _fail('Invalid Status payload');
    }
    // Return StatusMessage( to the caller.
    // Set the error Code property of this widget/record.
    return StatusMessage(
      storageMounted: bytes[0] == 1,
      allowRecord: bytes[1] == 1,
      allowPlayback: bytes[2] == 1,
      errorCode: bytes[3],
    );
  }

  // Validate and decode the versioned transport/configuration state frame.
  StateMessage _decodeState(Uint8List bytes) {
    // Initialize data to ByteData.sublistView(bytes).
    final data = ByteData.sublistView(bytes);
    // Initialize integer Gain to bytes[3] >= 1 && bytes[3] <= 20.
    bool integerGain = bytes[3] >= 1 && bytes[3] <= 20;
    // Initialize fractional Gain to bytes[3] == gainHalf ||.
    bool fractionalGain = bytes[3] == gainHalf ||
        bytes[3] == gainThreeQuarters ||
        bytes[3] == gainFourFifths;
    // Initialize valid Gain to integerGain || fractionalGain.
    bool validGain = integerGain || fractionalGain;
    // Test the condition bytes[0] != 1 ||.
    // Call data.getUint16 with the arguments shown here.
    if (bytes[0] != 1 ||
        bytes[1] >= Transport.values.length ||
        bytes[2] > 2 ||
        !validGain ||
        bytes[4] > 0x1f ||
        bytes[5] > 19 ||
        data.getUint16(6, Endian.big) != 0) {
      // Mark the frame decoder failed and reject the malformed stream.
      _fail('Invalid State payload');
    }
    // Return StateMessage( to the caller.
    // Set the transport property of this widget/record.
    // Set the filter property of this widget/record.
    // Set the gain property of this widget/record.
    // Set the storage Flags property of this widget/record.
    // Set the error Code property of this widget/record.
    // Set the active Session property of this widget/record.
    // Set the dropped Telemetry property of this widget/record.
    // Set the recording Overruns property of this widget/record.
    return StateMessage(
      transport: Transport.values[bytes[1]],
      filter: bytes[2],
      gain: bytes[3],
      storageFlags: bytes[4],
      errorCode: bytes[5],
      activeSession: data.getUint32(8, Endian.big),
      droppedTelemetry: data.getUint32(12, Endian.big),
      recordingOverruns: data.getUint32(16, Endian.big),
    );
  }

  // Validate and decode the server's command acknowledgement.
  CommandResultMessage _decodeCommandResult(Uint8List bytes) {
    // Initialize data to ByteData.sublistView(bytes).
    final data = ByteData.sublistView(bytes);
    // Test the condition bytes[0] < 1 ||.
    // Call data.getUint16 with the arguments shown here.
    if (bytes[0] < 1 ||
        bytes[0] > Command.values.length ||
        bytes[1] >= CommandOutcome.values.length ||
        data.getUint16(2, Endian.big) != 0) {
      // Mark the frame decoder failed and reject the malformed stream.
      _fail('Invalid CommandResult payload');
    }
    // Return CommandResultMessage( to the caller.
    // Set the command property of this widget/record.
    // Set the outcome property of this widget/record.
    // Set the detail property of this widget/record.
    return CommandResultMessage(
      command: Command.values[bytes[0] - 1],
      outcome: CommandOutcome.values[bytes[1]],
      detail: data.getUint32(4, Endian.big),
    );
  }

  // Validate archive text records, unique IDs, names and pagination.
  FileListMessage _decodeFileList(Uint8List payload) {
    // Initialize text to utf8.decode(payload, allowMalformed: false).
    final text = utf8.decode(payload, allowMalformed: false);
    // Initialize lines to text.split('\n').
    final lines = text.split('\n');
    // Test the condition lines.isEmpty || !lines.first.startsWith('next_cursor=').
    if (lines.isEmpty || !lines.first.startsWith('next_cursor=')) {
      // Mark the frame decoder failed and reject the malformed stream.
      _fail('Invalid FileList header');
    }
    // Initialize cursor Text to lines.first.substring('next_cursor='.length).
    final cursorText = lines.first.substring('next_cursor='.length);
    // Declare cursor for this operation.
    int? cursor;
    // Test the condition RegExp(r'^[0-9]+$').hasMatch(cursorText).
    if (RegExp(r'^[0-9]+$').hasMatch(cursorText)) {
      // Set cursor to int.tryParse(cursorText).
      cursor = int.tryParse(cursorText);
    }
    // Test the condition cursor == null || cursor < 0 || cursor > 0xffffffff.
    if (cursor == null || cursor < 0 || cursor > 0xffffffff) {
      // Mark the frame decoder failed and reject the malformed stream.
      _fail('Invalid FileList cursor');
    }
    // Initialize entries to <FileEntry>[].
    final entries = <FileEntry>[];
    // Initialize seen Ids to <int>{}.
    final seenIds = <int>{};
    // Initialize records to lines.skip(1).toList().
    final records = lines.skip(1).toList();
    // Test the condition records.isNotEmpty && records.last.isEmpty. If true, call records.removelast with the arguments shown here.
    if (records.isNotEmpty && records.last.isEmpty) records.removeLast();
    // Visit the specified items/indexes in order.
    for (final line in records) {
      // Initialize separator to line.indexOf('\t').
      final separator = line.indexOf('\t');
      // Test the condition separator <= 0 ||.
      // Call line.indexOf with the arguments shown here.
      if (separator <= 0 || separator == line.length - 1 || line.indexOf('\t', separator + 1) >= 0) {
        // Mark the frame decoder failed and reject the malformed stream.
        _fail('Invalid FileList entry');
      }
      // Initialize id Text to line.substring(0, separator).
      final idText = line.substring(0, separator);
      // Declare id for this operation.
      int? id;
      // Test the condition RegExp(r'^[0-9]+$').hasMatch(idText).
      if (RegExp(r'^[0-9]+$').hasMatch(idText)) {
        // Set id to int.tryParse(idText).
        id = int.tryParse(idText);
      }
      // Initialize name to line.substring(separator + 1).
      final name = line.substring(separator + 1);
      // Test the condition id == null ||.
      // Call utf8.encode with the arguments shown here.
      // Call name.contains with the arguments shown here.
      // Call name.contains with the arguments shown here.
      // Call name.contains with the arguments shown here.
      if (id == null ||
          id == 0 ||
          id > 0xffffffff ||
          !seenIds.add(id) ||
          utf8.encode(name).length > 128 ||
          name == '.' ||
          name == '..' ||
          name.contains('/') ||
          name.contains('\\') ||
          name.contains('\r') ||
          !name.endsWith('.wav')) {
        // Mark the frame decoder failed and reject the malformed stream.
        _fail('Invalid FileList identity or basename');
      }
      // Call entries.add with the arguments shown here.
      entries.add(FileEntry(id: id, basename: name));
      // Test the condition entries.length > 32. If true, mark the frame decoder failed and reject the malformed stream.
      if (entries.length > 32) _fail('FileList page contains too many entries');
    }
    // Test the condition !text.endsWith('\n'). If true, mark the frame decoder failed and reject the malformed stream.
    if (!text.endsWith('\n')) _fail('FileList records must end with newline');
    // Return FileListMessage(nextCursor: cursor, entries: entries) to the caller.
    return FileListMessage(nextCursor: cursor, entries: entries);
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

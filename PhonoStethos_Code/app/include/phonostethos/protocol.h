/**
 * protocol.h - Binary TCP protocol used by the Raspberry Pi server and Flutter GUI.
 *
 * Connections:
 * protocol.cpp implements the declared functions.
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

// Prevent repeated inclusion of this header.
#pragma once

// Fixed-size waveform and spectrum arrays.
#include <array>
// std::size_t for packet sizes.
#include <cstddef>
// Fixed-width integer types for packet fields.
#include <cstdint>
// File basenames in archive records.
#include <string>
// Byte payloads and lists of archive entries.
#include <vector>

// Keep these declarations in the project namespace and avoid global name collisions.
namespace phono::protocol {
// Wire type 0x01 identifies a waveform/FFT frame.
constexpr std::uint8_t kData = 0x01;
// Wire type 0x02 identifies the fixed five-byte capability frame.
constexpr std::uint8_t kStatus = 0x02;
// Wire type 0x03 identifies an archive page.
constexpr std::uint8_t kFileList = 0x03;
// Wire type 0x04 identifies authoritative server state.
constexpr std::uint8_t kState = 0x04;
// Wire type 0x05 identifies a command acknowledgement/result.
constexpr std::uint8_t kCommandResult = 0x05;
// A framed reply has a one-byte type followed by a four-byte payload length.
constexpr std::size_t kHeaderBytes = 5;
// Every GUI command has exactly one type byte and four big-endian argument bytes.
constexpr std::size_t kCommandBytes = 5;
// Number of waveform samples in a telemetry packet.
constexpr std::size_t kWaveformSamples = 1024;
// Number of FFT magnitudes in a telemetry packet.
constexpr std::size_t kSpectrumSamples = 512;
// Waveform and spectrum payload size in bytes.
constexpr std::size_t kDataPayloadBytes = (kWaveformSamples + kSpectrumSamples) * sizeof(float);
// Status is a special fixed five-byte frame with no length field.
constexpr std::size_t kStatusFrameBytes = 5;
// The versioned State payload contains 20 bytes, excluding its five-byte header.
constexpr std::size_t kStatePayloadBytes = 20;
// CommandResult contains eight payload bytes, excluding framing.
constexpr std::size_t kCommandResultPayloadBytes = 8;
// Reject an oversized payload before retaining/decoding more data.
constexpr std::size_t kMaxPayloadBytes = 16384;
// Bound the encoded archive page so it fits one control frame.
constexpr std::size_t kMaxFileListPayloadBytes = 8192;
// Send at most 32 file-ID/name records in one archive page.
constexpr std::size_t kMaxFileListEntries = 32;
// Limit each encoded basename to 128 UTF-8 bytes.
constexpr std::size_t kMaxBasenameBytes = 128;
// State version 1; the GUI rejects unsupported layouts.
constexpr std::uint8_t kProtocolVersion = 1;

// SET_GAIN has an unsigned integer value and State stores the gain in one byte.
// The original codes 1..20 already mean 1x..20x. They cannot represent 0.5/0.75/0.8.
// We reserve unused codes 101..103 for those three choices without changing any
// packet layout. They are identifiers, NOT amplification factors of 101x..103x.
// gain_multiplier() below translates them to 0.5f, 0.75f and 0.8f before DSP.
// The GUI uses the same codes but displays the actual multipliers on the slider.
// 0.5x volume.
constexpr std::uint8_t GAIN_HALF = 101;
// 0.75x volume.
constexpr std::uint8_t GAIN_THREE_QUARTERS = 102;
// 0.8x volume.
constexpr std::uint8_t GAIN_FOUR_FIFTHS = 103;

// Command byte values sent by the GUI.
enum class CommandType : std::uint8_t {
    // Set the selected filter profile.
    SET_MODE = 1,
    // Set the gain code.
    SET_GAIN = 2,
    // Start recording processed live audio.
    START_REC = 3,
    // Stop recording and finalize its WAV.
    STOP_REC = 4,
    // Play the selected recording.
    PLAY_AUDIO = 5,
    // Stop playback and return to live capture.
    STOP_PLAYBACK = 6,
    // Request safe USB removal.
    EJECT_USB = 7,
    // Request a page of recorded files.
    GET_ARCHIVE = 8,
    // Delete the selected recording.
    DELETE_RECORDING = 9,
};

// Audio transport state shared with the GUI.
enum class Transport : std::uint8_t {
    // Capture and process microphone audio.
    Live = 0,
    // Live processing with WAV recording enabled.
    Recording = 1,
    // Play samples from the selected WAV.
    Playback = 2,
    // An audio transition is in progress.
    Stopping = 3,
    // Storage ejection is in progress.
    Ejecting = 4,
    // An operation or audio error has left the system in an error state.
    Error = 5,
};

// Outcomes returned to the GUI for a command.
enum class Result : std::uint8_t {
    // Command finished successfully.
    Completed = 0,
    // Command accepted; completion will arrive later.
    AcceptedPending = 1,
    // Command rejected before execution.
    Rejected = 2,
    // An accepted operation failed.
    Failed = 3,
};

// Error codes transmitted to the GUI.
enum class Error : std::uint8_t {
    // No error.
    None = 0,
    // Insufficient storage space.
    DiskFull = 1,
    // USB storage unavailable or removed.
    StorageLost = 2,
    // Microphone capture unavailable.
    MicLost = 3,
    // Failed to open the requested file.
    OpenError = 4,
    // WAV write failed.
    WriteError = 5,
    // WAV finalization or close failed.
    FinalizeError = 6,
    // WAV read or playback data failure.
    ReadError = 7,
    // WAV format unsupported.
    UnsupportedWav = 8,
    // Recording buffer could not accept samples.
    RecordOverrun = 9,
    // TCP server or connection error.
    NetworkError = 10,
    // DSP initialization or processing error.
    DspError = 11,
    // Reserved power fault error code.
    PowerFault = 12,
    // Storage unmount failed.
    UnmountError = 13,
    // Invalid protocol data.
    ProtocolError = 14,
    // ALSA output failed.
    OutputError = 15,
    // Another operation is in progress.
    Busy = 16,
    // Command value is invalid.
    InvalidArgument = 17,
    // Selected archive ID is no longer valid.
    StaleFileId = 18,
    // LED device interface failed.
    LedDriverError = 19,
};

// Bit flags describing USB storage capabilities.
enum StorageFlag : std::uint8_t {
    StoragePresent = 1U << 0,

    StorageMounted = 1U << 1,

    StorageReadable = 1U << 2,

    StorageWritable = 1U << 3,

    StorageSpaceOk = 1U << 4,
};

struct CommandPacket {
    CommandType cmd_type{};

    std::uint32_t value = 0;
};

struct StatusPacket {
    std::uint8_t storage_mounted = 0;

    std::uint8_t allow_record = 0;

    std::uint8_t allow_playback = 0;

    std::uint8_t error_code = 0;
};

struct State {
    Transport transport = Transport::Live;

    std::uint8_t filter = 0;

    std::uint8_t gain = 1;

    std::uint8_t storage_flags = 0;

    std::uint8_t error_code = 0;

    std::uint32_t active_session = 0;

    std::uint32_t dropped_telemetry = 0;

    std::uint32_t recording_overruns = 0;
};

struct CommandResult {
    CommandType command{};
    // Store the API return code.
    Result result = Result::Completed;

    std::uint32_t detail = 0;
};

struct FileEntry {
    std::uint32_t id = 0;
    // File name without the directory path.
    std::string basename;
};

struct FileListPacket {
    std::uint32_t next_cursor = 0;

    std::vector<FileEntry> entries;
};

struct Frame {
    std::uint8_t type = 0;

    std::vector<std::uint8_t> payload;
};

// Big-endian integer and floating-point conversions.
// Read four bytes in network order.
std::uint32_t read_u32_be(const std::uint8_t* bytes);
// Read two bytes in network order.
std::uint16_t read_u16_be(const std::uint8_t* bytes);
// Append two bytes in network order.
void append_u16_be(std::vector<std::uint8_t>& out, std::uint16_t value);
// Append four bytes in network order.
void append_u32_be(std::vector<std::uint8_t>& out, std::uint32_t value);
// Reconstruct a float from its network-order bits.
float read_float_be(const std::uint8_t* bytes);
// Append a float's bits in network order.
void append_float_be(std::vector<std::uint8_t>& out, float value);

// Commands from the GUI and the gain values they use.
// Encode one five-byte command.
std::vector<std::uint8_t> make_command_packet(CommandPacket command);
// Read a complete command.
bool decode_command(const std::uint8_t* bytes, std::size_t size, CommandPacket& command);
// Check that the gain code is supported.
bool valid_gain_code(std::uint32_t code);
// Convert a gain code to the multiplier used by AudioDSP.
float gain_multiplier(std::uint32_t code);
// Check the argument for the command type.
bool valid_command_value(const CommandPacket& command);

// Frames sent back to the GUI.
// Add the type and length header.
std::vector<std::uint8_t> make_frame(std::uint8_t type, const std::vector<std::uint8_t>& payload);
// Encode the five-byte status reply.
std::vector<std::uint8_t> make_status_packet(const StatusPacket& status);
// Encode the current transport and settings.
std::vector<std::uint8_t> make_state_packet(const State& state);
// Encode a command acknowledgement or result.
std::vector<std::uint8_t> make_command_result_packet(const CommandResult& result);
// Encode an archive page.
std::vector<std::uint8_t> make_file_list_packet(std::uint32_t next_cursor, const std::vector<FileEntry>& entries);
// Time-domain audio samples.
// FFT magnitudes.
std::vector<std::uint8_t> make_data_packet(
    const std::array<float, kWaveformSamples>& waveform,
    const std::array<float, kSpectrumSamples>& spectrum);

// Validate and extract received reply frames.
// Check the allowed payload length for a frame type.
bool valid_frame_payload(std::uint8_t type, std::size_t length);
// Check the encoding used in archive names.
bool valid_utf8(const std::string& value);

// Keep partial TCP frames between reads.
class FrameDecoder {
public:
    // Add a new chunk of received bytes.
    bool append(const std::uint8_t* bytes, std::size_t size);
    // Remove and return one complete frame, when available.
    bool next(Frame& frame);
    // Report whether a malformed frame stopped decoding.
    bool failed() const;
    // Count bytes still waiting to be decoded.
    std::size_t buffered_bytes() const;

private:
    // Received bytes that have not yet been consumed.
    std::vector<std::uint8_t> buffer_;
    // Remember when the decoder encounters malformed input.
    bool failed_ = false;
};

// Decode the payload of an already separated reply frame.
// Read an unsigned decimal ID without overflow.
bool parse_decimal_id(const std::string& text, std::uint32_t& value);
// Read the archive page and next cursor.
bool parse_file_list(const std::vector<std::uint8_t>& payload, FileListPacket& result);
// Read the authoritative server state.
bool decode_state(const std::vector<std::uint8_t>& payload, State& state);
// Read the command outcome.
bool decode_command_result(const std::vector<std::uint8_t>& payload, CommandResult& result);
}

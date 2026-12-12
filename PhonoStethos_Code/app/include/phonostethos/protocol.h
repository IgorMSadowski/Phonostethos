/**
 * protocol.h - declares the client/server binary protocol.
 *
 * CONNECTIONS: Server managers and tests include this header and link protocol.cpp; Dart protocol.dart implements the same byte layouts for the GUI. In-memory records omit framing bytes that serialization adds explicitly. Gain codes 101/102/103 identify 0.5x/0.75x/0.8x; they are not multipliers themselves.
 *
 * FUNCTIONS:
 * - valid_utf8(): check utf8 before the value is accepted.
 * - read_u32_be(): read u32 be from the supplied input.
 * - read_u16_be(): read u16 be from the supplied input.
 * - append_u16_be(): append u16 be to the output byte vector.
 * - append_u32_be(): append u32 be to the output byte vector.
 * - read_float_be(): read float be from the supplied input.
 * - append_float_be(): append float be to the output byte vector.
 * - make_command_packet(): serialize command packet with the explicit network layout.
 * - decode_command(): validate and decode command from received bytes.
 * - valid_gain_code(): check gain code before the value is accepted.
 * - gain_multiplier(): translate a valid integer wire code into its real floating-point volume multiplier.
 * - valid_command_value(): check command value before the value is accepted.
 * - make_status_packet(): serialize status packet with the explicit network layout.
 * - make_frame(): serialize frame with the explicit network layout.
 * - make_state_packet(): serialize state packet with the explicit network layout.
 * - make_command_result_packet(): serialize command result packet with the explicit network layout.
 * - make_file_list_packet(): serialize file list packet with the explicit network layout.
 * - valid_frame_payload(): check frame payload before the value is accepted.
 * - append(): retain received bytes until a complete frame can be parsed.
 * - next(): extract and validate one complete buffered reply frame.
 * - failed(): report whether malformed input has put the decoder into a failed state.
 * - buffered_bytes(): return the received byte count still waiting to form a complete frame.
 * - parse_decimal_id(): validate unsigned decimal digits without overflow.
 * - parse_file_list(): decode validated archive IDs, basenames and the next-page cursor.
 * - decode_state(): validate and decode state from received bytes.
 * - decode_command_result(): validate and decode command result from received bytes.
 * - make_data_packet(): serialize data packet with the explicit network layout.
 */



// Compile these declarations once per translation unit, even if included repeatedly.
#pragma once

// Provide fixed-size waveform and spectrum arrays.
#include <array>
// Provide std::size_t for packet sizes.
#include <cstddef>
// Provide fixed-width integer types for packet fields.
#include <cstdint>
// Provide file basenames in archive records.
#include <string>
// Provide byte payloads and lists of archive entries.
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
// Initialize k Waveform Samples to 1024.
constexpr std::size_t kWaveformSamples = 1024;
// Initialize k Spectrum Samples to 512.
constexpr std::size_t kSpectrumSamples = 512;
// Initialize k Data Payload Bytes to (kWaveformSamples + kSpectrumSamples) * sizeof(float).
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


// Give the following named choices distinct typed values.
enum class CommandType : std::uint8_t {
    // Set SET MODE to 1,.
    SET_MODE = 1,
    // Set SET GAIN to 2,.
    SET_GAIN = 2,
    // Set START REC to 3,.
    START_REC = 3,
    // Set STOP REC to 4,.
    STOP_REC = 4,
    // Set PLAY AUDIO to 5,.
    PLAY_AUDIO = 5,
    // Set STOP PLAYBACK to 6,.
    STOP_PLAYBACK = 6,
    // Set EJECT USB to 7,.
    EJECT_USB = 7,
    // Set GET ARCHIVE to 8,.
    GET_ARCHIVE = 8,
    // Set DELETE RECORDING to 9,.
    DELETE_RECORDING = 9,
};

// Give the following named choices distinct typed values.
enum class Transport : std::uint8_t {
    // Set Live to 0,.
    Live = 0,
    // Set Recording to 1,.
    Recording = 1,
    // Set Playback to 2,.
    Playback = 2,
    // Set Stopping to 3,.
    Stopping = 3,
    // Set Ejecting to 4,.
    Ejecting = 4,
    // Set Error to 5,.
    Error = 5,
};

// Give the following named choices distinct typed values.
enum class Result : std::uint8_t {
    // Set Completed to 0,.
    Completed = 0,
    // Set Accepted Pending to 1,.
    AcceptedPending = 1,
    // Set Rejected to 2,.
    Rejected = 2,
    // Set Failed to 3,.
    Failed = 3,
};

// Give the following named choices distinct typed values.
enum class Error : std::uint8_t {
    // Set None to 0,.
    None = 0,
    // Set Disk Full to 1,.
    DiskFull = 1,
    // Set Storage Lost to 2,.
    StorageLost = 2,
    // Set Mic Lost to 3,.
    MicLost = 3,
    // Set Open Error to 4,.
    OpenError = 4,
    // Set Write Error to 5,.
    WriteError = 5,
    // Set Finalize Error to 6,.
    FinalizeError = 6,
    // Set Read Error to 7,.
    ReadError = 7,
    // Set Unsupported Wav to 8,.
    UnsupportedWav = 8,
    // Set Record Overrun to 9,.
    RecordOverrun = 9,
    // Set Network Error to 10,.
    NetworkError = 10,
    // Set Dsp Error to 11,.
    DspError = 11,
    // Set Power Fault to 12,.
    PowerFault = 12,
    // Set Unmount Error to 13,.
    UnmountError = 13,
    // Set Protocol Error to 14,.
    ProtocolError = 14,
    // Set Output Error to 15,.
    OutputError = 15,
    // Set Busy to 16,.
    Busy = 16,
    // Set Invalid Argument to 17,.
    InvalidArgument = 17,
    // Set Stale File Id to 18,.
    StaleFileId = 18,
    // Set Led Driver Error to 19,.
    LedDriverError = 19,
};

// Give the following named choices distinct typed values.
enum StorageFlag : std::uint8_t {
    // Set Storage Present to 1U << 0,.
    StoragePresent = 1U << 0,
    // Set Storage Mounted to 1U << 1,.
    StorageMounted = 1U << 1,
    // Set Storage Readable to 1U << 2,.
    StorageReadable = 1U << 2,
    // Set Storage Writable to 1U << 3,.
    StorageWritable = 1U << 3,
    // Set Storage Space Ok to 1U << 4,.
    StorageSpaceOk = 1U << 4,
};

// Group the related fields in one plain data record.
struct CommandPacket {
    // Declare cmd type for this operation.
    CommandType cmd_type{};
    // Initialize value to 0.
    std::uint32_t value = 0;
};

// Group the related fields in one plain data record.
struct StatusPacket {
    // Initialize storage mounted to 0.
    std::uint8_t storage_mounted = 0;
    // Initialize allow record to 0.
    std::uint8_t allow_record = 0;
    // Initialize allow playback to 0.
    std::uint8_t allow_playback = 0;
    // Initialize error code to 0.
    std::uint8_t error_code = 0;
};

// Group the related fields in one plain data record.
struct State {
    // Initialize transport to Transport::Live.
    Transport transport = Transport::Live;
    // Initialize filter to 0.
    std::uint8_t filter = 0;
    // Initialize gain to 1.
    std::uint8_t gain = 1;
    // Initialize storage flags to 0.
    std::uint8_t storage_flags = 0;
    // Initialize error code to 0.
    std::uint8_t error_code = 0;
    // Initialize active session to 0.
    std::uint32_t active_session = 0;
    // Initialize dropped telemetry to 0.
    std::uint32_t dropped_telemetry = 0;
    // Initialize recording overruns to 0.
    std::uint32_t recording_overruns = 0;
};

// Group the related fields in one plain data record.
struct CommandResult {
    // Declare command for this operation.
    CommandType command{};
    // Initialize result to Result::Completed.
    Result result = Result::Completed;
    // Initialize detail to 0.
    std::uint32_t detail = 0;
};

// Group the related fields in one plain data record.
struct FileEntry {
    // Initialize id to 0.
    std::uint32_t id = 0;
    // Declare basename for this operation.
    std::string basename;
};

// Group the related fields in one plain data record.
struct FileListPacket {
    // Initialize next cursor to 0.
    std::uint32_t next_cursor = 0;
    // Declare entries for this operation.
    std::vector<FileEntry> entries;
};

// Group the related fields in one plain data record.
struct Frame {
    // Initialize type to 0.
    std::uint8_t type = 0;
    // Declare payload for this operation.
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

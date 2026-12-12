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



#pragma once // Compile these declarations once per translation unit, even if included repeatedly.

#include <array> // Provide fixed-size waveform and spectrum arrays.
#include <cstddef> // Provide std::size_t for packet sizes.
#include <cstdint> // Provide fixed-width integer types for packet fields.
#include <string> // Provide file basenames in archive records.
#include <vector> // Provide byte payloads and lists of archive entries.

namespace phono::protocol { // Keep these declarations in the project namespace and avoid global name collisions.

constexpr std::uint8_t kData = 0x01; // Wire type 0x01 identifies a waveform/FFT frame.
constexpr std::uint8_t kStatus = 0x02; // Wire type 0x02 identifies the fixed five-byte capability frame.
constexpr std::uint8_t kFileList = 0x03; // Wire type 0x03 identifies an archive page.
constexpr std::uint8_t kState = 0x04; // Wire type 0x04 identifies authoritative server state.
constexpr std::uint8_t kCommandResult = 0x05; // Wire type 0x05 identifies a command acknowledgement/result.
constexpr std::size_t kHeaderBytes = 5; // A framed reply has a one-byte type followed by a four-byte payload length.
constexpr std::size_t kCommandBytes = 5; // Every GUI command has exactly one type byte and four big-endian argument bytes.
constexpr std::size_t kWaveformSamples = 1024; // Initialize k Waveform Samples to 1024.
constexpr std::size_t kSpectrumSamples = 512; // Initialize k Spectrum Samples to 512.
constexpr std::size_t kDataPayloadBytes = (kWaveformSamples + kSpectrumSamples) * sizeof(float); // Initialize k Data Payload Bytes to (kWaveformSamples + kSpectrumSamples) * sizeof(float).
constexpr std::size_t kStatusFrameBytes = 5; // Status is a special fixed five-byte frame with no length field.
constexpr std::size_t kStatePayloadBytes = 20; // The versioned State payload contains 20 bytes, excluding its five-byte header.
constexpr std::size_t kCommandResultPayloadBytes = 8; // CommandResult contains eight payload bytes, excluding framing.
constexpr std::size_t kMaxPayloadBytes = 16384; // Reject an oversized payload before retaining/decoding more data.
constexpr std::size_t kMaxFileListPayloadBytes = 8192; // Bound the encoded archive page so it fits one control frame.
constexpr std::size_t kMaxFileListEntries = 32; // Send at most 32 file-ID/name records in one archive page.
constexpr std::size_t kMaxBasenameBytes = 128; // Limit each encoded basename to 128 UTF-8 bytes.
constexpr std::uint8_t kProtocolVersion = 1; // State version 1; the GUI rejects unsupported layouts.

// SET_GAIN has an unsigned integer value and State stores the gain in one byte.
// The original codes 1..20 already mean 1x..20x. They cannot represent 0.5/0.75/0.8.
// We reserve unused codes 101..103 for those three choices without changing any
// packet layout. They are identifiers, NOT amplification factors of 101x..103x.
// gain_multiplier() below translates them to 0.5f, 0.75f and 0.8f before DSP.
// The GUI uses the same codes but displays the actual multipliers on the slider.
constexpr std::uint8_t GAIN_HALF = 101;           // 0.5x volume.
constexpr std::uint8_t GAIN_THREE_QUARTERS = 102; // 0.75x volume.
constexpr std::uint8_t GAIN_FOUR_FIFTHS = 103;    // 0.8x volume.


enum class CommandType : std::uint8_t { // Give the following named choices distinct typed values.
    SET_MODE = 1, // Set SET MODE to 1,.
    SET_GAIN = 2, // Set SET GAIN to 2,.
    START_REC = 3, // Set START REC to 3,.
    STOP_REC = 4, // Set STOP REC to 4,.
    PLAY_AUDIO = 5, // Set PLAY AUDIO to 5,.
    STOP_PLAYBACK = 6, // Set STOP PLAYBACK to 6,.
    EJECT_USB = 7, // Set EJECT USB to 7,.
    GET_ARCHIVE = 8, // Set GET ARCHIVE to 8,.
    DELETE_RECORDING = 9, // Set DELETE RECORDING to 9,.
}; // End this block, declaration or argument list.

enum class Transport : std::uint8_t { // Give the following named choices distinct typed values.
    Live = 0, // Set Live to 0,.
    Recording = 1, // Set Recording to 1,.
    Playback = 2, // Set Playback to 2,.
    Stopping = 3, // Set Stopping to 3,.
    Ejecting = 4, // Set Ejecting to 4,.
    Error = 5, // Set Error to 5,.
}; // End this block, declaration or argument list.

enum class Result : std::uint8_t { // Give the following named choices distinct typed values.
    Completed = 0, // Set Completed to 0,.
    AcceptedPending = 1, // Set Accepted Pending to 1,.
    Rejected = 2, // Set Rejected to 2,.
    Failed = 3, // Set Failed to 3,.
}; // End this block, declaration or argument list.

enum class Error : std::uint8_t { // Give the following named choices distinct typed values.
    None = 0, // Set None to 0,.
    DiskFull = 1, // Set Disk Full to 1,.
    StorageLost = 2, // Set Storage Lost to 2,.
    MicLost = 3, // Set Mic Lost to 3,.
    OpenError = 4, // Set Open Error to 4,.
    WriteError = 5, // Set Write Error to 5,.
    FinalizeError = 6, // Set Finalize Error to 6,.
    ReadError = 7, // Set Read Error to 7,.
    UnsupportedWav = 8, // Set Unsupported Wav to 8,.
    RecordOverrun = 9, // Set Record Overrun to 9,.
    NetworkError = 10, // Set Network Error to 10,.
    DspError = 11, // Set Dsp Error to 11,.
    PowerFault = 12, // Set Power Fault to 12,.
    UnmountError = 13, // Set Unmount Error to 13,.
    ProtocolError = 14, // Set Protocol Error to 14,.
    OutputError = 15, // Set Output Error to 15,.
    Busy = 16, // Set Busy to 16,.
    InvalidArgument = 17, // Set Invalid Argument to 17,.
    StaleFileId = 18, // Set Stale File Id to 18,.
    LedDriverError = 19, // Set Led Driver Error to 19,.
}; // End this block, declaration or argument list.

enum StorageFlag : std::uint8_t { // Give the following named choices distinct typed values.
    StoragePresent = 1U << 0, // Set Storage Present to 1U << 0,.
    StorageMounted = 1U << 1, // Set Storage Mounted to 1U << 1,.
    StorageReadable = 1U << 2, // Set Storage Readable to 1U << 2,.
    StorageWritable = 1U << 3, // Set Storage Writable to 1U << 3,.
    StorageSpaceOk = 1U << 4, // Set Storage Space Ok to 1U << 4,.
}; // End this block, declaration or argument list.

struct CommandPacket { // Group the related fields in one plain data record.
    CommandType cmd_type{}; // Declare cmd type for this operation.
    std::uint32_t value = 0; // Initialize value to 0.
}; // End this block, declaration or argument list.

struct StatusPacket { // Group the related fields in one plain data record.
    std::uint8_t storage_mounted = 0; // Initialize storage mounted to 0.
    std::uint8_t allow_record = 0; // Initialize allow record to 0.
    std::uint8_t allow_playback = 0; // Initialize allow playback to 0.
    std::uint8_t error_code = 0; // Initialize error code to 0.
}; // End this block, declaration or argument list.

struct State { // Group the related fields in one plain data record.
    Transport transport = Transport::Live; // Initialize transport to Transport::Live.
    std::uint8_t filter = 0; // Initialize filter to 0.
    std::uint8_t gain = 1; // Initialize gain to 1.
    std::uint8_t storage_flags = 0; // Initialize storage flags to 0.
    std::uint8_t error_code = 0; // Initialize error code to 0.
    std::uint32_t active_session = 0; // Initialize active session to 0.
    std::uint32_t dropped_telemetry = 0; // Initialize dropped telemetry to 0.
    std::uint32_t recording_overruns = 0; // Initialize recording overruns to 0.
}; // End this block, declaration or argument list.

struct CommandResult { // Group the related fields in one plain data record.
    CommandType command{}; // Declare command for this operation.
    Result result = Result::Completed; // Initialize result to Result::Completed.
    std::uint32_t detail = 0; // Initialize detail to 0.
}; // End this block, declaration or argument list.

struct FileEntry { // Group the related fields in one plain data record.
    std::uint32_t id = 0; // Initialize id to 0.
    std::string basename; // Declare basename for this operation.
}; // End this block, declaration or argument list.

struct FileListPacket { // Group the related fields in one plain data record.
    std::uint32_t next_cursor = 0; // Initialize next cursor to 0.
    std::vector<FileEntry> entries; // Declare entries for this operation.
}; // End this block, declaration or argument list.

struct Frame { // Group the related fields in one plain data record.
    std::uint8_t type = 0; // Initialize type to 0.
    std::vector<std::uint8_t> payload; // Declare payload for this operation.
}; // End this block, declaration or argument list.

// Big-endian integer and floating-point conversions.
std::uint32_t read_u32_be(const std::uint8_t* bytes); // Read four bytes in network order.
std::uint16_t read_u16_be(const std::uint8_t* bytes); // Read two bytes in network order.
void append_u16_be(std::vector<std::uint8_t>& out, std::uint16_t value); // Append two bytes in network order.
void append_u32_be(std::vector<std::uint8_t>& out, std::uint32_t value); // Append four bytes in network order.
float read_float_be(const std::uint8_t* bytes); // Reconstruct a float from its network-order bits.
void append_float_be(std::vector<std::uint8_t>& out, float value); // Append a float's bits in network order.

// Commands from the GUI and the gain values they use.
std::vector<std::uint8_t> make_command_packet(CommandPacket command); // Encode one five-byte command.
bool decode_command(const std::uint8_t* bytes, std::size_t size, CommandPacket& command); // Read a complete command.
bool valid_gain_code(std::uint32_t code); // Check that the gain code is supported.
float gain_multiplier(std::uint32_t code); // Convert a gain code to the multiplier used by AudioDSP.
bool valid_command_value(const CommandPacket& command); // Check the argument for the command type.

// Frames sent back to the GUI.
std::vector<std::uint8_t> make_frame(std::uint8_t type, const std::vector<std::uint8_t>& payload); // Add the type and length header.
std::vector<std::uint8_t> make_status_packet(const StatusPacket& status); // Encode the five-byte status reply.
std::vector<std::uint8_t> make_state_packet(const State& state); // Encode the current transport and settings.
std::vector<std::uint8_t> make_command_result_packet(const CommandResult& result); // Encode a command acknowledgement or result.
std::vector<std::uint8_t> make_file_list_packet(std::uint32_t next_cursor, const std::vector<FileEntry>& entries); // Encode an archive page.
std::vector<std::uint8_t> make_data_packet(
    const std::array<float, kWaveformSamples>& waveform, // Time-domain audio samples.
    const std::array<float, kSpectrumSamples>& spectrum); // FFT magnitudes.

// Validate and extract received reply frames.
bool valid_frame_payload(std::uint8_t type, std::size_t length); // Check the allowed payload length for a frame type.
bool valid_utf8(const std::string& value); // Check the encoding used in archive names.

class FrameDecoder { // Keep partial TCP frames between reads.
public:
    bool append(const std::uint8_t* bytes, std::size_t size); // Add a new chunk of received bytes.
    bool next(Frame& frame); // Remove and return one complete frame, when available.
    bool failed() const; // Report whether a malformed frame stopped decoding.
    std::size_t buffered_bytes() const; // Count bytes still waiting to be decoded.

private:
    std::vector<std::uint8_t> buffer_; // Received bytes that have not yet been consumed.
    bool failed_ = false; // Remember when the decoder encounters malformed input.
};

// Decode the payload of an already separated reply frame.
bool parse_decimal_id(const std::string& text, std::uint32_t& value); // Read an unsigned decimal ID without overflow.
bool parse_file_list(const std::vector<std::uint8_t>& payload, FileListPacket& result); // Read the archive page and next cursor.
bool decode_state(const std::vector<std::uint8_t>& payload, State& state); // Read the authoritative server state.
bool decode_command_result(const std::vector<std::uint8_t>& payload, CommandResult& result); // Read the command outcome.

} // namespace phono::protocol

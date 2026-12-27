// Minimal 32-bit float stereo WAV writer and reader (RIFF/WAVE, IEEE float).
// Only what the harness writes back out: one interleaved float buffer per file.
// The reader accepts what `write` produces plus WAVE_FORMAT_EXTENSIBLE headers whose
// SubFormat is IEEE float; anything else is rejected with a descriptive error.

#ifndef HARNESS_WAV_HPP
#define HARNESS_WAV_HPP

#include <cstdint>
#include <cstring>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace harness::wav {

struct File {
    int channels = 0;
    int32_t sampleRate = 0;
    std::vector<float> samples; // interleaved
    size_t frames() const
    {
        return channels > 0 ? samples.size() / static_cast<size_t>(channels) : 0;
    }
};

inline void putU32(std::vector<uint8_t>& out, uint32_t v)
{
    out.push_back(static_cast<uint8_t>(v));
    out.push_back(static_cast<uint8_t>(v >> 8));
    out.push_back(static_cast<uint8_t>(v >> 16));
    out.push_back(static_cast<uint8_t>(v >> 24));
}
inline void putU16(std::vector<uint8_t>& out, uint16_t v)
{
    out.push_back(static_cast<uint8_t>(v));
    out.push_back(static_cast<uint8_t>(v >> 8));
}

[[noreturn]] inline void fail(const std::string& what)
{
    throw std::runtime_error(what);
}

/// Writes `samples` (interleaved, `channels` per frame) as a 32-bit float WAV.
inline void
write(const std::string& path, const std::vector<float>& samples, int channels, int32_t sampleRate)
{
    if (channels != 2)
        fail("only 32-bit float stereo WAV files can be written");
    if (sampleRate <= 0)
        fail("WAV sample rate must be positive: " + std::to_string(sampleRate));
    if (samples.size() % static_cast<size_t>(channels) != 0)
        fail("WAV samples are not a whole number of stereo frames");
    const uint64_t dataBytes = static_cast<uint64_t>(samples.size()) * sizeof(float);
    if (dataBytes > static_cast<uint64_t>(std::numeric_limits<uint32_t>::max()) - 36u)
        fail("WAV data is too large for a 32-bit RIFF file");
    const uint16_t blockAlign = static_cast<uint16_t>(channels * sizeof(float));
    const uint64_t byteRate =
        static_cast<uint64_t>(static_cast<uint32_t>(sampleRate)) * blockAlign;
    if (byteRate > std::numeric_limits<uint32_t>::max())
        fail(
            "WAV sample rate is too high for the 32-bit byte rate field: " +
            std::to_string(sampleRate)
        );

    std::vector<uint8_t> header;
    header.reserve(44);
    for (char c : {'R', 'I', 'F', 'F'})
        header.push_back(static_cast<uint8_t>(c));
    putU32(header, static_cast<uint32_t>(36u + dataBytes));
    for (char c : {'W', 'A', 'V', 'E'})
        header.push_back(static_cast<uint8_t>(c));
    for (char c : {'f', 'm', 't', ' '})
        header.push_back(static_cast<uint8_t>(c));
    putU32(header, 16); // fmt chunk size
    putU16(header, 3);  // IEEE float
    putU16(header, static_cast<uint16_t>(channels));
    putU32(header, static_cast<uint32_t>(sampleRate));
    putU32(header, static_cast<uint32_t>(byteRate)); // byte rate
    putU16(header, blockAlign);
    putU16(header, 32); // bits per sample
    for (char c : {'d', 'a', 't', 'a'})
        header.push_back(static_cast<uint8_t>(c));
    putU32(header, static_cast<uint32_t>(dataBytes));

    std::ofstream out(path, std::ios::binary);
    if (!out)
        fail("cannot write '" + path + "'");
    out.write(
        reinterpret_cast<const char*>(header.data()), static_cast<std::streamsize>(header.size())
    );
    if (dataBytes > 0)
        out.write(
            reinterpret_cast<const char*>(samples.data()), static_cast<std::streamsize>(dataBytes)
        );
    if (!out)
        fail("cannot write '" + path + "'");
}

inline uint32_t getU32(const std::vector<uint8_t>& in, size_t at)
{
    return static_cast<uint32_t>(in[at]) | (static_cast<uint32_t>(in[at + 1]) << 8) |
           (static_cast<uint32_t>(in[at + 2]) << 16) | (static_cast<uint32_t>(in[at + 3]) << 24);
}
inline uint16_t getU16(const std::vector<uint8_t>& in, size_t at)
{
    return static_cast<uint16_t>(in[at]) |
           static_cast<uint16_t>(static_cast<uint16_t>(in[at + 1]) << 8);
}

// WAVE_FORMAT_EXTENSIBLE's SubFormat GUID for IEEE float, in on-disk byte order:
// KSDATAFORMAT_SUBTYPE_IEEE_FLOAT = {00000003-0000-0010-8000-00AA00389B71}.
inline constexpr uint8_t kIeeeFloatSubFormat[16] = {
    0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00,
    0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71,
};
inline constexpr uint16_t kFormatIeeeFloat = 3;
inline constexpr uint16_t kFormatExtensible = 0xFFFE;
inline constexpr uint16_t kChannels = 2;
inline constexpr uint16_t kBitsPerSample = 32;
inline constexpr uint16_t kBlockAlign = kChannels * (kBitsPerSample / 8);

/// Reads a 32-bit float WAV file written by `write` (also accepts extensible headers whose
/// SubFormat is IEEE float). Every chunk must lie within the declared RIFF size, `fmt` and
/// `data` must each appear once, and the format must be 32-bit float stereo.
inline File read(const std::string& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
        fail("cannot read '" + path + "'");
    std::vector<uint8_t> bytes(
        (std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()
    );
    if (bytes.size() < 4 || std::memcmp(bytes.data(), "RIFF", 4) != 0)
        fail("not a RIFF file: '" + path + "'");
    if (bytes.size() < 12)
        fail("truncated WAV (RIFF/WAVE header) in '" + path + "'");
    if (std::memcmp(bytes.data() + 8, "WAVE", 4) != 0)
        fail("not a WAVE file: '" + path + "'");

    const uint32_t riffSize = getU32(bytes, 4);
    if (riffSize < 4)
        fail("invalid WAV (declared RIFF size is too small) in '" + path + "'");
    const uint64_t riffEnd = 8ull + static_cast<uint64_t>(riffSize);
    if (riffEnd > bytes.size())
        fail("truncated WAV (declared RIFF size exceeds the file size) in '" + path + "'");

    File file;
    bool fmtSeen = false, dataSeen = false;
    uint64_t dataStart = 0, dataSize = 0;
    uint64_t frameBytes = 0;
    uint64_t offset = 12;
    while (offset < riffEnd) {
        if (riffEnd - offset < 8)
            fail("truncated WAV (incomplete chunk header) in '" + path + "'");
        const size_t at = static_cast<size_t>(offset);
        const std::string tag(reinterpret_cast<const char*>(bytes.data() + at), 4);
        const uint32_t size = getU32(bytes, at + 4);
        const uint64_t payloadStart = offset + 8;
        if (static_cast<uint64_t>(size) > riffEnd - payloadStart)
            fail(
                "truncated WAV ('" + tag + "' chunk exceeds the declared RIFF size): '" + path +
                "'"
            );
        const uint64_t payloadEnd = payloadStart + static_cast<uint64_t>(size);
        // RIFF chunks are padded to an even size; the pad byte is part of the RIFF.
        const uint64_t paddedEnd = payloadEnd + (size & 1u);
        if (paddedEnd > riffEnd)
            fail(
                "invalid WAV ('" + tag +
                "' chunk padding extends past the declared RIFF size): '" + path + "'"
            );

        if (tag == "fmt ") {
            if (fmtSeen)
                fail("invalid WAV (duplicate fmt chunk) in '" + path + "'");
            if (size < 16)
                fail("invalid WAV (fmt chunk is too small) in '" + path + "'");
            const size_t fmt = static_cast<size_t>(payloadStart);
            const uint16_t format = getU16(bytes, fmt);
            const uint16_t channels = getU16(bytes, fmt + 2);
            const uint32_t sampleRate = getU32(bytes, fmt + 4);
            const uint32_t byteRate = getU32(bytes, fmt + 8);
            const uint16_t blockAlign = getU16(bytes, fmt + 12);
            const uint16_t bits = getU16(bytes, fmt + 14);
            if (format == kFormatExtensible) {
                if (size < 40)
                    fail("invalid WAV (extensible fmt chunk is too small) in '" + path + "'");
                const uint16_t extensionSize = getU16(bytes, fmt + 16);
                const uint16_t validBits = getU16(bytes, fmt + 18);
                if (extensionSize < 22 || static_cast<size_t>(extensionSize) + 18 > size)
                    fail("invalid WAV (bad extensible fmt extension size) in '" + path + "'");
                if (std::memcmp(
                        bytes.data() + fmt + 24, kIeeeFloatSubFormat, sizeof(kIeeeFloatSubFormat)
                    ) != 0)
                    fail(
                        "only IEEE float WAV files are supported (bad extensible SubFormat "
                        "GUID): '" +
                        path + "'"
                    );
                if (validBits != 0 && validBits != kBitsPerSample)
                    fail(
                        "only 32-bit float stereo WAV files are supported (extensible valid "
                        "bits: " +
                        std::to_string(validBits) + "): '" + path + "'"
                    );
            }
            else if (format != kFormatIeeeFloat)
                fail(
                    "only 32-bit float stereo WAV files are supported (format tag " +
                    std::to_string(format) + "): '" + path + "'"
                );
            if (channels != kChannels)
                fail(
                    "only 32-bit float stereo WAV files are supported (channels: " +
                    std::to_string(channels) + "): '" + path + "'"
                );
            if (bits != kBitsPerSample)
                fail(
                    "only 32-bit float stereo WAV files are supported (bits per sample: " +
                    std::to_string(bits) + "): '" + path + "'"
                );
            if (blockAlign != kBlockAlign)
                fail(
                    "invalid WAV (block align " + std::to_string(blockAlign) +
                    " does not match 32-bit stereo): '" + path + "'"
                );
            if (sampleRate == 0 ||
                sampleRate > static_cast<uint32_t>(std::numeric_limits<int32_t>::max()))
                fail(
                    "invalid WAV (sample rate " + std::to_string(sampleRate) +
                    " is out of range): '" + path + "'"
                );
            const uint64_t expectedByteRate = static_cast<uint64_t>(sampleRate) * blockAlign;
            if (expectedByteRate > std::numeric_limits<uint32_t>::max() ||
                byteRate != static_cast<uint32_t>(expectedByteRate))
                fail(
                    "invalid WAV (byte rate " + std::to_string(byteRate) +
                    " does not match sample rate and block align): '" + path + "'"
                );
            file.channels = static_cast<int>(channels);
            file.sampleRate = static_cast<int32_t>(sampleRate);
            frameBytes = blockAlign;
            fmtSeen = true;
        }
        else if (tag == "data") {
            if (dataSeen)
                fail("invalid WAV (duplicate data chunk) in '" + path + "'");
            dataStart = payloadStart;
            dataSize = size;
            dataSeen = true;
        }
        offset = paddedEnd;
    }
    if (!fmtSeen || !dataSeen)
        fail("WAV file without fmt/data chunks: '" + path + "'");
    if (dataSize % frameBytes != 0)
        fail(
            "invalid WAV (data chunk size " + std::to_string(dataSize) +
            " is not a multiple of the " + std::to_string(frameBytes) + "-byte frame): '" + path +
            "'"
        );
    const size_t count = static_cast<size_t>(dataSize / sizeof(float));
    file.samples.resize(count);
    if (count > 0)
        std::memcpy(
            file.samples.data(), bytes.data() + static_cast<size_t>(dataStart),
            count * sizeof(float)
        );
    return file;
}

} // namespace harness::wav

#endif // HARNESS_WAV_HPP

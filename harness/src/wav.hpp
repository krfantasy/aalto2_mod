// Minimal 32-bit float stereo WAV writer and reader (RIFF/WAVE, IEEE float).
// Only what the harness writes back out: one interleaved float buffer per file.

#ifndef HARNESS_WAV_HPP
#define HARNESS_WAV_HPP

#include <cstdint>
#include <cstring>
#include <fstream>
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
    const size_t dataBytes = samples.size() * sizeof(float);
    std::vector<uint8_t> header;
    header.reserve(44);
    const uint32_t riffSize = static_cast<uint32_t>(36 + dataBytes);
    for (char c : {'R', 'I', 'F', 'F'})
        header.push_back(static_cast<uint8_t>(c));
    putU32(header, riffSize);
    for (char c : {'W', 'A', 'V', 'E'})
        header.push_back(static_cast<uint8_t>(c));
    for (char c : {'f', 'm', 't', ' '})
        header.push_back(static_cast<uint8_t>(c));
    putU32(header, 16); // fmt chunk size
    putU16(header, 3);  // IEEE float
    putU16(header, static_cast<uint16_t>(channels));
    putU32(header, static_cast<uint32_t>(sampleRate));
    const uint16_t blockAlign = static_cast<uint16_t>(channels * sizeof(float));
    putU32(header, static_cast<uint32_t>(sampleRate) * blockAlign); // byte rate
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

/// Reads a 32-bit float WAV file written by `write` (also accepts extensible-float headers).
inline File read(const std::string& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
        fail("cannot read '" + path + "'");
    std::vector<uint8_t> bytes(
        (std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()
    );
    auto need = [&](size_t count, size_t at, const char* what) {
        if (at + count > bytes.size())
            fail(std::string("truncated WAV ('") + what + "') in '" + path + "'");
    };
    if (bytes.size() < 12 || bytes[0] != 'R' || bytes[1] != 'I' || bytes[2] != 'F' ||
        bytes[3] != 'F')
        fail("not a RIFF file: '" + path + "'");

    File file;
    bool fmtSeen = false, dataSeen = false;
    size_t offset = 12;
    while (offset + 8 <= bytes.size()) {
        const uint32_t size = getU32(bytes, offset + 4);
        const bool isFmt =
            bytes[offset] == 'f' && bytes[offset + 1] == 'm' && bytes[offset + 2] == 't';
        const bool isData =
            bytes[offset] == 'd' && bytes[offset + 1] == 'a' && bytes[offset + 2] == 't';
        if (isFmt) {
            need(16, offset + 8, "fmt");
            const uint16_t format = getU16(bytes, offset + 8);
            file.channels = static_cast<int>(getU16(bytes, offset + 10));
            file.sampleRate = static_cast<int32_t>(getU32(bytes, offset + 12));
            const uint16_t bits = getU16(bytes, offset + 22);
            const bool floatFormat = format == 3 || (format == 0xFFFE && size >= 40);
            if (!floatFormat || file.channels != 2 || bits != 32)
                fail("only 32-bit float stereo WAV files are supported: '" + path + "'");
            fmtSeen = true;
        }
        else if (isData) {
            need(size, offset + 8, "data");
            const size_t count = size / sizeof(float);
            file.samples.resize(count);
            std::memcpy(file.samples.data(), bytes.data() + offset + 8, count * sizeof(float));
            dataSeen = true;
        }
        offset += 8 + size + (size & 1); // chunks are padded to an even size
    }
    if (!fmtSeen || !dataSeen)
        fail("WAV file without fmt/data chunks: '" + path + "'");
    return file;
}

} // namespace harness::wav

#endif // HARNESS_WAV_HPP

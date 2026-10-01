#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace wav {
inline uint16_t u16(const unsigned char* p) { return uint16_t(p[0]) | (uint16_t(p[1]) << 8); }
inline uint32_t u32(const unsigned char* p) { return uint32_t(u16(p)) | (uint32_t(u16(p + 2)) << 16); }
inline void read(std::istream& in, unsigned char* p, size_t n) {
    if (!in.read(reinterpret_cast<char*>(p), static_cast<std::streamsize>(n)))
        throw std::runtime_error("truncated WAV");
}
// Strict RIFF/PCM16 reader. Reject unsupported formats instead of interpreting them as PCM.
inline std::vector<float> read16kMono(const std::string& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) throw std::runtime_error("cannot open WAV: " + path);
    const auto size = in.tellg();
    if (size < 12 || size > 256 * 1024 * 1024) throw std::runtime_error("WAV size outside 12 B..256 MiB");
    in.seekg(0);
    unsigned char h[12]; read(in, h, 12);
    if (std::string(reinterpret_cast<char*>(h), 4) != "RIFF" ||
        std::string(reinterpret_cast<char*>(h + 8), 4) != "WAVE")
        throw std::runtime_error("expected RIFF/WAVE");
    const uint64_t end = uint64_t(u32(h + 4)) + 8;
    if (end < 12 || end > static_cast<uint64_t>(size)) throw std::runtime_error("invalid RIFF length");
    bool haveFmt = false, haveData = false;
    uint64_t dataOffset = 0;
    uint32_t dataSize = 0;
    for (uint64_t pos = 12; pos < end;) {
        if (end - pos < 8) throw std::runtime_error("incomplete WAV chunk header");
        in.seekg(static_cast<std::streamoff>(pos));
        unsigned char chunk[8]; read(in, chunk, 8);
        const uint32_t n = u32(chunk + 4);
        const uint64_t next = pos + 8 + uint64_t(n) + (n & 1U);
        if (next > end) throw std::runtime_error("WAV chunk exceeds RIFF boundary");
        const std::string id(reinterpret_cast<char*>(chunk), 4);
        if (id == "fmt ") {
            if (haveFmt || n < 16) throw std::runtime_error("invalid/duplicate fmt chunk");
            unsigned char fmt[16]; read(in, fmt, 16);
            if (u16(fmt) != 1 || u16(fmt + 2) != 1 || u32(fmt + 4) != 16000 ||
                u32(fmt + 8) != 32000 || u16(fmt + 12) != 2 || u16(fmt + 14) != 16)
                throw std::runtime_error("need PCM16 mono 16000 Hz WAV (not float/extensible/stereo)");
            haveFmt = true;
        } else if (id == "data") {
            if (haveData || n == 0 || n % 2) throw std::runtime_error("invalid/duplicate/empty data chunk");
            haveData = true; dataOffset = pos + 8; dataSize = n;
        }
        pos = next;
    }
    if (!haveFmt || !haveData) throw std::runtime_error("WAV missing fmt/data");
    in.seekg(static_cast<std::streamoff>(dataOffset));
    std::vector<float> out(dataSize / 2);
    for (auto& sample : out) {
        unsigned char b[2]; read(in, b, 2);
        const int v = u16(b);
        sample = (v >= 32768 ? v - 65536 : v) / 32768.0f;
    }
    return out;
}
inline void put16(std::ostream& out, uint16_t v) {
    const char b[] = {char(v & 255), char((v >> 8) & 255)}; out.write(b, 2);
}
inline void put32(std::ostream& out, uint32_t v) { put16(out, uint16_t(v)); put16(out, uint16_t(v >> 16)); }

// Bounded in-memory capture: no file I/O on the capture callback or inference path.
// PCM16 is for audible/replay diagnosis; nonfinite/clipped values are counted separately.
class Capture {
public:
    explicit Capture(size_t maxSamples) : limit_(maxSamples) { pcm_.reserve(maxSamples); }
    void append(const float* data, size_t n) {
        n = std::min(n, limit_ - pcm_.size());
        for (size_t i = 0; i < n; ++i) {
            float v = data[i];
            if (!std::isfinite(v)) { ++nonfinite_; v = 0; }
            if (v < -1 || v >= 1) ++clipped_;
            const int q = std::max(-32768, std::min(32767, int(std::lround(std::max(-1.f, std::min(1.f, v)) * 32768.f))));
            pcm_.push_back(static_cast<int16_t>(q));
        }
    }
    size_t size() const { return pcm_.size(); }
    size_t nonfinite() const { return nonfinite_; }
    size_t clipped() const { return clipped_; }
    void save(const std::string& path) const {
        // Refuse overwrites; use a fresh output name for each diagnostic run.
        std::ifstream existing(path, std::ios::binary);
        if (existing.good()) throw std::runtime_error("refusing to overwrite WAV: " + path);
        std::ofstream out(path, std::ios::binary);
        if (!out) throw std::runtime_error("cannot create WAV: " + path);
        const uint32_t bytes = static_cast<uint32_t>(pcm_.size() * 2);
        out.write("RIFF", 4); put32(out, 36 + bytes); out.write("WAVEfmt ", 8);
        put32(out, 16); put16(out, 1); put16(out, 1); put32(out, 16000); put32(out, 32000);
        put16(out, 2); put16(out, 16); out.write("data", 4); put32(out, bytes);
        for (int16_t v : pcm_) put16(out, static_cast<uint16_t>(v));
        out.flush();
        if (!out) throw std::runtime_error("failed writing WAV: " + path);
    }
private:
    size_t limit_, nonfinite_ = 0, clipped_ = 0;
    std::vector<int16_t> pcm_;
};
} // namespace wav

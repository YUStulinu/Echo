// Decoding MP3 (minimp3) and WAV (PCM 16-bit or 32-bit float) to mono floats.
#define MINIMP3_IMPLEMENTATION
#define MINIMP3_FLOAT_OUTPUT
#include "minimp3/minimp3.h"
#include "minimp3/minimp3_ex.h"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "decode.hpp"

namespace echo {

namespace {

bool ends_with(const std::string& s, const char* suf) {
    const size_t n = std::strlen(suf);
    if (s.size() < n) return false;
    for (size_t i = 0; i < n; i++)
        if (std::tolower(static_cast<unsigned char>(s[s.size() - n + i])) != suf[i]) return false;
    return true;
}

bool read_file(const std::string& path, std::vector<unsigned char>& out) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::fseek(f, 0, SEEK_END);
    const long n = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    out.resize(n > 0 ? static_cast<size_t>(n) : 0);
    const bool ok = n > 0 && std::fread(out.data(), 1, out.size(), f) == out.size();
    std::fclose(f);
    return ok;
}

uint32_t u32(const unsigned char* p) { return p[0] | p[1] << 8 | p[2] << 16 | static_cast<uint32_t>(p[3]) << 24; }
uint16_t u16(const unsigned char* p) { return static_cast<uint16_t>(p[0] | p[1] << 8); }

}  // namespace

bool decode_mp3_memory(const unsigned char* data, size_t size, std::vector<float>& out, double& rate) {
    mp3dec_t dec;
    mp3dec_file_info_t info;
    std::memset(&info, 0, sizeof(info));
    if (mp3dec_load_buf(&dec, data, size, &info, nullptr, nullptr) != 0 || info.samples == 0 || info.channels <= 0) {
        std::free(info.buffer);
        return false;
    }
    const size_t frames = info.samples / static_cast<size_t>(info.channels);
    out.assign(frames, 0.0f);
    for (size_t i = 0; i < frames; i++) {
        float s = 0;
        for (int c = 0; c < info.channels; c++) s += info.buffer[i * static_cast<size_t>(info.channels) + static_cast<size_t>(c)];
        out[i] = s / static_cast<float>(info.channels);
    }
    rate = info.hz;
    std::free(info.buffer);
    return true;
}

bool decode_wav_memory(const unsigned char* d, size_t n, std::vector<float>& out, double& rate) {
    if (n < 12 || std::memcmp(d, "RIFF", 4) != 0 || std::memcmp(d + 8, "WAVE", 4) != 0) return false;
    int channels = 0, bits = 0, format = 0;
    size_t p = 12;
    while (p + 8 <= n) {
        const uint32_t len = u32(d + p + 4);
        const unsigned char* body = d + p + 8;
        if (p + 8 + len > n) break;
        if (std::memcmp(d + p, "fmt ", 4) == 0 && len >= 16) {
            format = u16(body);
            channels = u16(body + 2);
            rate = u32(body + 4);
            bits = u16(body + 14);
            if (format == 0xFFFE && len >= 26) format = u16(body + 24);  // WAVE_FORMAT_EXTENSIBLE
        } else if (std::memcmp(d + p, "data", 4) == 0 && channels > 0) {
            const int bytes = bits / 8;
            if (!((format == 1 && bits == 16) || (format == 3 && bits == 32))) return false;
            const size_t frames = len / static_cast<size_t>(bytes * channels);
            out.assign(frames, 0.0f);
            for (size_t i = 0; i < frames; i++) {
                float s = 0;
                for (int c = 0; c < channels; c++) {
                    const unsigned char* q = body + (i * static_cast<size_t>(channels) + static_cast<size_t>(c)) * static_cast<size_t>(bytes);
                    if (format == 1) {
                        s += static_cast<int16_t>(u16(q)) / 32768.0f;
                    } else {
                        float v;
                        std::memcpy(&v, q, 4);
                        s += v;
                    }
                }
                out[i] = s / static_cast<float>(channels);
            }
            return true;
        }
        p += 8 + len + (len & 1);
    }
    return false;
}

bool decode_file(const std::string& path, std::vector<float>& out, double& rate) {
    std::vector<unsigned char> data;
    if (!read_file(path, data)) return false;
    if (ends_with(path, ".wav")) return decode_wav_memory(data.data(), data.size(), out, rate);
    return decode_mp3_memory(data.data(), data.size(), out, rate);
}

bool decode_memory(const unsigned char* data, size_t size, std::vector<float>& out, double& rate) {
    if (size >= 12 && std::memcmp(data, "RIFF", 4) == 0) return decode_wav_memory(data, size, out, rate);
    return decode_mp3_memory(data, size, out, rate);
}

}  // namespace echo

#include "core/AudioFile.h"

#include <limits>
#include <stdexcept>
#include <vector>

#define DR_WAV_IMPLEMENTATION
#define DR_WAV_NO_STDIO_WARNINGS
#include "dr_wav.h"

namespace epe {
namespace {

bool openForRead(drwav &wav, const std::filesystem::path &path) {
#ifdef _WIN32
    return drwav_init_file_w(&wav, path.wstring().c_str(), nullptr) == DRWAV_TRUE;
#else
    return drwav_init_file(&wav, path.string().c_str(), nullptr) == DRWAV_TRUE;
#endif
}

std::string pathText(const std::filesystem::path &p) {
    auto u8 = p.u8string();
    return std::string(u8.begin(), u8.end());
}

} // namespace

WavInfo readWavInfo(const std::filesystem::path &path) {
    drwav wav;
    if (!openForRead(wav, path)) throw std::runtime_error("cannot open WAV file: " + pathText(path));
    WavInfo info;
    info.sampleRate = wav.sampleRate;
    info.channels = wav.channels;
    info.bitsPerSample = wav.bitsPerSample;
    info.isFloat = wav.translatedFormatTag == DR_WAVE_FORMAT_IEEE_FLOAT;
    info.frames = wav.totalPCMFrameCount;
    drwav_uninit(&wav);
    return info;
}

AudioBuffer readWav(const std::filesystem::path &path) {
    drwav wav;
    if (!openForRead(wav, path)) throw std::runtime_error("cannot open WAV file: " + pathText(path));
    const unsigned ch = wav.channels;
    const auto frames = static_cast<std::size_t>(wav.totalPCMFrameCount);
    if (ch == 0 || frames == 0) {
        drwav_uninit(&wav);
        throw std::runtime_error("empty WAV file: " + pathText(path));
    }
    const bool isFloat = wav.translatedFormatTag == DR_WAVE_FORMAT_IEEE_FLOAT;
    if (isFloat && wav.bitsPerSample == 64) {
        drwav_uninit(&wav);
        throw std::runtime_error("64-bit float WAV is not supported yet: " + pathText(path));
    }
    AudioBuffer out(ch, frames, double(wav.sampleRate));
    const std::size_t block = 65536;
    std::vector<float> f(isFloat ? block * ch : 0);
    std::vector<drwav_int32> s(isFloat ? 0 : block * ch);
    std::size_t pos = 0;
    while (pos < frames) {
        const std::size_t want = std::min(block, frames - pos);
        std::size_t got = isFloat ? drwav_read_pcm_frames_f32(&wav, want, f.data())
                                  : drwav_read_pcm_frames_s32(&wav, want, s.data());
        if (got == 0) break;
        for (std::size_t i = 0; i < got; ++i)
            for (unsigned c = 0; c < ch; ++c)
                out.channels[c][pos + i] = isFloat ? double(f[i * ch + c])
                                                   : double(s[i * ch + c]) / 2147483648.0;  // exact
        pos += got;
    }
    drwav_uninit(&wav);
    if (pos < frames) out.resizeFrames(pos);
    return out;
}

void writeWavFloat32(const std::filesystem::path &path, const AudioBuffer &buffer) {
    const auto ch = static_cast<unsigned>(buffer.numChannels());
    const std::size_t frames = buffer.numFrames();
    if (ch == 0) throw std::runtime_error("nothing to write: " + pathText(path));
    if (!path.parent_path().empty()) std::filesystem::create_directories(path.parent_path());

    drwav_data_format fmt{};
    const unsigned long long bytes = 4ull * ch * frames;
    fmt.container = bytes > 0xFFFFFF00ull ? drwav_container_rf64 : drwav_container_riff;
    fmt.format = DR_WAVE_FORMAT_IEEE_FLOAT;
    fmt.channels = ch;
    fmt.sampleRate = static_cast<drwav_uint32>(buffer.sampleRate + 0.5);
    fmt.bitsPerSample = 32;
    drwav wav;
#ifdef _WIN32
    const bool ok = drwav_init_file_write_w(&wav, path.wstring().c_str(), &fmt, nullptr) == DRWAV_TRUE;
#else
    const bool ok = drwav_init_file_write(&wav, path.string().c_str(), &fmt, nullptr) == DRWAV_TRUE;
#endif
    if (!ok) throw std::runtime_error("cannot write WAV file: " + pathText(path));
    const std::size_t block = 65536;
    std::vector<float> f(block * ch);
    std::size_t pos = 0;
    while (pos < frames) {
        const std::size_t n = std::min(block, frames - pos);
        for (std::size_t i = 0; i < n; ++i)
            for (unsigned c = 0; c < ch; ++c)
                f[i * ch + c] = static_cast<float>(buffer.channels[c][pos + i]);
        if (drwav_write_pcm_frames(&wav, n, f.data()) != n) {
            drwav_uninit(&wav);
            throw std::runtime_error("write failed: " + pathText(path));
        }
        pos += n;
    }
    drwav_uninit(&wav);
}

} // namespace epe

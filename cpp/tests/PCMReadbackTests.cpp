#include "../AudioResourceLoader.h"
#include "../SincResampler.h"
#include "../PCMReadbackStore.h"
#include "../vendor/elementary/runtime/elem/AudioBufferResource.h"
#define MINIAUDIO_IMPLEMENTATION
#define MA_NO_DEVICE_IO
#include "../miniaudio.h"

#include <cassert>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <filesystem>
#include <iostream>
#include <limits>
#include <string>

static void littleEndian(std::ostream& out, uint32_t value, unsigned bytes) {
    for (unsigned byte = 0; byte < bytes; ++byte)
        out.put(static_cast<char>((value >> (8 * byte)) & 0xff));
}

static void writeWav(const std::string& path, uint16_t channels, uint32_t rate,
                     uint32_t frames, bool tone = false) {
    std::ofstream out(path, std::ios::binary);
    const uint32_t bytes = frames * channels * sizeof(int16_t);
    out.write("RIFF", 4); littleEndian(out, 36 + bytes, 4); out.write("WAVEfmt ", 8);
    littleEndian(out, 16, 4); littleEndian(out, 1, 2); littleEndian(out, channels, 2);
    littleEndian(out, rate, 4); littleEndian(out, rate * channels * 2, 4);
    littleEndian(out, channels * 2, 2); littleEndian(out, 16, 2);
    out.write("data", 4); littleEndian(out, bytes, 4);
    if (tone) {
        for (uint32_t frame = 0; frame < frames; ++frame) {
            for (uint16_t channel = 0; channel < channels; ++channel) {
                const double frequency = channel == 0 ? 440.0 : 880.0;
                const double amplitude = channel == 0 ? 0.4 : 0.2;
                auto sample = static_cast<int16_t>(32767 * amplitude * std::sin(
                    2 * 3.141592653589793 * frequency * frame / rate));
                littleEndian(out, static_cast<uint16_t>(sample), 2);
            }
        }
    } else if (bytes > 0) {
        // Sparse silence fixtures exercise admission using real WAV metadata.
        out.seekp(44 + bytes - 1);
        out.put(0);
    }
    assert(out.good());
}

template <typename Action>
static void rejects(Action&& action) {
    bool rejected = false;
    try { action(); } catch (const std::exception&) { rejected = true; }
    assert(rejected);
}

static void verifyDecode(const std::string& path, uint32_t channels, uint32_t rate,
                         uint64_t minFrames, uint64_t maxFrames) {
    auto loaded = elementary::AudioResourceLoader::loadFile("fixture", path, true);
    assert(loaded.success && loaded.error.empty());
    assert(loaded.info.key == "fixture");
    assert(loaded.info.channels == channels && loaded.info.sampleRate == rate);
    const auto frames = loaded.info.sampleCount;
    assert(frames >= minFrames && frames <= maxFrames);
    assert(std::abs(loaded.info.durationMs - 1000.0 * frames / rate) < 0.001);
    const auto planar = loaded.data;
    elementary::PCMReadbackStore store;
    store.put("fixture", std::move(loaded));
    const auto pcm = store.read("fixture", 0, double(frames));
    assert(pcm.size() == frames * channels);
    for (uint64_t frame = 0; frame < frames; ++frame)
        for (uint32_t channel = 0; channel < channels; ++channel)
            assert(pcm[frame * channels + channel] == planar[channel * frames + frame]);

    // Ignore MP3 delay/padding and inspect the stable middle of each channel.
    const auto begin = rate / 20;
    const auto end = rate / 5;
    for (uint32_t channel = 0; channel < channels; ++channel) {
        unsigned crossings = 0;
        for (uint32_t frame = begin + 1; frame < end; ++frame)
            if (pcm[(frame - 1) * channels + channel] <= 0 && pcm[frame * channels + channel] > 0)
                ++crossings;
        const double frequency = double(crossings) * rate / (end - begin);
        assert(std::abs(frequency - (channel == 0 ? 440.0 : 880.0)) < 15);
    }
    const auto chunk = store.read("fixture", 500, 200);
    for (std::size_t i = 0; i < chunk.size(); ++i) assert(chunk[i] == pcm[500 * channels + i]);
    assert(store.erase("fixture"));
    assert(!store.erase("fixture"));
    rejects([&] { store.read("fixture", 0, 1); });
    std::cout << "PASS decode/channel order/pitch/chunks/unload: " << path << '\n';
}

static void verifyCoprimeRates() {
    // A full 48,000-row filter would incorrectly exhaust the 128 MiB budget.
    assert(elementary::playbackFitsBudget(5000000, 2, 191999, 48000));
    assert(!elementary::playbackFitsBudget(7500000, 2, 191999, 48000));
    constexpr double tau = 6.283185307179586;
    for (uint32_t target : {44100u, 48000u}) {
        for (uint32_t source : {32003u, 48001u, 191999u}) {
            // Exercise a full phase cycle including the final interpolation interval.
            std::vector<float> input(source);
            for (size_t i = 0; i < input.size(); ++i)
                input[i] = 0.5 * std::sin(tau * 10000 * i / source);
            auto output = elementary::resampleChannel(input.data(), input.size(), source, target);
            assert(output.size() == target);
            for (size_t i = 128; i < output.size() - 128; ++i)
                assert(std::abs(output[i] - 0.5 * std::sin(tau * 10000 * i / target)) < 0.0001);
        }
    }
    std::vector<float> high(48001);
    for (size_t i = 0; i < high.size(); ++i)
        high[i] = 0.5 * std::sin(tau * 23500 * i / 48001);
    const auto filtered = elementary::resampleChannel(high.data(), high.size(), 48001, 44100);
    for (size_t i = 128; i < filtered.size() - 128; ++i)
        assert(std::abs(filtered[i]) < 0.0001);
    std::cout << "PASS bounded phase table, pitch, gain and alias rejection\n";
}

static void verifyRanges() {
    elementary::PCMReadbackStore store;
    elementary::AudioLoadResult resource{};
    resource.success = true;
    resource.info.channels = 1;
    resource.info.sampleCount = 20000;
    resource.data.resize(20000, 0.25f);
    store.put("range", std::move(resource));
    assert(store.read("range", 0, 16384).size() == 16384);
    assert(store.read("range", 19999, 1)[0] == 0.25f);
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double infinity = std::numeric_limits<double>::infinity();
    for (const auto bounds : {std::pair<double, double>{-1, 1}, {0, -1}, {0, 0},
                              {0.5, 1}, {0, 1.5}, {0, 16385}, {0, nan}, {nan, 1},
                              {0, infinity}, {infinity, 1}, {20000, 1}, {19999, 2}})
        rejects([&] { store.read("range", bounds.first, bounds.second); });
    rejects([&] { store.read("missing", 0, 1); });
    std::cout << "PASS integer/finite/chunk/offset bounds and missing keys\n";
}

int main(int argc, char** argv) {
    assert(argc == 3); // compressed fixture directory, temporary output directory
    const std::string fixtures = argv[1], temporary = argv[2];
    const auto mono = temporary + "/mono.wav";
    const auto stereo = temporary + "/stereo.wav";
    writeWav(mono, 1, 8000, 2000, true);
    writeWav(stereo, 2, 48000, 12000, true);
    verifyDecode(mono, 1, 8000, 2000, 2000);
    verifyDecode(stereo, 2, 48000, 12000, 12000);
    auto playback = elementary::AudioResourceLoader::loadFile(
        "playback", stereo, false, elementary::kEngineSampleRate);
    assert(playback.success && playback.info.sampleRate == 44100);
    assert(playback.info.sampleCount == 11025);
    for (int ch : {0, 1}) {
        const auto selected = elementary::AudioResourceLoader::loadFile("side", stereo, false, 44100, ch);
        assert(selected.success && selected.info.channels == 1 && selected.info.sampleCount == 11025);
        assert(std::equal(selected.data.begin(), selected.data.end(), playback.data.begin() + ch * 11025));
    }
    assert(!elementary::AudioResourceLoader::loadFile("missing", stereo, false, 44100, 2).success);
    assert(!elementary::AudioResourceLoader::loadFile("missing", mono, false, 44100, 1).success);
    assert(!elementary::AudioResourceLoader::loadFile("readback", stereo, true, 0, 0).success);
    auto resource = playback.makePlaybackResource();
    auto mix = resource->getChannelData(0);
    for (size_t i = 64; i < 11025 - 64; ++i) {
        const double phase = 2 * 3.141592653589793 * 440 * i / 44100;
        assert(std::abs(mix.data()[i] - (0.2 * std::sin(phase) + 0.1 * std::sin(2 * phase))) < 0.0001);
    }
    elementary::AudioLoadResult surround{};
    surround.info.channels = 4;
    surround.info.sampleCount = 2;
    surround.data = {0, 0, 0, 0, 1, 0, 0, -1};
    auto downmix = surround.makePlaybackResource();
    assert(downmix->getChannelData(0).data()[0] == 0.25f);
    assert(downmix->getChannelData(0).data()[1] == -0.25f);
    verifyDecode(fixtures + "/stereo-48k.mp3", 2, 48000, 12000, 15000);
    verifyDecode(fixtures + "/stereo-48k.flac", 2, 48000, 12000, 12000);
    verifyRanges();
    verifyCoprimeRates();

    assert(!elementary::playbackFitsBudget(UINT64_MAX, 2, 48000, 44100));
    assert(!elementary::playbackFitsBudget(8000, 1, 1, 44100));
    assert(!elementary::playbackFitsBudget(8000 * 300, 4, 8000, 44100));
    assert(elementary::playbackFitsBudget(8000 * 61, 2, 8000, 44100));
    assert(elementary::playbackFitsBudget(48000, 2, 48000, 48000));
    const auto limit = temporary + "/limit.wav";
    writeWav(limit, 1, 4000, 1000);
    assert(!elementary::AudioResourceLoader::loadFile("bad-rate", limit, false, 44100).success);
    writeWav(limit, 1, 8000, 8000 * 60);
    assert(elementary::AudioResourceLoader::loadFile("limit", limit, true).success);
    const auto tooLong = temporary + "/too-long.wav";
    writeWav(tooLong, 1, 8000, 8000 * 61);
    const auto rejected = elementary::AudioResourceLoader::loadFile("long", tooLong, true);
    assert(!rejected.success && rejected.data.empty());
    assert(elementary::AudioResourceLoader::loadFile("ordinary-vfs", tooLong).success);
    for (const auto limits : {std::pair<uint16_t, uint32_t>{3, 8000}, {1, 4000}, {1, 384000}}) {
        writeWav(limit, limits.first, limits.second, 1000);
        const auto result = elementary::AudioResourceLoader::loadFile("invalid", limit, true);
        assert(!result.success && result.data.empty());
    }
    // Exact decoded-memory boundary, independently of the duration limit.
    constexpr uint32_t maxStereoFrames = 32 * 1024 * 1024 / (2 * sizeof(float));
    writeWav(limit, 2, 192000, maxStereoFrames);
    {
        const auto exact = elementary::AudioResourceLoader::loadFile("exact", limit, true);
        assert(exact.success && exact.info.sampleCount == maxStereoFrames);
    }
    writeWav(limit, 2, 192000, maxStereoFrames + 1);
    assert(!elementary::AudioResourceLoader::loadFile("over", limit, true).success);
    // Under 60s, but above 32 MiB decoded float PCM.
    writeWav(limit, 2, 192000, 192000 * 23);
    const auto oversized = elementary::AudioResourceLoader::loadFile("large", limit, true);
    assert(!oversized.success && oversized.data.empty());
    assert(!elementary::AudioResourceLoader::loadFile("missing", temporary + "/missing.wav", true).success);
    const auto malformed = temporary + "/malformed.wav";
    { std::ofstream file(malformed); file << "not an audio file"; }
    assert(!elementary::AudioResourceLoader::loadFile("bad", malformed, true).success);

    // The header declares 1000 stereo frames, but the payload is incomplete.
    // Cover both zero decoded frames and nonempty, silently shortened imports.
    const auto truncated = temporary + "/truncated.wav";
    for (uint32_t payloadBytes : {0u, 1u, 4u, 1600u}) {
        writeWav(truncated, 2, 48000, 1000);
        std::filesystem::resize_file(truncated, 44 + payloadBytes);
        const auto result = elementary::AudioResourceLoader::loadFile("truncated", truncated, true);
        assert(!result.success && result.data.empty() && !result.error.empty());
        // Ordinary playback loading keeps its existing short-read behavior.
        const auto ordinary = elementary::AudioResourceLoader::loadFile("ordinary", truncated);
        assert(ordinary.success && ordinary.info.sampleCount == payloadBytes / 4);
    }
    std::cout << "PASS header-only/partial-frame/nonempty truncated readback rejection\n";
    std::cout << "PASS admission limits, missing/malformed files and unchanged ordinary VFS loads\n";
}

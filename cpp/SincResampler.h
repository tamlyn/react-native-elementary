#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <vector>

namespace elementary {

inline uint64_t convertedFrames(uint64_t frames, uint32_t from, uint32_t to) {
    return (frames * to + from - 1) / from;
}

inline size_t sincHalfWidth(uint32_t from, uint32_t to) {
    return static_cast<size_t>(std::ceil(32.0 / (0.95 * std::min(1.0, double(to) / from))));
}

// Keep exact phases for common ratios and short clips. For large coprime
// ratios, store uniformly spaced rows including the endpoint at delay 1.
constexpr uint64_t kPhaseIntervals = 1024;
inline uint64_t sincPhaseRows(uint64_t outputFrames, uint64_t up) {
    return std::min({outputFrames, up, kPhaseIntervals + 1});
}

// Check before decoding. Account for both source layouts, converted channels,
// one channel of scratch, and the phase table (including its temporary row).
inline bool playbackFitsBudget(uint64_t frames, uint32_t channels, uint32_t from, uint32_t to) {
    constexpr uint64_t budget = 128 * 1024 * 1024 / sizeof(float);
    if (!channels || !frames || from < 8000 || from > 192000 ||
        (to != 44100 && to != 48000) || frames > budget / channels) return false;
    const auto output = convertedFrames(frames, from, to);
    if (output > budget / channels) return false;
    if (from == to) return frames * channels * 2 <= budget;
    const auto phases = sincPhaseRows(output, to / std::gcd(from, to));
    const auto filter = (phases + 2) * 2 * sincHalfWidth(from, to);
    return 2 * frames * channels + output * channels + output + filter <= budget;
}

/// Converts one channel of decoded audio from `fromRate` to `toRate`.
///
/// `el.sample` reads one source frame per output frame, so a sample has to be
/// at the engine's rate to play at its recorded pitch and speed. This runs once
/// per file at load time, off the audio thread: a Kaiser-windowed sinc, with the
/// cutoff lowered when downsampling so nothing aliases. Linear interpolation
/// would dull 48 kHz material by more than 1 dB at 10 kHz.
inline std::vector<float> resampleChannel(const float* input, std::size_t frames, uint32_t fromRate, uint32_t toRate)
{
    if (fromRate == toRate || frames == 0 || fromRate == 0 || toRate == 0)
        return std::vector<float>(input, input + frames);

    const uint64_t divisor = std::gcd(fromRate, toRate);
    const uint64_t up = toRate / divisor;
    const uint64_t down = fromRate / divisor;

    constexpr double kPi = 3.14159265358979323846;
    constexpr double kBeta = 9.0;
    const double cutoff = 0.95 * std::min(1.0, static_cast<double>(up) / static_cast<double>(down));
    const int64_t half = static_cast<int64_t>(sincHalfWidth(fromRate, toRate));
    const std::size_t taps = static_cast<std::size_t>(2 * half);

    const auto bessel = [](double x) {
        double sum = 1.0, term = 1.0;
        for (int k = 1; k < 40; ++k) {
            term *= (x / (2.0 * k)) * (x / (2.0 * k));
            sum += term;
        }
        return sum;
    };

    // One FIR per output phase, each normalised to unity gain at DC.
    const std::size_t outputFrames = static_cast<std::size_t>(convertedFrames(frames, fromRate, toRate));
    const auto phases = static_cast<std::size_t>(sincPhaseRows(outputFrames, up));
    const bool interpolate = phases > kPhaseIntervals;
    std::vector<float> table(phases * taps);
    for (std::size_t index = 0; index < phases; ++index) {
        const uint64_t phase = (static_cast<uint64_t>(index) * down) % up;
        const double fraction = interpolate ? static_cast<double>(index) / kPhaseIntervals
                                            : static_cast<double>(phase) / up;
        std::vector<double> row(taps);
        double sum = 0.0;
        for (std::size_t tap = 0; tap < taps; ++tap) {
            const double t = static_cast<double>(static_cast<int64_t>(tap) - half + 1) - fraction;
            const double x = kPi * cutoff * t;
            const double edge = t / static_cast<double>(half);
            const double window = std::abs(edge) >= 1.0 ? 0.0 : bessel(kBeta * std::sqrt(1.0 - edge * edge));
            row[tap] = (std::abs(x) < 1e-9 ? 1.0 : std::sin(x) / x) * window;
            sum += row[tap];
        }
        for (std::size_t tap = 0; tap < taps; ++tap)
            table[index * taps + tap] = static_cast<float>(row[tap] / sum);
    }

    std::vector<float> output(outputFrames);
    for (std::size_t frame = 0; frame < outputFrames; ++frame) {
        const uint64_t position = frame * down;
        const int64_t first = static_cast<int64_t>(position / up) - half + 1;
        const std::size_t begin = first < 0 ? static_cast<std::size_t>(-first) : 0;
        const int64_t available = static_cast<int64_t>(frames) - first;
        const std::size_t end = available <= 0 ? 0 : std::min<std::size_t>(taps, static_cast<std::size_t>(available));
        float sum = 0.0f;
        if (interpolate) {
            const uint64_t scaled = (position % up) * kPhaseIntervals;
            const auto* row = table.data() + (scaled / up) * taps;
            const float blend = static_cast<float>(scaled % up) / up;
            for (std::size_t tap = begin; tap < end; ++tap) {
                const float weight = row[tap] + (row[taps + tap] - row[tap]) * blend;
                sum += weight * input[first + static_cast<int64_t>(tap)];
            }
        } else {
            const auto* row = table.data() + (frame % up) * taps;
            for (std::size_t tap = begin; tap < end; ++tap)
                sum += row[tap] * input[first + static_cast<int64_t>(tap)];
        }
        output[frame] = sum;
    }
    return output;
}

} // namespace elementary

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include "vendor/elementary/runtime/elem/Runtime.h"

namespace elementary {
// Fuse sum(gain * sin(phase + omega * elapsed)) without changing the elapsed
// signal or synthesizing a fixed sample. Parameters are unkeyed in the graph:
// a new tuning creates a new node, never a write to a running oscillator bank.
struct SineBank final : elem::GraphNode<float> {
    using GraphNode::GraphNode;

    int setProperty(const std::string& key, const elem::js::Value& value) override {
        if (key != "partials") return GraphNode::setProperty(key, value);
        if (!value.isArray()) return elem::ReturnCode::InvalidPropertyType();
        const auto& data = value.getArray();
        if (data.empty() || data.size() % 3 || data.size() / 3 > partials.size())
            return elem::ReturnCode::InvalidPropertyValue();
        for (const auto& n : data) {
            if (!n.isNumber() || !std::isfinite(double(n)) || std::abs(double(n)) > 48000)
                return elem::ReturnCode::InvalidPropertyValue();
        }
        if (ready.load()) return elem::ReturnCode::InvalidPropertyValue();
        // Validate the entire bank before writing any partials so a rejected
        // update can be retried. Signed frequencies reverse phase progression.
        const double nyquist = 0.5 * getSampleRate();
        for (size_t i = 0; i < data.size(); i += 3) {
            if (std::abs(double(data[i])) >= nyquist)
                return elem::ReturnCode::InvalidPropertyValue();
        }
        for (size_t i = 0; i < data.size(); i += 3) {
            const double hz = data[i];
            partials[count++] = {float(6.283185307179586 * hz), float(double(data[i+1])), float(double(data[i+2]))};
        }
        ready.store(true);
        return GraphNode::setProperty(key, value);
    }

    // Fold the phase to [-pi/2, pi/2] in
    // double precision before evaluating sin through x^13. The next Taylor
    // term is below 7e-10 here; the inner loop can vectorize without fast-math.
    static float sine(float angle) {
        constexpr double tau = 6.283185307179586;
        const double turns = double(angle) * (1.0 / tau) - 0.25;
        const double x = tau * (0.25 - std::abs(turns - std::nearbyint(turns)));
        const double z = x * x;
        double p = 1.0 / 6227020800;
        p = p * z - 1.0 / 39916800;
        p = p * z + 1.0 / 362880;
        p = p * z - 1.0 / 5040;
        p = p * z + 1.0 / 120;
        p = p * z - 1.0 / 6;
        return float(x * (1.0 + z * p));
    }

    void process(const elem::BlockContext<float>& ctx) override {
        auto* out = ctx.outputData[0];
        std::fill_n(out, ctx.numSamples, 0.0f);
        if (ctx.numInputChannels != 1 || !ready.load() || !ctx.numSamples) return;
        const auto* time = ctx.inputData[0];
        // Elapsed time can plateau. Check the entire block:
        // a pad can retrigger at any sample, even in the middle of a buffer.
        const auto frames = std::all_of(time + 1, time + ctx.numSamples,
            [first = time[0]](float t) { return t == first; }) ? size_t(1) : ctx.numSamples;
        for (size_t j = 0; j < count; ++j) {
            const auto partial = partials[j];
            for (size_t i = 0; i < frames; ++i) {
                // Keep the same float rounding boundaries as el.mul then el.add.
                #pragma clang fp contract(off)
                const float angle = partial.phase + partial.omega * time[i];
                out[i] += partial.gain * sine(angle);
            }
        }
        if (frames == 1) std::fill_n(out + 1, ctx.numSamples - 1, out[0]);
    }

private:
    struct Partial { float omega, gain, phase; };
    std::array<Partial, 64> partials{};
    size_t count = 0;
    std::atomic<bool> ready{false};
};

inline void registerSineBank(elem::Runtime<float>& runtime) {
    runtime.registerNodeType("mc.sineBank", [](elem::NodeId id, double sr, int blockSize) {
        return std::make_shared<SineBank>(id, sr, blockSize);
    });
}
} // namespace elementary

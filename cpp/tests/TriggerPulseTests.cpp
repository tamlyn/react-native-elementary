#define ELEM_DBG(x) ((void)0)
#include <algorithm>
#include <cassert>
#include <cmath>
#include <iostream>
#include <vector>
#include <elem/Runtime.h>
#include <elem/AudioBufferResource.h>

namespace {
using Runtime = elem::Runtime<float>;

void apply(Runtime& runtime, const char* instructions) {
    const auto batch = elem::js::parseJSON(instructions);
    assert(runtime.applyInstructions(batch.getArray()) == elem::ReturnCode::Ok());
}

std::vector<float> process(Runtime& runtime, size_t frames) {
    std::vector<float> samples(frames);
    auto* out = samples.data();
    runtime.process(nullptr, 0, &out, 1, frames, nullptr);
    return samples;
}

void verifyGate() {
    Runtime runtime(44100, 64);
    apply(runtime, R"([[0,1,"root"],[3,1,"channel",0],[3,1,"fadeInMs",0],
        [0,2,"const"],[3,2,"value",0],[2,1,2,0],[4,[1]],[5]])");
    process(runtime, 64);
    // A stale cancellation cannot suppress the latest press. A release before
    // the first callback must not erase its edge, even with one-frame calls.
    apply(runtime, R"([[3,2,"rnTriggerPulse",1],[3,2,"rnTriggerPulse",2],
        [3,2,"rnTriggerPulse",-1],[3,2,"value",0]])");
    assert(process(runtime, 1)[0] == 0);
    assert(process(runtime, 1)[0] == 1);
    assert(process(runtime, 1)[0] == 0);
    apply(runtime, R"([[3,2,"rnTriggerPulse",3]])");
    assert(process(runtime, 1)[0] == 0);
    apply(runtime, R"([[3,2,"rnTriggerPulse",-3]])");
    assert(process(runtime, 64) == std::vector<float>(64, 0));
    apply(runtime, R"([[3,2,"rnTriggerPulse",4],[3,2,"rnTriggerPulse",5]])");
    auto expected = std::vector<float>(64, 0);
    expected[1] = 1;
    assert(process(runtime, 64) == expected);
    assert(process(runtime, 64) == std::vector<float>(64, 0));
    apply(runtime, R"([[3,2,"value",0.25],[3,2,"value",0.75]])");
    assert(process(runtime, 64) == std::vector<float>(64, 0.75f));
}

void verifyCachedSample(size_t blockSize) {
    Runtime runtime(48000, blockSize);
    std::vector<float> tone(128, 0.5f);
    assert(runtime.addSharedResource("tone", std::make_unique<elem::AudioBufferResource>(tone.data(), tone.size())));
    apply(runtime, R"([[0,1,"root"],[3,1,"channel",0],[3,1,"fadeInMs",0],[3,1,"fadeOutMs",0],
        [0,2,"const"],[3,2,"value",0],[0,3,"sample"],[3,3,"path","tone"],[3,3,"mode","trigger"],
        [2,3,2,0],[2,1,3,0],[0,4,"root"],[3,4,"channel",0],[3,4,"fadeInMs",0],[3,4,"fadeOutMs",0],
        [0,5,"const"],[3,5,"value",0],[2,4,5,0],[4,[1]],[5]])");
    process(runtime, blockSize);
    auto peak = [&] {
        float result = 0;
        for (size_t i = 0; i < 4096; i += blockSize)
            for (auto sample : process(runtime, blockSize)) result = std::max(result, std::abs(sample));
        return result;
    };
    // Leave A high. Neither switching to B nor coalesced JS writes reset A's edge detector.
    apply(runtime, R"([[3,2,"value",1]])");
    const auto first = peak();
    assert(first > 0.01f);
    apply(runtime, "[[4,[4]],[5]]");
    peak();
    apply(runtime, "[[4,[1]],[5]]");
    assert(peak() == 0);
    apply(runtime, R"([[3,2,"value",0],[3,2,"value",1]])");
    assert(peak() == 0);
    apply(runtime, R"([[3,2,"value",0],[3,2,"rnTriggerPulse",4]])");
    assert(peak() == first);
    assert(peak() == 0);
    // The two alternating sample readers retain independent gain ramps.
    apply(runtime, R"([[3,2,"rnTriggerPulse",5]])");
    assert(peak() > 0.01f);
    apply(runtime, "[[4,[4]],[5]]");
    peak();
    apply(runtime, R"([[3,2,"rnTriggerPulse",6],[3,2,"rnTriggerPulse",-6],[4,[1]],[5]])");
    assert(peak() == 0);
    apply(runtime, "[[4,[4]],[5]]");
    peak();
    apply(runtime, R"([[3,2,"rnTriggerPulse",7]])");
    assert(peak() == 0);
    apply(runtime, "[[4,[1]],[5]]");
    assert(peak() > 0.01f);
}
} // namespace

int main() {
    verifyGate();
    for (auto size : {32, 256, 4096}) verifyCachedSample(size);
    std::cout << "PASS cached sample retrigger, cancellation and ordinary values\n";
}

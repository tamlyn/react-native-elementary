#include "../SineBank.h"
#include <cassert>

int main() {
    elem::Runtime<float> runtime(44100, 4);
    elementary::registerSineBank(runtime);
    auto instructions = elem::js::parseJSON(R"([[0,1,"mc.sineBank"],[3,1,"partials",[440,0.5,0]]])");
    assert(runtime.applyInstructions(instructions.getArray()) == elem::ReturnCode::Ok());

    elementary::SineBank node(1, 44100, 4);
    elem::js::Array partials{440.0, 0.5, 0.0, 880.0, 0.25, 0.5};
    node.setProperty("partials", partials);
    float time[]{0, 0, 0.001f, 0.002f};
    const float* input = time;
    float samples[4]{};
    float* output = samples;
    elem::BlockEvents in{}, out{};
    elem::BlockContext<float> block{&input, 1, &output, 1, 4, nullptr, true, in, out};
    for (int pass = 0; pass < 2; ++pass) {
        node.process(block);
        for (int i = 0; i < 4; ++i) {
            const double phase = 6.283185307179586 * 440 * time[i];
            const double expected = 0.5 * std::sin(phase) + 0.25 * std::sin(2 * phase + 0.5);
            assert(std::abs(samples[i] - expected) < 1e-6);
        }
        std::fill_n(time, 4, 0.001f);
    }
}

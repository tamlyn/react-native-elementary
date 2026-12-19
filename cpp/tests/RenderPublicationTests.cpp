#define ELEM_DBG(x) ((void)0)
#include <atomic>
#include <cassert>
#include <cstdint>
#include <thread>
#include <elem/Runtime.h>

struct Probe : elem::GraphNode<float> {
    using GraphNode::GraphNode;
    void process(const elem::BlockContext<float>& ctx) override {
        std::fill_n(ctx.outputData[0], ctx.numSamples, 0.25f);
    }
    void processEvents(std::function<void(std::string const&, elem::js::Value)>& emit) override {
        emit("probe", 1.0);
    }
};

int main() {
    elem::Runtime<float> runtime(44100, 64);
    runtime.registerNodeType("probe", [](elem::NodeId id, double rate, int size) {
        return std::make_shared<Probe>(id, rate, size);
    });
    const auto init = elem::js::parseJSON(R"([[0,1,"root"],[3,1,"channel",0],[0,2,"probe"],[2,1,2,0],[4,[1]],[5]])");
    const auto update = elem::js::parseJSON("[[4,[1]],[5]]");
    assert(runtime.applyInstructions(init.getArray()) == elem::ReturnCode::Ok());
    unsigned events = 0;
    auto poll = [&] {
        runtime.processQueuedEvents([&](const std::string& type, elem::js::Value) {
            if (type == "probe") ++events;
        });
    };
    poll();
    assert(events == 0);
    std::atomic<bool> done{false};
    std::atomic<unsigned> blocks{0};
    std::thread render([&] {
        float samples[64]{};
        float* out = samples;
        while (!done.load()) {
            runtime.process(nullptr, 0, &out, 1, 64, nullptr);
            if (blocks.load() > 32) assert(samples[0] > 0);
            ++blocks;
        }
    });
    while (blocks.load() < 64) std::this_thread::yield();
    for (int i = 0; i < 5000; ++i) {
        assert(runtime.applyInstructions(update.getArray()) == elem::ReturnCode::Ok());
        poll();
    }
    done.store(true);
    render.join();
    assert(events == 5000 && blocks.load() > 64);
}

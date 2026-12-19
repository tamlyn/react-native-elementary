#include "../PlaybackRecovery.h"
#include "../FixedBlockRenderer.h"
#include "../QueuedEventPoller.h"
#include "../RealtimeSlot.h"

#include <atomic>
#include <chrono>
#include <cassert>
#include <memory>
#include <thread>

static void testFixedBlocks() {
    FixedBlockRenderer renderer;
    renderer.configure(2, 470);
    std::size_t generated = 0;
    std::size_t consumed = 0;
    auto process = [&](float** output, std::size_t channels, std::size_t frames) {
        assert(channels == 2 && frames == 470);
        for (std::size_t c = 0; c < channels; ++c)
            for (std::size_t f = 0; f < frames; ++f)
                output[c][f] = float(generated + f + c * 100000);
        generated += frames;
    };
    // Short, oversized, background-sized and zero callbacks keep sample order.
    for (std::size_t frames : {512, 42, 0, 4096, 1, 8192, 470}) {
        std::vector<float> left(frames + 2, -1), right(frames + 2, -1);
        float* output[] = {left.data() + 1, right.data() + 1};
        renderer.render(output, 2, frames, process);
        assert(left.front() == -1 && left.back() == -1);
        assert(right.front() == -1 && right.back() == -1);
        for (std::size_t f = 0; f < frames; ++f) {
            assert(left[f + 1] == float(consumed + f));
            assert(right[f + 1] == float(consumed + f + 100000));
        }
        consumed += frames;
    }
    // A missing host channel does not shrink the runtime's DSP channel count.
    float mono[8]{};
    float* output[] = {mono};
    renderer.render(output, 1, 8, process);
    assert(mono[0] == float(consumed));
    renderer.configure(1, 4); // Route reset must discard old carry.
    renderer.render(output, 1, 8, [](float** data, std::size_t channels, std::size_t frames) {
        assert(channels == 1 && frames == 4);
        std::fill_n(data[0], frames, 7.f);
    });
    for (float sample : mono) assert(sample == 7.f);
    renderer.configure(0, 0);
    renderer.render(output, 1, 8, process);
    for (float sample : mono) assert(sample == 7.f);
}

struct FakeRuntime {
    std::mutex& mutex;
    int polls = 0;
    template <typename Callback>
    void processQueuedEvents(Callback&& callback) {
        ++polls;
        callback("meter", elem::js::Value(12.0));
    }
};

static void testQueuedEvents() {
    std::mutex mutex;
    auto runtime = std::make_shared<FakeRuntime>(FakeRuntime{mutex});
    int delivered = 0;
    auto deliver = [&](std::string const& type, elem::js::Value const& value) {
        // A listener may synchronously re-enter runtime code.
        assert(mutex.try_lock());
        mutex.unlock();
        assert(type == "meter" && value.isNumber());
        ++delivered;
    };
    auto getRuntime = [&] { return runtime; };
    pollRuntimeEvents(mutex, getRuntime, deliver);
    assert(runtime->polls == 1 && delivered == 1);
    mutex.lock();
    std::thread contended([&] { pollRuntimeEvents(mutex, getRuntime, deliver); });
    contended.join();
    mutex.unlock();
    assert(runtime->polls == 1 && delivered == 1);
    runtime.reset();
    pollRuntimeEvents(mutex, getRuntime, deliver);
    assert(delivered == 1);
}

static void testPlaybackRecovery() {
    PlaybackRecovery recovery;
    auto first = recovery.beginRouteChange();
    recovery.beginInterruption();
    assert(!recovery.endInterruption(true));
    assert(recovery.settle(first));

    recovery.beginInterruption();
    auto stale = recovery.beginRouteChange();
    auto latest = recovery.beginRouteChange();
    assert(!recovery.settle(stale));
    assert(!recovery.settle(latest));
    assert(recovery.endInterruption(true));
    assert(!recovery.endInterruption(true));

    recovery.beginInterruption();
    assert(!recovery.endInterruption(false));
    assert(!recovery.settle(recovery.beginRouteChange()));
    recovery.didSetActive(true);
    auto pending = recovery.beginRouteChange();
    recovery.didSetActive(false);
    assert(!recovery.settle(pending));
}

struct SlotRuntime {
    std::atomic<bool> alive{true};
    long renders = 0;
};

static void testRealtimeSlot() {
    RealtimeSlot<SlotRuntime> slot;
    // Nothing published: the render callback does nothing and never blocks.
    assert(!slot.withCurrent([](SlotRuntime&) { assert(false); }));

    auto current = std::make_unique<SlotRuntime>();
    slot.publish(current.get());
    std::atomic<bool> stop{false};
    std::atomic<long> renders{0};
    std::thread audio([&] {
        while (!stop.load()) {
            slot.withCurrent([&](SlotRuntime& runtime) {
                // A retired runtime is never rendered, even mid-replacement.
                assert(runtime.alive.load());
                ++runtime.renders;
                renders.fetch_add(1);
                assert(runtime.alive.load());
            });
        }
    });
    // Control thread: route changes replace the runtime while audio runs.
    for (int i = 0; i < 2000 || renders.load() < 1000; ++i) {
        slot.retire();
        current->alive.store(false);
        current = std::make_unique<SlotRuntime>();
        slot.publish(current.get());
    }
    stop.store(true);
    audio.join();
    assert(renders.load() >= 1000);
}

// Deterministic: a render is held inside withCurrent while retire runs.
static void testRetireWaitsForInFlightRender() {
    RealtimeSlot<SlotRuntime> slot;
    SlotRuntime runtime;
    slot.publish(&runtime);
    std::atomic<bool> inside{false}, release{false}, retired{false};
    std::thread audio([&] {
        slot.withCurrent([&](SlotRuntime&) {
            inside.store(true);
            while (!release.load()) std::this_thread::yield();
        });
    });
    while (!inside.load()) std::this_thread::yield();
    std::thread control([&] {
        slot.retire();
        retired.store(true);
    });
    // Retirement unpublishes at once: a new render sees nothing...
    bool sawRuntime = true;
    for (int i = 0; i < 1000 && sawRuntime; ++i) {
        sawRuntime = slot.withCurrent([](SlotRuntime&) {});
        std::this_thread::yield();
    }
    assert(!sawRuntime);
    // ...but retire does not return while the held render is still running.
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    assert(!retired.load());
    release.store(true);
    audio.join();
    control.join();
    assert(retired.load());
}

int main() {
    testPlaybackRecovery();
    testFixedBlocks();
    testQueuedEvents();
    testRealtimeSlot();
    testRetireWaitsForInFlightRender();
}

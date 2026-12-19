#pragma once

#include <atomic>
#include <thread>

/// Hands the audio render callback an object without a lock.
///
/// Elementary's Runtime is built for one control thread (applyInstructions,
/// setProperty, processQueuedEvents, shared resources) running alongside one
/// realtime thread (process). Control calls are serialised among themselves
/// with a mutex, but the render callback must never wait on, or skip a block
/// because of, that mutex: a skipped block is an audible pop.
///
/// The only thing the render thread needs protecting from is the object being
/// replaced (route/format change). `retire` unpublishes it and waits until no
/// render can still be using it; only then may the caller reconfigure or free
/// it and `publish` the replacement.
template <typename T>
class RealtimeSlot {
public:
    /// Realtime thread. Calls `use(T&)` with the published object, if any.
    /// Never blocks. Returns false when nothing is published.
    template <typename Use>
    bool withCurrent(Use&& use)
    {
        inFlight_.fetch_add(1);
        T* value = current_.load();
        if (value != nullptr)
            use(*value);
        inFlight_.fetch_sub(1);
        return value != nullptr;
    }

    /// Control thread. After this returns, no render callback holds the
    /// previously published object.
    void retire()
    {
        current_.store(nullptr);
        while (inFlight_.load() != 0)
            std::this_thread::yield();
    }

    /// Control thread. Makes `value` visible to subsequent render callbacks.
    void publish(T* value) { current_.store(value); }

private:
    // Sequentially consistent on purpose: the render thread's increment must
    // not be reordered after its load, nor `retire`'s store after its check.
    std::atomic<T*> current_{nullptr};
    std::atomic<int> inFlight_{0};
};

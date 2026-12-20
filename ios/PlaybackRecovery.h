#pragma once

#include <atomic>
#include <cstdint>

// Route notifications may arrive off-main. Only the generation is shared;
// interruption state, timer completion and activation run on the main queue.
class PlaybackRecovery {
public:
    uint64_t beginRouteChange() { return ++generation; }
    bool settle(uint64_t token) {
        if (token != generation.load()) return false;
        settled = token;
        return canResume();
    }
    void beginInterruption() { interrupted = true; }
    bool endInterruption(bool shouldResume) {
        if (!interrupted) return false;
        interrupted = false;
        allowed = allowed && shouldResume;
        return canResume();
    }
    bool busy() const { return interrupted || settled != generation.load(); }
    void didSetActive(bool active) { allowed = active; }

private:
    bool canResume() const { return allowed && !busy(); }
    std::atomic<uint64_t> generation{0};
    uint64_t settled = 0;
    bool interrupted = false;
    bool allowed = true;
};

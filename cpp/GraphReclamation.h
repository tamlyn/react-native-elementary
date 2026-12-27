#pragma once

#include "vendor/elementary/runtime/elem/Runtime.h"
#include <cstdint>
#include <optional>

namespace elementary {
// One per runtime, accessed under its control mutex. A void bridge submission
// is not an acknowledgement: never prune after a dropped or rejected batch.
// Standalone property writes do not advance the renderer's diff cache.
class GraphReclamation {
    std::uint64_t applied = 0;
    bool valid = true;
public:
    int apply(elem::Runtime<float>& runtime, const elem::js::Array& batch) {
        const bool previous = valid;
        valid = false; // a throw or partial apply also disqualifies this runtime
        const auto result = runtime.applyInstructions(batch);
        valid = previous && result == elem::ReturnCode::Ok();
        ++applied;
        return result;
    }

    // The caller serializes this with device start and drains callbacks first.
    std::optional<std::set<elem::NodeId>> collect(elem::Runtime<float>& runtime,
                                                 double expectedBatches) {
        if (!valid || !applied || expectedBatches != static_cast<double>(applied))
            return std::nullopt;
        valid = false;
        auto ids = runtime.gc();
        valid = true;
        return ids;
    }
};
} // namespace elementary

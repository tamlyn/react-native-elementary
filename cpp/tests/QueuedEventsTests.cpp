#include "../../android/QueuedEvents.h"
#include <cassert>

struct Events {
    std::string source = "{\"id\":\"🎵\\test\"}\n";
    template <typename Emit>
    void processQueuedEvents(Emit emit) {
        emit("snapshot", elem::js::Object{{"source", source}, {"done", true}});
        emit("meter", 0.25);
    }
};

int main() {
    Events runtime;
    const auto text = elementary::drainAndroidEvents(runtime);
    assert(text.find("🎵") == std::string::npos);
    const auto events = nlohmann::json::parse(text);
    assert(events.size() == 2);
    assert(events[0]["source"] == runtime.source);
    assert(events[0]["done"] == true);
    assert(events[1]["type"] == "meter" && events[1]["data"] == 0.25);
}

#pragma once

#include <elem/Value.h>
#include <elem/deps/json.hpp>

namespace elementary {
// Kotlin polls this flat event array off the audio thread. Snapshot sources
// can themselves contain JSON (including the quoted workspace attempt ID).
template <typename Runtime>
inline std::string drainAndroidEvents(Runtime& runtime) {
    using Json = nlohmann::json;
    auto events = Json::array();
    runtime.processQueuedEvents([&](std::string const& type, elem::js::Value data) {
        auto event = Json::object();
        if (data.isObject()) {
            for (auto const& [key, value] : data.getObject()) {
                if (value.isNumber()) event[key] = static_cast<double>(value);
                else if (value.isString()) event[key] = static_cast<std::string>(value);
                else if (value.isBool()) event[key] = static_cast<bool>(value);
            }
        } else if (data.isNumber()) {
            event["data"] = static_cast<double>(data);
        }
        event["type"] = type;
        events.push_back(std::move(event));
    });
    // ASCII escapes also keep supplementary characters safe for JNI NewStringUTF.
    return events.empty() ? "[]" : events.dump(-1, ' ', true, Json::error_handler_t::replace);
}
} // namespace elementary

#include "../audioengine.h"

#include <cassert>
#include <iostream>
#include <set>
#include <string>

static std::set<std::string> playbackKeys(elementary::AudioEngine& engine) {
    std::lock_guard<std::mutex> lock(engine.getProxy().runtimeMutex);
    std::set<std::string> keys;
    for (const auto& key : engine.getRuntime().getSharedResourceMapKeys()) keys.insert(key);
    return keys;
}

static void testStoppedCollection(elementary::DeviceProxy& proxy) {
    auto apply = [&](const std::string& message, bool renderer = true) {
        return proxy.applyInstructions(elem::js::parseJSON(message).getArray(), renderer);
    };
    auto collect = [&](double count) {
        std::lock_guard<std::mutex> lock(proxy.runtimeMutex);
        return proxy.gcGuard.collect(proxy.runtime, count);
    };
    assert(!collect(0));
    std::set<elem::NodeId> retired;
    for (int i = 1; i <= 12; ++i) {
        const auto node = std::to_string(-i);
        const auto root = std::to_string(i);
        const auto batch = "[[0," + root + ",\"root\"],[3," + root + ",\"channel\",0],"
            "[0," + node + ",\"const\"],[3," + node + ",\"value\",0.25],"
            "[2," + root + "," + node + ",0],[4,[" + root + "]],[5]]";
        assert(apply(batch) == elem::ReturnCode::Ok());
        assert(apply("[[3," + node + ",\"value\",0.5]]", false) == elem::ReturnCode::Ok());
        float samples[2048]{};
        for (int block = 0; block < 12; ++block) proxy.process(samples, 2, 1024);
        assert(samples[2046] > 0.49f);
        assert(!collect(i + 1)); // JS ahead of native
        assert(!collect(i - 1)); // stale request
        auto ids = collect(i);
        assert(ids && !ids->count(i) && !ids->count(-i));
        retired.insert(ids->begin(), ids->end());
        proxy.process(samples, 2, 1024);
        assert(samples[2046] > 0.49f);
    }
    assert(retired.count(1) && retired.count(-1));
    // A retired ID must be recreatable; a partial batch must disable GC.
    assert(apply("[[0,-1,\"const\"],[5]]") == elem::ReturnCode::Ok());
    assert(apply("[[0,-1,\"const\"]]") != elem::ReturnCode::Ok());
    assert(!collect(14));
}

int main(int argc, char** argv) {
    assert(argc == 2);
    // Compiled with miniaudio's null backend only: no physical audio device.
    elementary::AudioEngine engine;
    assert(!engine.isDeviceRunning());
    engine.startDevice();
    assert(engine.isDeviceRunning());
    assert(!engine.isDeviceStopped());
    engine.stopDevice();
    assert(engine.isDeviceStopped());
    assert(!engine.isDeviceRunning());
    elementary::DeviceProxy stopped(44100, 1024);
    testStoppedCollection(stopped);
    const std::string fixture = argv[1];
    assert(engine.getSampleRate() == 44100);
    assert(engine.getProxy().fixedBlockRenderer.blockSize() == 1024);
    elementary::AudioEngine custom(48000, 256);
    assert(!custom.isDeviceRunning());
    assert(custom.getSampleRate() == 48000);
    assert(custom.getProxy().fixedBlockRenderer.blockSize() == 256);
    assert(custom.loadAudioResource("custom", fixture).info.sampleRate == 48000);
    custom.startDevice();
    assert(custom.isDeviceRunning());
    custom.stopDevice();
    assert(!custom.isDeviceRunning());
    assert(engine.loadAudioResource("playback", fixture).success);
    assert(playbackKeys(engine) == std::set<std::string>{"playback"});

    const auto imported = engine.loadAudioResource("import", fixture, true);
    assert(imported.success && imported.data.empty());
    assert(imported.info.channels == 2 && imported.info.sampleCount == 12000);
    assert(engine.pcmReadback.read("import", 500, 2).size() == 4);
    assert(engine.unloadAudioResource("import"));
    // An ordinary preloaded sample must survive a readback import's cleanup.
    assert(playbackKeys(engine) == std::set<std::string>{"playback"});
    assert(!engine.unloadAudioResource("import"));
    bool missing = false;
    try { engine.pcmReadback.read("import", 0, 1); }
    catch (const std::exception&) { missing = true; }
    assert(missing);

    assert(engine.loadAudioResource("import", fixture, true).success);
    assert(playbackKeys(engine) == std::set<std::string>{"playback"});
    // Match the iOS cache's replacement behavior without entering the VFS.
    assert(engine.loadAudioResource("import", fixture, true).success);
    assert(engine.unloadAudioResource("import"));
    // The playback and readback stores have independent key namespaces.
    assert(engine.loadAudioResource("playback", fixture, true).success);
    assert(playbackKeys(engine) == std::set<std::string>{"playback"});
    assert(engine.unloadAudioResource("playback"));
    assert(!engine.unloadAudioResource("playback"));
    std::cout << "PASS Android engine readback isolation, preload retention, replacement and unload\n";
}

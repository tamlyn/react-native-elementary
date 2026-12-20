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

int main(int argc, char** argv) {
    assert(argc == 2);
    // Compiled with miniaudio's null backend only: no physical audio device.
    elementary::AudioEngine engine;
    assert(!engine.isDeviceRunning());
    engine.startDevice();
    assert(engine.isDeviceRunning());
    engine.stopDevice();
    assert(!engine.isDeviceRunning());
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

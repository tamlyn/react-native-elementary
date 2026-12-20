#include "audioengine.h"
#include "vendor/elementary/runtime/elem/AudioBufferResource.h"
#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"

namespace elementary {
    AudioEngine::AudioEngine() : deviceConfig(ma_device_config_init(ma_device_type_playback)), deviceInitialized(false) {
        initializeDevice();
    }

    AudioEngine::~AudioEngine() {
        if (deviceInitialized) {
            ma_device_uninit(&device);
        }
    }

    elem::Runtime<float>& AudioEngine::getRuntime() {
        return proxy->runtime;
    }

    DeviceProxy& AudioEngine::getProxy() {
        return *proxy;
    }

    int AudioEngine::getSampleRate() {
        return device.sampleRate;
    }

    int AudioEngine::getNumChannels() {
        return deviceInitialized ? static_cast<int>(device.playback.channels) : 0;
    }

    bool AudioEngine::isDeviceRunning() {
        if (!deviceInitialized) return false;
        return ma_device_get_state(&device) == ma_device_state_started;
    }

    void AudioEngine::stopDevice() {
        if (deviceInitialized) {
            proxy->muted.store(true, std::memory_order_relaxed);
            ma_device_stop(&device);
        }
    }

    void AudioEngine::startDevice() {
        if (!deviceInitialized) return;

        proxy->muted.store(false, std::memory_order_relaxed);
        ma_result result = ma_device_start(&device);

        if (result != MA_SUCCESS) {
            ma_device_uninit(&device);
            deviceInitialized = false;

            deviceConfig.pUserData = proxy.get();
            result = ma_device_init(nullptr, &deviceConfig, &device);
            if (result == MA_SUCCESS) {
                deviceInitialized = true;
                ma_device_start(&device);
            }
        }
    }

    AudioLoadResult AudioEngine::loadAudioResource(const std::string& key, const std::string& filePath, bool readback) {
        AudioLoadResult result = AudioResourceLoader::loadFile(key, filePath, readback);

        if (!result.success) {
            return result;
        }

        // Readback imports are independent of playback: no second PCM copy,
        // runtime lock, VFS registration, or playback-resource pruning on unload.
        if (readback) {
            AudioLoadResult metadata{};
            metadata.success = true;
            metadata.info = result.info;
            pcmReadback.put(key, std::move(result));
            return metadata;
        }

        size_t numChannels = result.info.channels;
        size_t numSamples = result.info.sampleCount;
        std::vector<float*> channelPtrs(numChannels);
        for (size_t ch = 0; ch < numChannels; ++ch) {
            channelPtrs[ch] = result.data.data() + (ch * numSamples);
        }

        auto resource = std::make_unique<elem::AudioBufferResource>(
            channelPtrs.data(),
            numChannels,
            numSamples
        );
        // Hold runtimeMutex while modifying sharedResourceMap.
        // loadAudioResource runs on a background thread (Kotlin Thread{}),
        // while applyInstructions runs on the JS thread and reads the same map
        // via setProperty. Without this lock, concurrent access to the
        // unordered_map is undefined behavior. Matches iOS loadAudioResource.
        bool added;
        {
            std::lock_guard<std::mutex> lock(proxy->runtimeMutex);
            added = proxy->runtime.addSharedResource(key, std::move(resource));
        }

        if (!added) {
            result.success = false;
            result.error = "Resource with key '" + key + "' already exists";
            return result;
        }

        {
            std::lock_guard<std::mutex> lock(resourceMutex);
            loadedResources.insert(key);
        }

        return result;
    }

    bool AudioEngine::unloadAudioResource(const std::string& key) {
        const bool removedReadback = pcmReadback.erase(key);
        bool found = false;

        {
            std::lock_guard<std::mutex> lock(resourceMutex);
            auto it = loadedResources.find(key);
            if (it != loadedResources.end()) {
                loadedResources.erase(it);
                found = true;
            }
        }

        if (found) {
            std::lock_guard<std::mutex> lock(proxy->runtimeMutex);
            proxy->runtime.pruneSharedResources();
        }

        return found || removedReadback;
    }

    void AudioEngine::initializeDevice() {
        proxy = std::make_unique<DeviceProxy>(44100.0, 1024);
        
        deviceConfig.playback.pDeviceID = nullptr;
        deviceConfig.playback.format = ma_format_f32;
        deviceConfig.playback.channels = 2;
        deviceConfig.sampleRate = 44100;
        deviceConfig.dataCallback = audioCallback;
        deviceConfig.pUserData = proxy.get();

        ma_result result = ma_device_init(nullptr, &deviceConfig, &device);
        if (result != MA_SUCCESS) {
            std::cerr << "Failed to start the audio device! Exiting..." << std::endl;
            return;
        }

        // The Android session owner starts playback only after acquiring focus.
        deviceInitialized = true;
    }

    void AudioEngine::audioCallback(ma_device* pDevice, void* pOutput, const void* /* pInput */, ma_uint32 frameCount) {
        auto* proxy = static_cast<DeviceProxy*>(pDevice->pUserData);
        auto numChannels = static_cast<size_t>(pDevice->playback.channels);
        auto numFrames = static_cast<size_t>(frameCount);

        proxy->process(static_cast<float*>(pOutput), numChannels, numFrames);
    }
}

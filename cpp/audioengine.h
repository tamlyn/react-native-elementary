#ifndef AUDIOENGINE_H
#define AUDIOENGINE_H

#include "../cpp/vendor/elementary/runtime/elem/Runtime.h"
#include "../ios/FixedBlockRenderer.h"
#include "AudioResourceLoader.h"
#include "PCMReadbackStore.h"
#include "SineBank.h"
#include "GraphReclamation.h"
#include "miniaudio.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <mutex>
#include <unordered_set>

namespace elementary {
    struct DeviceProxy {
        elem::Runtime<float> runtime;
        FixedBlockRenderer fixedBlockRenderer;
        std::vector<float> scratchData;
        std::atomic<bool> muted{false};

        // Serialises control-thread access to runtime (applyInstructions,
        // shared resources). Elementary runs control calls alongside process()
        // by design, so the audio callback never takes it: skipping a block on
        // contention is an audible pop. runtime lives as long as the device.
        std::mutex runtimeMutex;
        GraphReclamation graph;

        DeviceProxy(double sampleRate, size_t blockSize)
            : runtime(sampleRate, blockSize), scratchData(2 * blockSize) {
            registerSineBank(runtime);
            fixedBlockRenderer.configure(2, blockSize);
        }

        /// Serialises control threads; the audio callback keeps rendering.
        int applyInstructions(elem::js::Array const& batch, bool fromRenderer = true) {
            std::lock_guard<std::mutex> lock(runtimeMutex);
            return fromRenderer ? graph.apply(runtime, batch) : runtime.applyInstructions(batch);
        }

        void process(float* outputData, size_t numChannels, size_t numFrames) {
            if (muted.load(std::memory_order_relaxed)) {
                std::memset(outputData, 0, numChannels * numFrames * sizeof(float));
                return;
            }

            // Clamp to max supported channels (stereo) to prevent out-of-bounds
            // access if the device reports more channels than we can handle.
            static constexpr size_t kMaxChannels = 2;
            const size_t processChannels = std::min(numChannels, kMaxChannels);
            const size_t maxChunk = std::max<size_t>(1, fixedBlockRenderer.blockSize());

            // Chunk through preallocated scratch so the audio callback never
            // allocates and runtime.process() always receives its exact fixed
            // block size (preventing buffer overruns and feedback-tap glitches).
            size_t offset = 0;
            while (offset < numFrames) {
                const size_t chunk = std::min(numFrames - offset, maxChunk);
                auto* deinterleaved = scratchData.data();
                std::array<float*, 2> ptrs {deinterleaved, deinterleaved + chunk};

                fixedBlockRenderer.render(
                    ptrs.data(),
                    processChannels,
                    chunk,
                    [&](float** blockOutput, std::size_t blockChannels, std::size_t blockSize) {
                        runtime.process(
                            nullptr,
                            0,
                            blockOutput,
                            blockChannels,
                            blockSize,
                            nullptr
                        );
                    }
                );

                for (size_t i = 0; i < numChannels; ++i) {
                    for (size_t j = 0; j < chunk; ++j) {
                        outputData[i + numChannels * (offset + j)] =
                            i < processChannels ? deinterleaved[i * chunk + j] : 0.0f;
                    }
                }
                offset += chunk;
            }
        }
    };

    class AudioEngine {
        public:
            explicit AudioEngine(uint32_t sampleRate = kEngineSampleRate, size_t blockSize = 1024);
            int outputSampleRate() const { return deviceInitialized ? device.playback.internalSampleRate : 0; }
            int outputBufferFrames() const { return deviceInitialized ? device.playback.internalPeriodSizeInFrames : 0; }
            ~AudioEngine();

            elem::Runtime<float>& getRuntime();
            DeviceProxy& getProxy();
            int getSampleRate();
            int getNumChannels();
            bool isDeviceRunning();
            bool isDeviceStopped() const {
                return deviceInitialized && ma_device_get_state(&device) == ma_device_state_stopped;
            }
            void stopDevice();
            void startDevice();

            // VFS / Audio Resource methods
            AudioLoadResult loadAudioResource(const std::string& key, const std::string& filePath, bool readback = false, int channel = -1);
            PCMReadbackStore pcmReadback;
            bool unloadAudioResource(const std::string& key);

        private:
            void initializeDevice(uint32_t sampleRate, size_t blockSize);
            static void audioCallback(ma_device* pDevice, void* pOutput, const void* pInput, ma_uint32 frameCount);

            std::unique_ptr<DeviceProxy> proxy;
            ma_device_config deviceConfig;
            ma_device device;
            bool deviceInitialized;

            // Track loaded resources for unloading
            std::mutex resourceMutex;
            std::unordered_set<std::string> loadedResources;
    };
}

#endif // AUDIOENGINE_H

#ifndef AUDIORESOURCELOADER_H
#define AUDIORESOURCELOADER_H

#include <string>
#include <vector>
#include <memory>
#include <cstdint>

namespace elem { class AudioBufferResource; }

namespace elementary {

    /// The rate every live engine and app export renders at. Output devices that
    /// run at another rate are converted after the graph, so samples, slice
    /// offsets and the rendered song never depend on the current audio route.
    constexpr uint32_t kEngineSampleRate = 44100;

    /**
     * Metadata about a loaded audio resource
     */
    struct AudioResourceInfo {
        std::string key;
        uint32_t channels;
        uint64_t sampleCount;  // samples per channel
        uint32_t sampleRate;
        double durationMs;
    };

    /**
     * Result of loading an audio resource
     */
    struct AudioLoadResult {
        bool success;
        std::string error;
        AudioResourceInfo info;
        std::vector<float> data;  // Deinterleaved: all ch0 samples, then all ch1 samples, etc.

        std::unique_ptr<elem::AudioBufferResource> makePlaybackResource() const;
    };

    /**
     * Audio Resource Loader using miniaudio
     *
     * Loads audio files (WAV, MP3, FLAC, etc.) and converts to deinterleaved float32 format
     * suitable for Elementary Audio's Virtual File System.
     */
    class AudioResourceLoader {
    public:
        /**
         * Load an audio file from disk
         * @param key - Unique identifier for this resource
         * @param filePath - Absolute path to the audio file
         * @param boundedReadback - Enforce the sampler import limits
         * @param targetSampleRate - Convert to this rate; 0 keeps the file's own.
         *   Pass the runtime's rate for anything el.sample will play.
         * @param selectedChannel - Zero-based playback channel; -1 retains all channels.
         * @return AudioLoadResult containing the audio data and metadata, or error info
         */
        static AudioLoadResult loadFile(const std::string& key, const std::string& filePath, bool boundedReadback = false, uint32_t targetSampleRate = 0, int selectedChannel = -1);
    };

} // namespace elementary

#endif // AUDIORESOURCELOADER_H

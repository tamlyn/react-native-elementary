#include "AudioResourceLoader.h"
#include <algorithm>
#include "vendor/elementary/runtime/elem/AudioBufferResource.h"
#include "SincResampler.h"
#include "miniaudio.h"

namespace elementary {

    // el.sample reads only channel zero. Match the browser's mono mix at
    // registration, off the audio thread, without altering stereo PCM readback.
    std::unique_ptr<elem::AudioBufferResource> AudioLoadResult::makePlaybackResource() const {
        const size_t frames = info.sampleCount;
        auto resource = std::make_unique<elem::AudioBufferResource>(1, frames);
        auto* mono = resource->getChannelData(0).data();
        if (info.channels == 1) {
            std::copy_n(data.data(), frames, mono);
        } else {
            for (size_t i = 0; i < frames; ++i) {
                double sum = 0;
                for (size_t ch = 0; ch < info.channels; ++ch)
                    sum += data[ch * frames + i];
                mono[i] = static_cast<float>(sum / info.channels);
            }
        }
        return resource;
    }

    AudioLoadResult AudioResourceLoader::loadFile(const std::string& key, const std::string& filePath, bool boundedReadback, uint32_t targetSampleRate, int selectedChannel) {
        AudioLoadResult result{};
        result.success = false;
        result.info.key = key;

        ma_decoder decoder;
        ma_decoder_config config = ma_decoder_config_init(ma_format_f32, 0, 0);

        ma_result initResult = ma_decoder_init_file(filePath.c_str(), &config, &decoder);
        if (initResult != MA_SUCCESS) {
            result.error = "Failed to open audio file: " + filePath;
            return result;
        }

        ma_uint64 totalFrames;
        ma_result lengthResult = ma_decoder_get_length_in_pcm_frames(&decoder, &totalFrames);
        if (lengthResult != MA_SUCCESS) {
            result.error = "Failed to get audio file length";
            ma_decoder_uninit(&decoder);
            return result;
        }

        const uint32_t sourceChannels = decoder.outputChannels;
        if (selectedChannel < -1 || (selectedChannel >= 0 &&
            (boundedReadback || static_cast<uint32_t>(selectedChannel) >= sourceChannels))) {
            result.error = "Invalid playback channel for this file";
            ma_decoder_uninit(&decoder);
            return result;
        }
        uint32_t channels = sourceChannels;
        uint32_t sampleRate = decoder.outputSampleRate;

        // Enforce import limits before allocating decoded PCM (compressed files
        // can be tiny but expand to hours of audio). Ordinary VFS loads are unchanged.
        if (boundedReadback && (channels < 1 || channels > 2 || sampleRate < 8000 || sampleRate > 192000
            || totalFrames == 0 || totalFrames > uint64_t(sampleRate) * 60
            || totalFrames > (32 * 1024 * 1024 / sizeof(float)) / channels)) {
            result.error = "Audio must be mono/stereo, 60 seconds or shorter, and fit within 32 MiB decoded PCM";
            ma_decoder_uninit(&decoder);
            return result;
        }

        if (targetSampleRate && !playbackFitsBudget(totalFrames, channels, sampleRate, targetSampleRate)) {
            result.error = "Playback requires nonempty 8–192 kHz audio within the 128 MiB conversion budget";
            ma_decoder_uninit(&decoder);
            return result;
        }

        std::vector<float> interleavedData(totalFrames * channels);
        ma_uint64 framesRead = 0;
        ma_result readResult = ma_decoder_read_pcm_frames(&decoder, interleavedData.data(), totalFrames, &framesRead);

        ma_decoder_uninit(&decoder);

        if (readResult != MA_SUCCESS && readResult != MA_AT_END) {
            result.error = "Failed to read audio data";
            return result;
        }

        // Length is known for admitted WAV/MP3/FLAC files (MP3 length scans
        // the decoder). A short read is not a complete, usable import.
        if (boundedReadback && framesRead != totalFrames) {
            result.error = "Audio file is truncated or corrupt";
            return result;
        }

        interleavedData.resize(framesRead * channels);

        // Deinterleave into separate channel data
        if (selectedChannel >= 0) channels = 1;
        result.data.resize(framesRead * channels);
        for (uint32_t ch = 0; ch < channels; ++ch) {
            const auto source = selectedChannel >= 0 ? static_cast<uint32_t>(selectedChannel) : ch;
            for (ma_uint64 frame = 0; frame < framesRead; ++frame) {
                result.data[ch * framesRead + frame] = interleavedData[frame * sourceChannels + source];
            }
        }

        if (targetSampleRate != 0 && targetSampleRate != sampleRate && framesRead > 0) {
            std::vector<float> converted;
            converted.reserve(convertedFrames(framesRead, sampleRate, targetSampleRate) * channels);
            for (uint32_t ch = 0; ch < channels; ++ch) {
                const auto channel = resampleChannel(result.data.data() + ch * framesRead, framesRead, sampleRate, targetSampleRate);
                converted.insert(converted.end(), channel.begin(), channel.end());
            }
            result.data = std::move(converted);
            framesRead = result.data.size() / channels;
            sampleRate = targetSampleRate;
        }

        result.info.channels = channels;
        result.info.sampleCount = static_cast<uint64_t>(framesRead);
        result.info.sampleRate = sampleRate;
        result.info.durationMs = (static_cast<double>(framesRead) / static_cast<double>(sampleRate)) * 1000.0;

        result.success = true;
        return result;
    }

} // namespace elementary

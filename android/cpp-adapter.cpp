#include <jni.h>
#include "react-native-elementary.h"
#include "audioengine.h"
#include "QueuedEvents.h"


static std::unique_ptr<elementary::AudioEngine> audioEngine;
// A module reload can replace the process-wide device. Pin the generation
// and exclude starts/stops throughout collection, never in the callback.
static std::mutex deviceMutex;
static jlong engineGeneration = 0;

// Initialize the AudioEngine instance
extern "C"
JNIEXPORT jlong JNICALL
Java_com_elementary_ElementaryModule_nativeStartAudioEngine(JNIEnv *env, jclass type, jint rate, jint blockSize) {
    std::lock_guard<std::mutex> lock(deviceMutex);
    audioEngine = std::make_unique<elementary::AudioEngine>(rate, blockSize);
    return ++engineGeneration;
}

extern "C" JNIEXPORT jint JNICALL
Java_com_elementary_ElementaryModule_nativeOutputRate(JNIEnv *, jclass) {
    return audioEngine ? audioEngine->outputSampleRate() : 0;
}

extern "C" JNIEXPORT jint JNICALL
Java_com_elementary_ElementaryModule_nativeOutputFrames(JNIEnv *, jclass) {
    return audioEngine ? audioEngine->outputBufferFrames() : 0;
}

extern "C"
JNIEXPORT void JNICALL
Java_com_elementary_ElementaryModule_nativeApplyInstructions(JNIEnv *env, jclass type, jstring instructions, jboolean fromRenderer) {
    if (audioEngine) {
        const char *instrCStr = env->GetStringUTFChars(instructions, nullptr);

        if (!instrCStr) {
            return;
        }

        std::string instrStr(instrCStr);


        env->ReleaseStringUTFChars(instructions, instrCStr);

        try {
            auto jsonInstructions = elem::js::parseJSON(instrStr);
            if (jsonInstructions.isArray()) {
                audioEngine->getProxy().applyInstructions(jsonInstructions.getArray(), fromRenderer);
            }
        } catch (const std::exception&) {
            // Ignore malformed instruction payloads instead of aborting via uncaught JNI exception.
        }
    }
}

extern "C" JNIEXPORT jintArray JNICALL
Java_com_elementary_ElementaryModule_nativeCollectGarbage(JNIEnv* env, jobject, jlong generation, jdouble batches) {
    // Only this explicit pre-mutation signal permits JS to reuse its cache.
    // A null reply alone may indicate allocation failure after runtime.gc().
    auto refuse = [env]() -> jintArray {
        env->ThrowNew(env->FindClass("java/lang/IllegalArgumentException"), "Graph unavailable");
        return nullptr;
    };
    try {
        std::optional<std::set<elem::NodeId>> ids;
        {
            std::lock_guard<std::mutex> deviceLock(deviceMutex);
            if (!audioEngine || generation != engineGeneration || !audioEngine->isDeviceStopped())
                return refuse();
            auto& proxy = audioEngine->getProxy();
            std::lock_guard<std::mutex> lock(proxy.runtimeMutex);
            ids = proxy.gcGuard.collect(proxy.runtime, batches);
        }
        if (!ids) return refuse();
        std::vector<jint> result(ids->begin(), ids->end());
        auto array = env->NewIntArray(static_cast<jsize>(result.size()));
        if (array && !result.empty())
            env->SetIntArrayRegion(array, 0, static_cast<jsize>(result.size()), result.data());
        return array;
    } catch (const std::exception& error) {
        env->ThrowNew(env->FindClass("java/lang/IllegalStateException"), error.what());
        return nullptr;
    }
}

extern "C"
JNIEXPORT jint JNICALL
Java_com_elementary_ElementaryModule_nativeGetSampleRate(JNIEnv *env, jclass type)  {
    return audioEngine.get() ? audioEngine->getSampleRate() : 0;
}

extern "C"
JNIEXPORT jint JNICALL
Java_com_elementary_ElementaryModule_nativeGetNumChannels(JNIEnv *env, jclass type) {
    return audioEngine.get() ? audioEngine->getNumChannels() : 0;
}

extern "C"
JNIEXPORT jboolean JNICALL
Java_com_elementary_ElementaryModule_nativeIsDeviceRunning(JNIEnv *env, jclass type) {
    return audioEngine.get() ? static_cast<jboolean>(audioEngine->isDeviceRunning()) : JNI_FALSE;
}

extern "C"
JNIEXPORT void JNICALL
Java_com_elementary_ElementaryModule_nativeStopDevice(JNIEnv *env, jclass type) {
    std::lock_guard<std::mutex> lock(deviceMutex);
    if (audioEngine) {
        audioEngine->stopDevice();
    }
}

extern "C"
JNIEXPORT void JNICALL
Java_com_elementary_ElementaryModule_nativeStartDevice(JNIEnv *env, jclass type) {
    std::lock_guard<std::mutex> lock(deviceMutex);
    if (audioEngine) {
        audioEngine->startDevice();
    }
}

extern "C"
JNIEXPORT jobject JNICALL
Java_com_elementary_ElementaryModule_nativeLoadAudioResource(JNIEnv *env, jclass type, jstring key, jstring filePath, jboolean readback, jint channel) {
    if (!audioEngine) {
        return nullptr;
    }

    const char *keyCStr = env->GetStringUTFChars(key, nullptr);
    const char *filePathCStr = env->GetStringUTFChars(filePath, nullptr);

    if (!keyCStr || !filePathCStr) {
        if (keyCStr) env->ReleaseStringUTFChars(key, keyCStr);
        if (filePathCStr) env->ReleaseStringUTFChars(filePath, filePathCStr);
        return nullptr;
    }

    std::string keyStr(keyCStr);
    std::string filePathStr(filePathCStr);

    env->ReleaseStringUTFChars(key, keyCStr);
    env->ReleaseStringUTFChars(filePath, filePathCStr);

    // Load the audio resource
    elementary::AudioLoadResult result = audioEngine->loadAudioResource(keyStr, filePathStr, readback, channel);

    // Find the AudioResourceInfo class
    jclass infoClass = env->FindClass("com/elementary/AudioResourceInfo");
    if (!infoClass) {
        return nullptr;
    }

    // Get the constructor
    jmethodID constructor = env->GetMethodID(infoClass, "<init>", "(ZLjava/lang/String;Ljava/lang/String;IJID)V");
    if (!constructor) {
        return nullptr;
    }

    // Create the result object
    jstring jKey = env->NewStringUTF(result.info.key.c_str());
    jstring jError = env->NewStringUTF(result.error.c_str());

    jobject infoObj = env->NewObject(
        infoClass,
        constructor,
        static_cast<jboolean>(result.success),
        jError,
        jKey,
        static_cast<jint>(result.info.channels),
        static_cast<jlong>(result.info.sampleCount),
        static_cast<jint>(result.info.sampleRate),
        static_cast<jdouble>(result.info.durationMs)
    );

    return infoObj;
}

extern "C"
JNIEXPORT jfloatArray JNICALL
Java_com_elementary_ElementaryModule_nativeReadAudioResourcePCM(JNIEnv *env, jclass type, jstring key, jdouble start, jdouble count) {
    if (!audioEngine) return nullptr;
    const char *keyChars = env->GetStringUTFChars(key, nullptr);
    if (!keyChars) return nullptr;
    const std::string keyStr(keyChars);
    env->ReleaseStringUTFChars(key, keyChars);
    try {
        const auto pcm = audioEngine->pcmReadback.read(keyStr, start, count);
        jfloatArray result = env->NewFloatArray(static_cast<jsize>(pcm.size()));
        if (result) env->SetFloatArrayRegion(result, 0, static_cast<jsize>(pcm.size()), pcm.data());
        return result;
    } catch (const std::exception& error) {
        env->ThrowNew(env->FindClass("java/lang/IllegalArgumentException"), error.what());
        return nullptr;
    }
}

extern "C"
JNIEXPORT jboolean JNICALL
Java_com_elementary_ElementaryModule_nativeUnloadAudioResource(JNIEnv *env, jclass type, jstring key) {
    if (!audioEngine) {
        return JNI_FALSE;
    }

    const char *keyCStr = env->GetStringUTFChars(key, nullptr);
    if (!keyCStr) {
        return JNI_FALSE;
    }

    std::string keyStr(keyCStr);
    env->ReleaseStringUTFChars(key, keyCStr);

    bool result = audioEngine->unloadAudioResource(keyStr);
    return result ? JNI_TRUE : JNI_FALSE;
}

// Process queued runtime events (el.snapshot, el.meter, el.scope, el.fft).
// Called at ~30Hz by the Kotlin event polling timer.
// Returns a JSON array of events, each with {type, ...fields}.
// Kotlin parses and forwards to JS via RCTDeviceEventEmitter.
extern "C"
JNIEXPORT jstring JNICALL
Java_com_elementary_ElementaryModule_nativeProcessQueuedEvents(JNIEnv *env, jclass type) {
    if (!audioEngine) return env->NewStringUTF("[]");

    // Hold runtimeMutex while draining queued events so Main-thread polling
    // never races JS-thread applyInstructions / resource mutations. On
    // contention, leave events queued until the next poll tick (matches iOS).
    std::unique_lock<std::mutex> lock(audioEngine->getProxy().runtimeMutex, std::try_to_lock);
    if (!lock.owns_lock()) return env->NewStringUTF("[]");

    auto json = elementary::drainAndroidEvents(audioEngine->getRuntime());
    return env->NewStringUTF(json.c_str());
}

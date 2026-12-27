package com.elementary;

import androidx.annotation.NonNull;
import com.facebook.react.bridge.ReactApplicationContext;
import com.facebook.react.bridge.Promise;
import com.elementary.NativeElementarySpec;

public class ElementaryTurboModule extends NativeElementarySpec {
    private final ElementaryModule module;

    public ElementaryTurboModule(ReactApplicationContext reactContext) {
        super(reactContext);
        module = new ElementaryModule(reactContext);
    }

    @Override
    public void configureEngine(double sampleRate, double blockSize, double preferredBufferFrames, Promise promise) {
        module.configureEngine(sampleRate, blockSize, preferredBufferFrames, promise);
    }

    @Override
    public void getEngineInfo(Promise promise) {
        module.getEngineInfo(promise);
    }

    @Override
    public void getSampleRate(Promise promise) {
        module.getSampleRate(promise);
    }

    @Override
    public void applyInstructions(String message) {
        module.applyInstructions(message);
    }

    @Override
    public void collectGarbage(double expectedBatches, Promise promise) {
        module.collectGarbage(expectedBatches, promise);
    }

    @Override
    public void activateAudioSession(Promise promise) {
        module.activateAudioSession(promise);
    }

    @Override
    public void deactivateAudioSession(Promise promise) {
        module.deactivateAudioSession(promise);
    }

    @Override
    public void configureAudioSession(String category, String mode, com.facebook.react.bridge.ReadableArray options,
                                      String lifecycle, String focus, String usage, String content, String ducking, Promise promise) {
        module.configureAudioSession(category, mode, options, lifecycle, focus, usage, content, ducking, promise);
    }

    @Override
    public void disableAudioSessionManagement() {
        module.disableAudioSessionManagement();
    }

    @Override
    public void addListener(String eventName) {
        module.addListener(eventName);
    }

    @Override
    public void removeListeners(double count) {
        module.removeListeners(count);
    }

    @Override
    public void loadAudioResource(String key, String filePath, double channel, Promise promise) {
        module.loadAudioResource(key, filePath, channel, promise);
    }

    @Override
    public void loadAudioResourceForReadback(String key, String filePath, Promise promise) {
        module.loadAudioResourceForReadback(key, filePath, promise);
    }

    @Override
    public void readAudioResourcePCM(String key, double startFrame, double frameCount, Promise promise) {
        module.readAudioResourcePCM(key, startFrame, frameCount, promise);
    }

    @Override
    public void unloadAudioResource(String key, Promise promise) {
        module.unloadAudioResource(key, promise);
    }

    @Override
    public void getDocumentsDirectory(Promise promise) {
        module.getDocumentsDirectory(promise);
    }

    @Override
    public void getBundlePath(Promise promise) {
        module.getBundlePath(promise);
    }

    @Override
    public void setProperty(double nodeHash, String key, double value) {
        module.setProperty(nodeHash, key, value);
    }

    @Override
    public void startEventPolling(Promise promise) {
        module.startEventPolling(promise);
    }

    @Override
    public void stopEventPolling(Promise promise) {
        module.stopEventPolling(promise);
    }

    @Override
    public void configureEventPolling(double intervalMs, Promise promise) {
        module.configureEventPolling(intervalMs, promise);
    }
}


#import "../cpp/vendor/elementary/runtime/elem/Runtime.h"
#import <AVFoundation/AVFoundation.h>
#include <mutex>
#include "../cpp/PCMReadbackStore.h"
#include "FixedBlockRenderer.h"
#include "RealtimeSlot.h"

#ifdef RCT_NEW_ARCH_ENABLED
#import <RNElementarySpec/RNElementarySpec.h>
#import <React/RCTEventEmitter.h>

@interface Elementary : RCTEventEmitter <NativeElementarySpec> {
    /// Serialises control-thread access to runtime (applyInstructions,
    /// setProperty, event polling, shared resources, replacement). The audio
    /// callback never takes it; it reads _renderRuntime instead.
    std::mutex _runtimeMutex;
    elementary::PCMReadbackStore _pcmReadback;
    /// The runtime as seen by the audio callback (see RealtimeSlot.h).
    /// Retired and republished under _runtimeMutex when the runtime changes.
    RealtimeSlot<elem::Runtime<float>> _renderRuntime;
    /// Serves the host's variable-size callbacks from fixed, runtime-sized
    /// blocks (see FixedBlockRenderer.h). Used only by the audio callback;
    /// reconfigured while _renderRuntime is retired.
    FixedBlockRenderer _fixedBlockRenderer;
    int _listenerCount;
    BOOL _hasEventListeners;
}

#else

#import <React/RCTBridgeModule.h>
#import <React/RCTEventEmitter.h>

@interface Elementary : RCTEventEmitter <RCTBridgeModule> {
    /// Serialises control-thread access to runtime (applyInstructions,
    /// setProperty, event polling, shared resources, replacement). The audio
    /// callback never takes it; it reads _renderRuntime instead.
    std::mutex _runtimeMutex;
    elementary::PCMReadbackStore _pcmReadback;
    /// The runtime as seen by the audio callback (see RealtimeSlot.h).
    /// Retired and republished under _runtimeMutex when the runtime changes.
    RealtimeSlot<elem::Runtime<float>> _renderRuntime;
    /// Serves the host's variable-size callbacks from fixed, runtime-sized
    /// blocks (see FixedBlockRenderer.h). Used only by the audio callback;
    /// reconfigured while _renderRuntime is retired.
    FixedBlockRenderer _fixedBlockRenderer;
    int _listenerCount;
    BOOL _hasEventListeners;
}
#endif

@property(nonatomic, strong) AVAudioEngine *audioEngine;
@property(nonatomic, assign) BOOL audioEngineInitialized;
@property(nonatomic, assign) NSUInteger engineSampleRate;
@property(nonatomic, assign) NSUInteger requestedBlockSize;
@property(nonatomic, assign) NSUInteger preferredBufferFrames;
@property(nonatomic, assign) NSUInteger activeBlockSize;
@property(nonatomic, assign) std::shared_ptr<elem::Runtime<float>> runtime;
@property(nonatomic, strong) NSMutableSet<NSString *> *loadedResources;

@property(nonatomic, assign) BOOL shouldManageAudioSession;
@property(nonatomic, assign) BOOL audioSessionActive;
@property(nonatomic, assign) BOOL sessionExplicitlyInactive;
@property(nonatomic, assign) BOOL manualLifecycle;
@property(nonatomic, assign) BOOL manualActivationPending;
@property(nonatomic, assign) BOOL hasExplicitSessionConfiguration;
@property(nonatomic, copy) AVAudioSessionCategory desiredAudioSessionCategory;
@property(nonatomic, copy) AVAudioSessionMode desiredAudioSessionMode;
@property(nonatomic, assign) AVAudioSessionCategoryOptions desiredAudioSessionOptions;

/// Timer for processing queued runtime events (el.meter, el.snapshot, el.scope, el.fft).
/// Started by startEventPolling (not auto-started — consumer must opt in).
@property(nonatomic, strong) dispatch_source_t eventPollTimer;

/// Polling interval in milliseconds (default: 33ms ≈ 30Hz).
/// Set before startEventPolling, or call configureEventPolling to change at runtime.
@property(nonatomic, assign) NSUInteger eventPollIntervalMs;

/// Shared instance for native code to access the runtime (e.g. for real-time MIDI triggering)
+ (instancetype)sharedInstance;

@end

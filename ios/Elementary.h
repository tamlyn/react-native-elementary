
#import "../cpp/vendor/elementary/runtime/elem/Runtime.h"
#import <AVFoundation/AVFoundation.h>
#include <mutex>
#include "../cpp/PCMReadbackStore.h"
#include "FixedBlockRenderer.h"

#ifdef RCT_NEW_ARCH_ENABLED
#import <RNElementarySpec/RNElementarySpec.h>
#import <React/RCTEventEmitter.h>

@interface Elementary : RCTEventEmitter <NativeElementarySpec> {
    /// Guards concurrent access to runtime between the audio render callback
    /// and the JS thread (applyInstructions / setProperty). The audio callback
    /// uses try_lock — outputs silence on contention rather than blocking.
    std::mutex _runtimeMutex;
    elementary::PCMReadbackStore _pcmReadback;
    /// Serves the host's variable-size callbacks from fixed, runtime-sized
    /// blocks (see FixedBlockRenderer.h). Configured together with runtime
    /// under _runtimeMutex.
    FixedBlockRenderer _fixedBlockRenderer;
    int _listenerCount;
    BOOL _hasEventListeners;
}

#else

#import <React/RCTBridgeModule.h>
#import <React/RCTEventEmitter.h>

@interface Elementary : RCTEventEmitter <RCTBridgeModule> {
    std::mutex _runtimeMutex;
    elementary::PCMReadbackStore _pcmReadback;
    /// Serves the host's variable-size callbacks from fixed, runtime-sized
    /// blocks (see FixedBlockRenderer.h). Configured together with runtime
    /// under _runtimeMutex.
    FixedBlockRenderer _fixedBlockRenderer;
    int _listenerCount;
    BOOL _hasEventListeners;
}
#endif

@property(nonatomic, strong) AVAudioEngine *audioEngine;
@property(nonatomic, assign) BOOL audioEngineInitialized;
@property(nonatomic, assign) std::shared_ptr<elem::Runtime<float>> runtime;
@property(nonatomic, strong) NSMutableSet<NSString *> *loadedResources;

@property(nonatomic, assign) BOOL shouldManageAudioSession;
@property(nonatomic, assign) BOOL audioSessionActive;
@property(nonatomic, assign) BOOL sessionExplicitlyInactive;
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

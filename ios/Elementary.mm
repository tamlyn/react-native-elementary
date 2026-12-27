#import "Elementary.h"
#include "../cpp/GraphReclamation.h"
#import <TargetConditionals.h>

#include <cmath>
#include "PlaybackRecovery.h"
#include "QueuedEventPoller.h"
#include "../cpp/AudioResourceLoader.h"
#include "../cpp/SineBank.h"
#include "../cpp/vendor/elementary/runtime/elem/AudioBufferResource.h"

static Elementary *_sharedInstance = nil;

#if TARGET_OS_SIMULATOR
// 100 ms of stereo 16-bit PCM silence avoids needlessly looping a one-frame
// asset at audio rate while the shared engine starts.
static const unsigned char kSimulatorRoutePrimerWav[17684] = {
  0x52, 0x49, 0x46, 0x46, 0x0c, 0x45, 0x00, 0x00, 0x57, 0x41, 0x56, 0x45,
  0x66, 0x6d, 0x74, 0x20, 0x10, 0x00, 0x00, 0x00, 0x01, 0x00, 0x02, 0x00,
  0x44, 0xac, 0x00, 0x00, 0x10, 0xb1, 0x02, 0x00, 0x04, 0x00, 0x10, 0x00,
  0x64, 0x61, 0x74, 0x61, 0xe8, 0x44, 0x00, 0x00,
};
#endif

@implementation Elementary {
  PlaybackRecovery _recovery;
  elementary::GraphReclamation _graphReclamation;
}

// Main-thread dispatch policy:
//
// AVAudioEngine.outputNode must be accessed on the main thread to avoid
// an RPC timeout in AURemoteIO::Cleanup when called from a background queue.
//
// Dispatch style per context:
//   dispatch_async(main)  — Promise-based RCT_EXPORT_METHOD methods that
//                           resolve/reject asynchronously.
//   dispatch_sync(main)   — setAudioSessionActive needs a synchronous result
//                           for callers that branch on the return value.
//   dispatch_after(main)  — handleEngineConfigChange defers to avoid
//                           re-entrant deadlock during route changes.
//
// Self-capture policy:
//   One-shot dispatch_async blocks may capture self strongly (no retain cycle).
//   Long-lived or deferred blocks (timers, dispatch_after) must use the
//   __weak/strongSelf pattern to avoid extending module lifetime.

RCT_EXPORT_MODULE();

+ (instancetype)sharedInstance {
  return _sharedInstance;
}

- (instancetype)init
{
  self = [super init];
  if (self) {
    _sharedInstance = self;
    self.loadedResources = [[NSMutableSet alloc] init];
    self.engineSampleRate = elementary::kEngineSampleRate;
    self.preferredBufferFrames = 512;
    self.shouldManageAudioSession = YES;
    self.audioSessionActive = NO;
    self.desiredAudioSessionCategory = AVAudioSessionCategoryPlayback;
    self.desiredAudioSessionMode = AVAudioSessionModeDefault;
    // Playback already routes to A2DP outputs. Adding the Bluetooth A2DP option here
    // narrows the allowed routes to Bluetooth headphones, which iOS rejects when
    // none are connected (-12981 AllowedRouteTypes / -50).
    self.desiredAudioSessionOptions = AVAudioSessionCategoryOptionMixWithOthers;
    self.audioEngineInitialized = NO;
  }
  return self;
}

/**
 * Dispatch @c block to the main queue after verifying the audio engine
 * is initialized. If initialization fails, @c reject is called with
 * @c E_AUDIO_ENGINE and the block is not executed.
 *
 * All RCT_EXPORT_METHOD entry points that access AVAudioEngine must use
 * this (or the fast-path check in applyInstructions / setProperty) to
 * avoid AURemoteIO::Cleanup RPC timeouts.
 */
- (void)dispatchMainWithEngineInit:(void (^)(void))block
                            reject:(RCTPromiseRejectBlock)reject {
  dispatch_async(dispatch_get_main_queue(), ^{
    if (![self initializeAudioEngineIfNeeded]) {
      reject(@"E_AUDIO_ENGINE", @"Failed to initialize audio engine", nil);
      return;
    }
    block();
  });
}

#if TARGET_OS_SIMULATOR
- (AVAudioPlayer *)startSimulatorAudioRoutePrimer {
  NSData *silence = [NSData dataWithBytes:kSimulatorRoutePrimerWav
                                   length:sizeof(kSimulatorRoutePrimerWav)];
  NSError *error = nil;
  AVAudioPlayer *player = [[AVAudioPlayer alloc] initWithData:silence error:&error];
  player.numberOfLoops = -1;
  player.volume = 0.0f;
  if (!player || ![player play]) {
    NSLog(@"[Elementary] Failed to prime Simulator audio route: %@", error.localizedDescription);
    return nil;
  }
  NSLog(@"[Elementary] Simulator audio route primed");
  return player;
}
#endif

- (BOOL)hasUsableOutputFormat:(AVAudioFormat *)format {
  return format.channelCount > 0 && std::isfinite(format.sampleRate) && format.sampleRate > 0;
}

- (BOOL)initializeAudioEngineIfNeeded {
  if (self.audioEngineInitialized) {
    return YES;
  }

  // AVAudioEngine must be accessed on the main thread to avoid
  // an RPC timeout in AURemoteIO::Cleanup when called from a background queue.
  // All cold-engine callers dispatch to main before calling this method.
  NSAssert([NSThread isMainThread],
           @"initializeAudioEngineIfNeeded must be called from the main thread");

  // Configure and activate the audio session before creating AVAudioEngine.
  NSError *sessionError = nil;
  if (![self setAudioSessionActive:YES error:&sessionError]) {
    NSLog(@"[Elementary] Failed to activate audio session: %@", sessionError.localizedDescription);
    return NO;
  }

#if TARGET_OS_SIMULATOR
  // Simulator CoreAudio can abort if its host output starts while the first
  // AURemoteIO is being reconfigured. Hold a silent client until the shared
  // engine is running so that cleanup never races a cold device start.
  AVAudioPlayer *routePrimer = [self startSimulatorAudioRoutePrimer];
  if (!routePrimer) return NO;
#endif

  self.audioEngine = [[AVAudioEngine alloc] init];

  AVAudioFormat *outputFormat = [self.audioEngine.outputNode outputFormatForBus:0];
  if (![self hasUsableOutputFormat:outputFormat]) {
    NSLog(@"[Elementary] Audio unavailable: invalid output format");
    self.audioEngine = nil;
#if TARGET_OS_SIMULATOR
    [routePrimer stop];
#endif
    return NO;
  }

  AVAudioMixerNode *mixerNode = self.audioEngine.mainMixerNode;

  // Render at a fixed rate and layout, and let the mixer convert to the output
  // route. Samples and slice offsets are in engine frames, so following the
  // hardware rate would change their pitch, and a route change would need a new
  // runtime without the loaded samples or graph.
  const int numOutputChannels = 2;
  AVAudioFormat *engineFormat = [[AVAudioFormat alloc] initStandardFormatWithSampleRate:self.engineSampleRate
                                                                               channels:numOutputChannels];

  // Captured owners release pointer storage when the source node is released.
  auto inputBuffer = std::make_shared<std::vector<const float *>>(numOutputChannels, nullptr);
  auto outputBuffer = std::make_shared<std::vector<float *>>(numOutputChannels, nullptr);

  NSLog(@"[Elementary] Init: engine sampleRate=%.0f, output sampleRate=%.0f (%u channels), IOBufferDuration=%.4fs",
        engineFormat.sampleRate, outputFormat.sampleRate, outputFormat.channelCount, [AVAudioSession sharedInstance].IOBufferDuration);

  AVAudioSourceNode *sourceNode = [[AVAudioSourceNode alloc] initWithRenderBlock:^OSStatus(
          BOOL * _Nonnull isSilence,
          const AudioTimeStamp * _Nonnull timestamp,
          AVAudioFrameCount frameCount,
          AudioBufferList * _Nonnull audioBufferList) {

      UInt32 suppliedBufferCount = audioBufferList->mNumberBuffers;
      UInt32 actualChannels = MIN(suppliedBufferCount, (UInt32)numOutputChannels);

      for (UInt32 channel = 0; channel < suppliedBufferCount; channel++) {
          if (audioBufferList->mBuffers[channel].mData != nullptr) {
              memset(audioBufferList->mBuffers[channel].mData, 0,
                     audioBufferList->mBuffers[channel].mDataByteSize);
          }
      }

      if (actualChannels == 0) return noErr;
      for (UInt32 channel = 0; channel < actualChannels; channel++) {
          const AudioBuffer& buffer = audioBufferList->mBuffers[channel];
          if (buffer.mData == nullptr || buffer.mNumberChannels != 1 ||
              frameCount > buffer.mDataByteSize / sizeof(float)) {
              return noErr;
          }
          (*outputBuffer)[channel] = (float*)buffer.mData;
      }

      // Never wait on, or skip a block because of, the control mutex: Elementary
      // runs control calls alongside process() by design, and a skipped block is
      // an audible pop. Only runtime replacement must exclude this callback, and
      // RealtimeSlot handles that without a lock.
      self->_renderRuntime.withCurrent([&](elem::Runtime<float>& runtime) {
          // Preserve feedback history: every DSP call must use the same block size,
          // even when the host asks for a short remainder or an oversized callback.
          self->_fixedBlockRenderer.render(
              outputBuffer->data(), actualChannels, frameCount,
              [&](float **blockOutput, std::size_t blockChannels, std::size_t blockSize) {
                  runtime.process(inputBuffer->data(), numOutputChannels,
                                  blockOutput, blockChannels, blockSize, nullptr);
              });
      });

      return noErr;
  }];

  [self.audioEngine attachNode:sourceNode];
  [self.audioEngine connect:sourceNode to:mixerNode format:engineFormat];

  int bufferSize = self.requestedBlockSize ? (int)self.requestedBlockSize : [self computeBufferSizeFromSession];
  self.activeBlockSize = bufferSize;
  NSLog(@"[Elementary] Runtime fixed block size: %d frames", bufferSize);
  {
    std::lock_guard<std::mutex> lock(_runtimeMutex);
    auto runtime = std::make_shared<elem::Runtime<float>>(engineFormat.sampleRate, bufferSize);
    elementary::registerSineBank(*runtime);
    [self replaceRuntimeLocked:runtime channels:numOutputChannels blockSize:bufferSize];
  }

  NSError *error = nil;
  if (![self.audioEngine startAndReturnError:&error]) {
#if TARGET_OS_SIMULATOR
    [routePrimer stop];
#endif
    NSLog(@"Error starting audio engine: %@", error.localizedDescription);
    return NO;
  }
#if TARGET_OS_SIMULATOR
  [routePrimer stop];
#endif

  [[NSNotificationCenter defaultCenter] addObserver:self
                                           selector:@selector(handleAudioInterruption:)
                                               name:AVAudioSessionInterruptionNotification
                                             object:[AVAudioSession sharedInstance]];

  [[NSNotificationCenter defaultCenter] addObserver:self
                                           selector:@selector(handleEngineConfigChange:)
                                               name:AVAudioEngineConfigurationChangeNotification
                                             object:self.audioEngine];

  // Event polling is NOT started automatically.
  // Consumers that need el.snapshot / el.meter / el.scope events must
  // explicitly call startEventPolling (or configureEventPolling +
  // startEventPolling) to opt in. This avoids unnecessary JS thread
  // overhead for apps that only use setProperty for real-time updates.

  self.audioEngineInitialized = YES;
  return YES;
}

- (void)startEventPolling {
  if (self.eventPollTimer) return;

  NSUInteger intervalMs = self.eventPollIntervalMs ?: 33; // Default ~30Hz

  dispatch_source_t timer = dispatch_source_create(
    DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_main_queue());

  dispatch_source_set_timer(timer,
    dispatch_time(DISPATCH_TIME_NOW, 0),
    intervalMs * NSEC_PER_MSEC,
    5 * NSEC_PER_MSEC);

  __weak Elementary *weakSelf = self;
  dispatch_source_set_event_handler(timer, ^{
    Elementary *strongSelf = weakSelf;
    if (!strongSelf) return;

    pollRuntimeEvents(strongSelf->_runtimeMutex,
                      [strongSelf] { return strongSelf.runtime; },
                      [strongSelf](std::string const& type, elem::js::Value const& data) {
      NSString *eventType = [NSString stringWithUTF8String:type.c_str()];
      NSMutableDictionary *eventData = [NSMutableDictionary new];
      eventData[@"type"] = eventType;

      if (data.isObject()) {
        auto const& obj = data.getObject();
        for (auto const& [key, val] : obj) {
          NSString *nsKey = [NSString stringWithUTF8String:key.c_str()];
          if (val.isNumber()) {
            eventData[nsKey] = @((double)(elem::js::Number) val);
          } else if (val.isString()) {
            eventData[nsKey] = [NSString stringWithUTF8String:((std::string)(elem::js::String) val).c_str()];
          }
        }
      } else if (data.isNumber()) {
        eventData[@"data"] = @((double)(elem::js::Number) data);
      }

      if (strongSelf->_hasEventListeners) {
        [strongSelf sendEventWithName:@"elementaryEvent" body:eventData];
      } // else: silently discard — no JS listeners yet
    });
  });

  dispatch_resume(timer);
  self.eventPollTimer = timer;
}

- (void)dealloc {
  [[NSNotificationCenter defaultCenter] removeObserver:self];
  if (self.eventPollTimer) {
    dispatch_source_cancel(self.eventPollTimer);
    self.eventPollTimer = nil;
  }
}

/// Swap the runtime with _runtimeMutex held. The audio callback stops seeing
/// the old runtime before it (and the fixed-block carry) is replaced.
- (void)replaceRuntimeLocked:(std::shared_ptr<elem::Runtime<float>>)runtime
                    channels:(NSUInteger)channels
                   blockSize:(int)blockSize {
  _graphReclamation = {};
  _renderRuntime.retire();
  _fixedBlockRenderer.configure(channels, blockSize);
  self.runtime = runtime;
  _renderRuntime.publish(runtime.get());
}

- (void)handleAudioInterruption:(NSNotification *)notification {
  NSDictionary *info = notification.userInfo;
  AVAudioSessionInterruptionType type = (AVAudioSessionInterruptionType)[info[AVAudioSessionInterruptionTypeKey] unsignedIntegerValue];

  __weak Elementary *weakSelf = self;
  dispatch_async(dispatch_get_main_queue(), ^{
    Elementary *strongSelf = weakSelf;
    if (!strongSelf) return;

    if (type == AVAudioSessionInterruptionTypeEnded) {
      NSUInteger options = [info[AVAudioSessionInterruptionOptionKey] unsignedIntegerValue];
      const bool resume = !strongSelf.manualLifecycle && (options & AVAudioSessionInterruptionOptionShouldResume);
      if (!resume) strongSelf.sessionExplicitlyInactive = YES;
      if (strongSelf->_recovery.endInterruption(resume)) {
        [strongSelf resumeAfterAudioChange];
      }
    } else {
      strongSelf->_recovery.beginInterruption();
      strongSelf.audioSessionActive = NO;
      NSLog(@"[Elementary] Audio interrupted");
    }
  });
}

- (void)handleEngineConfigChange:(NSNotification *)notification {
  NSLog(@"[Elementary] Engine configuration changed, stopping engine...");

  // Stop the engine immediately — it's in an inconsistent state after a
  // config change (route/device/format). Attempting to restart synchronously
  // inside this notification causes an RPC deadlock: the audio subsystem is
  // still mid-reconfiguration, so AudioUnitInitialize times out → abort().
  const auto generation = _recovery.beginRouteChange();
  [self.audioEngine stop];

  // Defer restart to let the audio subsystem finish reconfiguring.
  // Debounce back-to-back route notifications with a generation counter so an
  // earlier timer never restarts mid-reconfiguration of a newer change.
  __weak Elementary *weakSelf = self;
  dispatch_async(dispatch_get_main_queue(), ^{
    Elementary *strongSelf = weakSelf;
    if (!strongSelf) return;
    strongSelf.audioSessionActive = NO;
    if (strongSelf.manualLifecycle) strongSelf.sessionExplicitlyInactive = YES;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(200 * NSEC_PER_MSEC)),
                   dispatch_get_main_queue(), ^{
      Elementary *settledSelf = weakSelf;
      if (settledSelf && settledSelf->_recovery.settle(generation) && !settledSelf.manualLifecycle) {
        [settledSelf resumeAfterAudioChange];
      }
    });
  });
}

- (void)resumeAfterAudioChange {
  NSError *error = nil;
  if (![self setAudioSessionActive:YES error:&error]) return;
  AVAudioFormat *newFormat = [self.audioEngine.outputNode outputFormatForBus:0];
  if (![self hasUsableOutputFormat:newFormat] || _recovery.busy() || self.audioEngine.isRunning) return;
  if (![self.audioEngine startAndReturnError:&error]) {
    NSLog(@"[Elementary] Failed to resume engine: %@", error.localizedDescription);
  }
}

+ (BOOL) requiresMainQueueSetup {
  return YES;
}

#pragma mark - Audio Session Configuration

- (BOOL)applySessionCategory:(AVAudioSessionCategory)category
                       mode:(AVAudioSessionMode)mode
                    options:(AVAudioSessionCategoryOptions)options
                      error:(NSError **)error {
  AVAudioSession *session = [AVAudioSession sharedInstance];
  if ([session.category isEqualToString:category] && [session.mode isEqualToString:mode] &&
      session.categoryOptions == options) {
    return YES;
  }
  return [session setCategory:category mode:mode options:options error:error];
}

- (void)requestPreferredBufferDuration {
  AVAudioSession *session = [AVAudioSession sharedInstance];
  const double sessionRate = session.sampleRate;
  if (!std::isfinite(sessionRate) || sessionRate <= 0) return;
  double preferredBufferDuration = self.preferredBufferFrames / sessionRate;
  NSError *bufferError = nil;
  if (![session setPreferredIOBufferDuration:preferredBufferDuration error:&bufferError]) {
    NSLog(@"[Elementary] Using current buffer duration: %@", bufferError.localizedDescription);
  }
}

- (BOOL)setAudioSessionActive:(BOOL)active error:(NSError **)error {
  // Serialize audio session state changes on the main queue to avoid data
  // races between interruption notifications, dispatch_after blocks, and
  // JS-thread exported methods.
  if ([NSThread isMainThread]) {
    if (active && _recovery.busy()) return NO;
    return [self setAudioSessionActiveOnMainThread:active error:error];
  } else {
    __block BOOL result = NO;
    __block NSError *blockError = nil;
    dispatch_sync(dispatch_get_main_queue(), ^{
      if (!active || !self->_recovery.busy()) {
        result = [self setAudioSessionActiveOnMainThread:active error:&blockError];
      }
    });
    if (error && blockError) *error = blockError;
    return result;
  }
}

- (BOOL)setAudioSessionActiveOnMainThread:(BOOL)active error:(NSError **)error {
  // A delayed route restart or interruption must not undo deactivation.
  if (active && self.sessionExplicitlyInactive) return NO;
  if (active && self.manualActivationPending) return NO;
  if (!self.shouldManageAudioSession) return YES;
  // A failed deactivation or a handoff to another session owner leaves the
  // actual state unknown. Always send explicit deactivation requests to iOS.
  if (active && self.audioSessionActive) {
    return YES;
  }

  if (active) {
    NSError *configurationError = nil;
    if (![self applySessionCategory:self.desiredAudioSessionCategory
                              mode:self.desiredAudioSessionMode
                           options:self.desiredAudioSessionOptions
                             error:&configurationError]) {
      if (self.hasExplicitSessionConfiguration) {
        if (error) *error = configurationError;
        return NO;
      }
      NSLog(@"[Elementary] Using current session: %@", configurationError.localizedDescription);
    }

    // The buffer size is our preference, not part of the app's configuration.
    [self requestPreferredBufferDuration];
  }

  BOOL success = [[AVAudioSession sharedInstance] setActive:active error:error];
  if (success) {
    self.audioSessionActive = active;
    _recovery.didSetActive(active);
  }
  return success;
}

- (AVAudioSessionCategory)audioSessionCategoryFromString:(NSString *)category {
  if ([category isEqualToString:@"ambient"]) return AVAudioSessionCategoryAmbient;
  if ([category isEqualToString:@"soloAmbient"]) return AVAudioSessionCategorySoloAmbient;
  if ([category isEqualToString:@"record"]) return AVAudioSessionCategoryRecord;
  if ([category isEqualToString:@"playAndRecord"]) return AVAudioSessionCategoryPlayAndRecord;
  if ([category isEqualToString:@"multiRoute"]) return AVAudioSessionCategoryMultiRoute;
  if ([category isEqualToString:@"playback"]) return AVAudioSessionCategoryPlayback;
  return nil;
}

- (AVAudioSessionMode)audioSessionModeFromString:(NSString *)mode {
  if ([mode isEqualToString:@"voiceChat"]) return AVAudioSessionModeVoiceChat;
  if ([mode isEqualToString:@"videoChat"]) return AVAudioSessionModeVideoChat;
  if ([mode isEqualToString:@"gameChat"]) return AVAudioSessionModeGameChat;
  if ([mode isEqualToString:@"measurement"]) return AVAudioSessionModeMeasurement;
  if ([mode isEqualToString:@"moviePlayback"]) return AVAudioSessionModeMoviePlayback;
  if ([mode isEqualToString:@"spokenAudio"]) return AVAudioSessionModeSpokenAudio;
  if ([mode isEqualToString:@"voicePrompt"]) return AVAudioSessionModeVoicePrompt;
  if ([mode isEqualToString:@"videoRecording"]) return AVAudioSessionModeVideoRecording;
  if ([mode isEqualToString:@"default"]) return AVAudioSessionModeDefault;
  return nil;
}

- (BOOL)parseSessionOptions:(NSArray *)optionsArray result:(AVAudioSessionCategoryOptions *)result {
  AVAudioSessionCategoryOptions options = 0;
  for (NSString *option in optionsArray) {
    if (![option isKindOfClass:NSString.class]) return NO;
    if ([option isEqualToString:@"mixWithOthers"]) {
      options |= AVAudioSessionCategoryOptionMixWithOthers;
    } else if ([option isEqualToString:@"duckOthers"]) {
      options |= AVAudioSessionCategoryOptionDuckOthers;
    } else if ([option isEqualToString:@"defaultToSpeaker"]) {
      options |= AVAudioSessionCategoryOptionDefaultToSpeaker;
    } else if ([option isEqualToString:@"allowBluetoothA2DP"]) {
      options |= AVAudioSessionCategoryOptionAllowBluetoothA2DP;
    } else if ([option isEqualToString:@"allowBluetoothHFP"]) {
      // AVAudioSessionCategoryOptionAllowBluetoothHFP is only available from
      // iOS 18 / Xcode 26+. The underlying value is 0x4 on all iOS versions.
      options |= (AVAudioSessionCategoryOptions)0x4;
    } else if ([option isEqualToString:@"allowAirPlay"]) {
      options |= AVAudioSessionCategoryOptionAllowAirPlay;
    } else if ([option isEqualToString:@"interruptSpokenAudioAndMixWithOthers"]) {
      options |= AVAudioSessionCategoryOptionInterruptSpokenAudioAndMixWithOthers;
    } else {
      return NO;
    }
  }
  *result = options;
  return YES;
}

- (int)computeBufferSizeFromSession {
  AVAudioSession *session = [AVAudioSession sharedInstance];
  double frames = self.engineSampleRate * session.IOBufferDuration;
  return std::isfinite(frames) && frames >= 1 && frames <= 4096 ? (int)std::round(frames) : 512;
}

#ifdef RCT_NEW_ARCH_ENABLED
- (void)activateAudioSession:(RCTPromiseResolveBlock)resolve
                      reject:(RCTPromiseRejectBlock)reject
#else
RCT_EXPORT_METHOD(activateAudioSession:(RCTPromiseResolveBlock)resolve
                  rejecter:(RCTPromiseRejectBlock)reject)
#endif
{
  dispatch_async(dispatch_get_main_queue(), ^{
    self.manualActivationPending = NO;
    self.sessionExplicitlyInactive = NO;
    NSError *error = nil;
    if (![self setAudioSessionActive:YES error:&error]) {
      self.sessionExplicitlyInactive = YES;
      reject(@"E_AUDIO_SESSION", @"Failed to activate audio session", error);
      return;
    }
    // Reactivating the session does not restart a previously stopped engine.
    if (self.audioEngineInitialized && self.audioEngine != nil && !self.audioEngine.isRunning) {
      NSError *engineError = nil;
      if (![self.audioEngine startAndReturnError:&engineError]) {
        reject(@"E_AUDIO_ENGINE", @"Failed to restart the audio engine", engineError);
        return;
      }
    }
    resolve(@(YES));
  });
}

#ifdef RCT_NEW_ARCH_ENABLED
- (void)deactivateAudioSession:(RCTPromiseResolveBlock)resolve
                        reject:(RCTPromiseRejectBlock)reject
#else
RCT_EXPORT_METHOD(deactivateAudioSession:(RCTPromiseResolveBlock)resolve
                  rejecter:(RCTPromiseRejectBlock)reject)
#endif
{
  dispatch_async(dispatch_get_main_queue(), ^{
    self.sessionExplicitlyInactive = YES;
    [self.audioEngine pause];
    NSError *error = nil;
    if (![self setAudioSessionActive:NO error:&error]) {
      self.audioSessionActive = NO;
      reject(@"E_AUDIO_SESSION", @"Failed to deactivate audio session", error);
      return;
    }
    resolve(@(YES));
  });
}

#ifdef RCT_NEW_ARCH_ENABLED
- (void)configureAudioSession:(NSString *)category
                         mode:(NSString *)mode
                      options:(NSArray *)options
                    lifecycle:(NSString *)lifecycle
                        focus:(NSString *)focus
                        usage:(NSString *)usage
                      content:(NSString *)content
                      ducking:(NSString *)ducking
                      resolve:(RCTPromiseResolveBlock)resolve
                       reject:(RCTPromiseRejectBlock)reject
#else
RCT_EXPORT_METHOD(configureAudioSession:(NSString *)category
                  mode:(NSString *)mode
                  options:(NSArray *)options
                  lifecycle:(NSString *)lifecycle
                  focus:(NSString *)focus
                  usage:(NSString *)usage
                  content:(NSString *)content
                  ducking:(NSString *)ducking
                  resolver:(RCTPromiseResolveBlock)resolve
                  rejecter:(RCTPromiseRejectBlock)reject)
#endif
{
  dispatch_async(dispatch_get_main_queue(), ^{
    BOOL manual = [lifecycle isEqualToString:@"manual"];
    if (!manual && ![lifecycle isEqualToString:@"automatic"]) {
      reject(@"E_AUDIO_SESSION", @"Unknown lifecycle", nil);
      return;
    }
    AVAudioSessionCategory requestedCategory = [self audioSessionCategoryFromString:category];
    AVAudioSessionMode requestedMode = [self audioSessionModeFromString:mode];
    AVAudioSessionCategoryOptions requestedOptions = 0;
    if (!requestedCategory || !requestedMode || ![self parseSessionOptions:options result:&requestedOptions]) {
      reject(@"E_AUDIO_SESSION", @"Unknown audio session category, mode or option", nil);
      return;
    }

    // Ask iOS before replacing the last accepted configuration. Activation stays lazy.
    NSError *error = nil;
    if (![self applySessionCategory:requestedCategory mode:requestedMode options:requestedOptions error:&error]) {
      reject(@"E_AUDIO_SESSION", error.localizedDescription ?: @"Failed to configure audio session", error);
      return;
    }
    self.shouldManageAudioSession = YES;
    self.hasExplicitSessionConfiguration = YES;
    self.manualLifecycle = manual;
    // Changing back to automatic may lift the startup gate, never an explicit stop.
    self.manualActivationPending = manual && !self.audioSessionActive;
    self.desiredAudioSessionCategory = requestedCategory;
    self.desiredAudioSessionMode = requestedMode;
    self.desiredAudioSessionOptions = requestedOptions;
    if (self.audioSessionActive) [self requestPreferredBufferDuration];
    resolve(nil);
  });
}

#ifdef RCT_NEW_ARCH_ENABLED
- (void)disableAudioSessionManagement
#else
RCT_EXPORT_METHOD(disableAudioSessionManagement)
#endif
{
  dispatch_async(dispatch_get_main_queue(), ^{
    self.shouldManageAudioSession = NO;
    self.manualLifecycle = YES;
    self.manualActivationPending = !self.audioEngineInitialized;
    self.audioSessionActive = NO;
  });
}

#ifdef RCT_NEW_ARCH_ENABLED
- (void)configureEngine:(double)sampleRate blockSize:(double)blockSize preferredBufferFrames:(double)preferredBufferFrames
                resolve:(RCTPromiseResolveBlock)resolve reject:(RCTPromiseRejectBlock)reject
#else
RCT_EXPORT_METHOD(configureEngine:(double)sampleRate blockSize:(double)blockSize preferredBufferFrames:(double)preferredBufferFrames
                  resolver:(RCTPromiseResolveBlock)resolve rejecter:(RCTPromiseRejectBlock)reject)
#endif
{
  dispatch_async(dispatch_get_main_queue(), ^{
    if (self.audioEngineInitialized || self.audioSessionActive) {
      reject(@"E_ENGINE_STARTED", @"Configure before first use", nil);
      return;
    }
    auto validFrames = [](double n) { return n >= 32 && n <= 4096 && std::floor(n) == n; };
    if ((sampleRate != 44100 && sampleRate != 48000) || (blockSize && !validFrames(blockSize)) || !validFrames(preferredBufferFrames)) {
      reject(@"E_ENGINE_CONFIG", @"Invalid engine settings", nil);
      return;
    }
    self.engineSampleRate = (NSUInteger)sampleRate;
    self.requestedBlockSize = (NSUInteger)blockSize;
    self.preferredBufferFrames = (NSUInteger)preferredBufferFrames;
    resolve(nil);
  });
}

#ifdef RCT_NEW_ARCH_ENABLED
- (void)getEngineInfo:(RCTPromiseResolveBlock)resolve reject:(RCTPromiseRejectBlock)reject
#else
RCT_EXPORT_METHOD(getEngineInfo:(RCTPromiseResolveBlock)resolve rejecter:(RCTPromiseRejectBlock)reject)
#endif
{
  dispatch_async(dispatch_get_main_queue(), ^{
    AVAudioSession *session = [AVAudioSession sharedInstance];
    double rate = self.audioEngineInitialized ? session.sampleRate : 0;
    if (!std::isfinite(rate) || rate < 0) rate = 0;
    double frames = rate * session.IOBufferDuration;
    resolve(@{@"sampleRate": @(self.engineSampleRate),
              @"blockSize": @(self.audioEngineInitialized ? self.activeBlockSize : self.requestedBlockSize),
              @"preferredBufferFrames": @(self.preferredBufferFrames),
              @"outputSampleRate": @(rate),
              @"outputBufferFrames": @(std::isfinite(frames) ? std::round(frames) : 0),
              @"runtimeReady": @(self.audioEngineInitialized),
              @"engineRunning": @(self.audioEngine.isRunning)});
  });
}

#pragma mark - Diagnostics

RCT_EXPORT_METHOD(getAudioInfo:(RCTPromiseResolveBlock)resolve
                      rejecter:(RCTPromiseRejectBlock)reject)
{
  // Diagnostics must not realize a cold AVAudioEngine during navigation/import.
  dispatch_async(dispatch_get_main_queue(), ^{
    if (!self.audioEngineInitialized || self.audioEngine == nil) {
      resolve(@{@"channels": @0, @"sampleRate": @0,
                @"engineRunning": @NO, @"runtimeReady": @NO});
      return;
    }
    AVAudioFormat *format = [self.audioEngine.outputNode outputFormatForBus:0];
    BOOL runtimeReady;
    {
      std::lock_guard<std::mutex> lock(_runtimeMutex);
      runtimeReady = self.runtime != nullptr;
    }
    resolve(@{
      @"channels": @(format.channelCount),
      @"sampleRate": @(self.engineSampleRate),
      @"outputSampleRate": @(format.sampleRate),
      @"engineRunning": @(self.audioEngine.isRunning),
      @"runtimeReady": @(runtimeReady),
    });
  });
}

#pragma mark - React Native Methods

#ifdef RCT_NEW_ARCH_ENABLED
- (void)applyInstructions:(NSString *)message
#else
RCT_EXPORT_METHOD(applyInstructions:(NSString *)message)
#endif
{
  void (^apply)(void) = ^{
    try {
      auto parsed = elem::js::parseJSON([message UTF8String]);
      if (parsed.isArray()) {
        std::lock_guard<std::mutex> lock(self->_runtimeMutex);
        if (self.runtime != nullptr) self->_graphReclamation.apply(*self.runtime, parsed.getArray());
      }
    } catch (const std::exception& error) {
      NSLog(@"[Elementary] Invalid instructions: %s", error.what());
    }
  };
  if (self.audioEngineInitialized) {
    apply();
    return;
  }
  dispatch_async(dispatch_get_main_queue(), ^{
    if ([self initializeAudioEngineIfNeeded]) apply();
  });
}

#ifdef RCT_NEW_ARCH_ENABLED
- (void)collectGarbage:(double)expectedBatches
               resolve:(RCTPromiseResolveBlock)resolve
                reject:(RCTPromiseRejectBlock)reject
#else
RCT_EXPORT_METHOD(collectGarbage:(double)expectedBatches
                  resolver:(RCTPromiseResolveBlock)resolve
                  rejecter:(RCTPromiseRejectBlock)reject)
#endif
{
  // Device starts and route recovery run on main. Retire the slot to drain
  // any last callback without resetting the fixed-block renderer's carry.
  dispatch_async(dispatch_get_main_queue(), ^{
    std::optional<std::set<elem::NodeId>> ids;
    if (self.sessionExplicitlyInactive && !self.audioEngine.isRunning && !self->_recovery.busy()) {
      try {
        std::lock_guard<std::mutex> lock(self->_runtimeMutex);
        if (auto runtime = self.runtime) {
          self->_renderRuntime.retire();
          try {
            ids = self->_graphReclamation.collect(*runtime, expectedBatches);
          } catch (...) {
            self->_renderRuntime.publish(runtime.get());
            throw;
          }
          self->_renderRuntime.publish(runtime.get());
        }
      } catch (const std::exception& error) {
        reject(@"E_GC_FAILED", [NSString stringWithUTF8String:error.what()], nil);
        return;
      }
    }
    if (!ids) {
      reject(@"E_GC_UNAVAILABLE", @"Expected a stopped engine and matching renderer batches", nil);
      return;
    }
    NSMutableArray *result = [NSMutableArray arrayWithCapacity:ids->size()];
    for (auto id : *ids) [result addObject:@(id)];
    resolve(result);
  });
}

#ifdef RCT_NEW_ARCH_ENABLED
- (void)setProperty:(double)nodeHash key:(NSString *)key value:(double)value
#else
RCT_EXPORT_METHOD(setProperty:(double)nodeHash key:(NSString *)key value:(double)value)
#endif
{
  // Fast path: engine already initialized — update synchronously.
  if (self.audioEngineInitialized) {
    elem::js::Array instruction;
    instruction.push_back((double)3);
    instruction.push_back(nodeHash);
    instruction.push_back(std::string([key UTF8String]));
    instruction.push_back(value);

    elem::js::Array batch;
    batch.push_back(instruction);

    {
      std::lock_guard<std::mutex> lock(_runtimeMutex);
      if (self.runtime != nullptr) self.runtime->applyInstructions(batch);
    }
    return;
  }

  // Preserve ordering with an already queued first render, but never create
  // the engine just to update a node that doesn't exist yet.
  dispatch_async(dispatch_get_main_queue(), ^{
    if (!self.audioEngineInitialized) return;

    // Native integrations apply renderer instruction batches via Runtime::applyInstructions:
    // https://www.elementary.audio/docs/guides/Native_Integrations#applyinstructions
    // The SET_PROPERTY opcode (3) comes from Elementary's Runtime.h.
    elem::js::Array instruction;
    instruction.push_back((double)3);
    instruction.push_back(nodeHash);
    instruction.push_back(std::string([key UTF8String]));
    instruction.push_back(value);

    elem::js::Array batch;
    batch.push_back(instruction);

    {
      std::lock_guard<std::mutex> lock(self->_runtimeMutex);
      if (self.runtime != nullptr) self.runtime->applyInstructions(batch);
    }
  });
}

#ifdef RCT_NEW_ARCH_ENABLED
- (void)getSampleRate:(RCTPromiseResolveBlock)resolve
               reject:(RCTPromiseRejectBlock)reject
#else
RCT_EXPORT_METHOD(getSampleRate:(RCTPromiseResolveBlock)resolve
                  rejecter:(RCTPromiseRejectBlock)reject)
#endif
{
  dispatch_async(dispatch_get_main_queue(), ^{ resolve(@(self.engineSampleRate)); });
}

#ifdef RCT_NEW_ARCH_ENABLED
- (void)loadAudioResource:(NSString *)key
                 filePath:(NSString *)filePath
                  channel:(double)channel
                  resolve:(RCTPromiseResolveBlock)resolve
                   reject:(RCTPromiseRejectBlock)reject
#else
RCT_EXPORT_METHOD(loadAudioResource:(NSString *)key
                           filePath:(NSString *)filePath
                            channel:(double)channel
                           resolver:(RCTPromiseResolveBlock)resolve
                           rejecter:(RCTPromiseRejectBlock)reject)
#endif
{
  if (!std::isfinite(channel) || channel < -1 || channel > INT32_MAX || std::floor(channel) != channel) {
    reject(@"E_LOAD_FAILED", @"Invalid channel", nil);
    return;
  }
  [self loadResource:key filePath:filePath channel:(int)channel resolve:resolve reject:reject];
}

#ifdef RCT_NEW_ARCH_ENABLED
- (void)loadAudioResourceForReadback:(NSString *)key filePath:(NSString *)filePath
                           resolve:(RCTPromiseResolveBlock)resolve reject:(RCTPromiseRejectBlock)reject
#else
RCT_EXPORT_METHOD(loadAudioResourceForReadback:(NSString *)key filePath:(NSString *)filePath
                  resolver:(RCTPromiseResolveBlock)resolve rejecter:(RCTPromiseRejectBlock)reject)
#endif
{
  const char *keyUTF8 = [key UTF8String];
  const char *filePathUTF8 = [filePath UTF8String];
  if (keyUTF8 == nullptr || filePathUTF8 == nullptr) {
    reject(@"E_LOAD_FAILED", @"Invalid key or filePath", nil);
    return;
  }
  std::string keyStr = keyUTF8;
  std::string filePathStr = filePathUTF8;

  // Sampler import only needs bounded PCM readback. Do not cold-start
  // AVAudioEngine here: document-picker/system UI sounds can have AudioToolbox
  // in the middle of starting IO, and touching AVAudioEngine.outputNode during
  // that window can abort the process via AURemoteIO RPC timeout.
  dispatch_async(dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
    elementary::AudioLoadResult result = elementary::AudioResourceLoader::loadFile(keyStr, filePathStr, true);

    if (!result.success) {
      reject(@"E_LOAD_FAILED", [NSString stringWithUTF8String:result.error.c_str()], nil);
      return;
    }

    NSDictionary *info = @{
      @"key": key,
      @"channels": @(result.info.channels),
      @"sampleCount": @(result.info.sampleCount),
      @"sampleRate": @(result.info.sampleRate),
      @"durationMs": @(result.info.durationMs)
    };

    self->_pcmReadback.put(keyStr, std::move(result));
    resolve(info);
  });
}

- (void)loadResource:(NSString *)key filePath:(NSString *)filePath channel:(int)channel
            resolve:(RCTPromiseResolveBlock)resolve reject:(RCTPromiseRejectBlock)reject
{
  [self dispatchMainWithEngineInit:^{
    dispatch_async(dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
      std::string keyStr = [key UTF8String];
      std::string filePathStr = [filePath UTF8String];

      elementary::AudioLoadResult result = elementary::AudioResourceLoader::loadFile(keyStr, filePathStr, false, (uint32_t)self.engineSampleRate, channel);

      if (!result.success) {
        reject(@"E_LOAD_FAILED", [NSString stringWithUTF8String:result.error.c_str()], nil);
        return;
      }

      auto resource = result.makePlaybackResource();
      bool runtimeReady;
      bool added = false;
      {
        std::lock_guard<std::mutex> lock(self->_runtimeMutex);
        runtimeReady = self.runtime != nullptr;
        if (runtimeReady) {
          added = self.runtime->addSharedResource(keyStr, std::move(resource));
        }
      }

      if (!runtimeReady) {
        reject(@"E_RUNTIME_NOT_INITIALIZED", @"Audio runtime not initialized", nil);
        return;
      }
      if (!added) {
        reject(@"E_KEY_EXISTS", [NSString stringWithFormat:@"Resource with key '%@' already exists", key], nil);
        return;
      }

      NSDictionary *info = @{
        @"key": key,
        @"channels": @(result.info.channels),
        @"sampleCount": @(result.info.sampleCount),
        @"sampleRate": @(result.info.sampleRate),
        @"durationMs": @(result.info.durationMs)
      };

      @synchronized(self.loadedResources) {
        [self.loadedResources addObject:key];
      }
      resolve(info);
    });
  } reject:reject];
}

#ifdef RCT_NEW_ARCH_ENABLED
- (void)readAudioResourcePCM:(NSString *)key startFrame:(double)startFrame frameCount:(double)frameCount
                    resolve:(RCTPromiseResolveBlock)resolve reject:(RCTPromiseRejectBlock)reject
#else
RCT_EXPORT_METHOD(readAudioResourcePCM:(NSString *)key startFrame:(double)startFrame frameCount:(double)frameCount
                  resolver:(RCTPromiseResolveBlock)resolve rejecter:(RCTPromiseRejectBlock)reject)
#endif
{
  const char *keyUTF8 = [key UTF8String];
  if (keyUTF8 == nullptr) {
    reject(@"E_PCM_READ", @"Invalid key", nil);
    return;
  }
  std::string keyStr = keyUTF8;
  dispatch_async(dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
    try {
      auto pcm = self->_pcmReadback.read(keyStr, startFrame, frameCount);
      NSMutableArray *samples = [NSMutableArray arrayWithCapacity:pcm.size()];
      for (float value : pcm) [samples addObject:@(value)];
      resolve(samples);
    } catch (const std::exception& error) {
      reject(@"E_PCM_READ", [NSString stringWithUTF8String:error.what()], nil);
    }
  });
}

#ifdef RCT_NEW_ARCH_ENABLED
- (void)unloadAudioResource:(NSString *)key
                    resolve:(RCTPromiseResolveBlock)resolve
                     reject:(RCTPromiseRejectBlock)reject
#else
RCT_EXPORT_METHOD(unloadAudioResource:(NSString *)key
                             resolver:(RCTPromiseResolveBlock)resolve
                             rejecter:(RCTPromiseRejectBlock)reject)
#endif
{
  const char *keyUTF8 = [key UTF8String];
  if (keyUTF8 == nullptr) {
    resolve(@(NO));
    return;
  }
  // Readback-only decoder loads do not start AVAudioEngine, so always clear
  // that cache before deciding whether a live runtime exists.
  BOOL removedReadback = self->_pcmReadback.erase(keyUTF8);

  // unloadAudioResource does not require the audio engine to be running.
  // If the engine was never initialized, only the readback cache can own it.
  if (!self.audioEngineInitialized) {
    resolve(@(removedReadback));
    return;
  }

  // AVAudioEngine.outputNode must be accessed on the main thread to avoid
  // an RPC timeout in AURemoteIO::Cleanup when called from a background queue.
  dispatch_async(dispatch_get_main_queue(), ^{

    BOOL found = NO;
    @synchronized(self.loadedResources) {
      if ([self.loadedResources containsObject:key]) {
        [self.loadedResources removeObject:key];
        found = YES;
      }
    }

    if (found) {
      {
        std::lock_guard<std::mutex> lock(self->_runtimeMutex);
        if (self.runtime != nullptr) self.runtime->removeSharedResource([key UTF8String]);
      }
    }

    resolve(@(found || removedReadback));
  });
}

#ifdef RCT_NEW_ARCH_ENABLED
- (void)getDocumentsDirectory:(RCTPromiseResolveBlock)resolve
                       reject:(RCTPromiseRejectBlock)reject
#else
RCT_EXPORT_METHOD(getDocumentsDirectory:(RCTPromiseResolveBlock)resolve
                               rejecter:(RCTPromiseRejectBlock)reject)
#endif
{
  NSArray *paths = NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES);
  NSString *documentsDirectory = [paths firstObject];
  resolve(documentsDirectory);
}

#ifdef RCT_NEW_ARCH_ENABLED
- (void)getBundlePath:(RCTPromiseResolveBlock)resolve
               reject:(RCTPromiseRejectBlock)reject
#else
RCT_EXPORT_METHOD(getBundlePath:(RCTPromiseResolveBlock)resolve
                       rejecter:(RCTPromiseRejectBlock)reject)
#endif
{
  NSString *bundlePath = [[NSBundle mainBundle] resourcePath];
  resolve(bundlePath);
}

#pragma mark - Event Polling Control

#ifdef RCT_NEW_ARCH_ENABLED
- (void)startEventPolling:(RCTPromiseResolveBlock)resolve
                  reject:(RCTPromiseRejectBlock)reject
#else
RCT_EXPORT_METHOD(startEventPolling:(RCTPromiseResolveBlock)resolve
                        rejecter:(RCTPromiseRejectBlock)reject)
#endif
{
  [self startEventPolling];
  resolve(@YES);
}

#ifdef RCT_NEW_ARCH_ENABLED
- (void)stopEventPolling:(RCTPromiseResolveBlock)resolve
                 reject:(RCTPromiseRejectBlock)reject
#else
RCT_EXPORT_METHOD(stopEventPolling:(RCTPromiseResolveBlock)resolve
                       rejecter:(RCTPromiseRejectBlock)reject)
#endif
{
  if (self.eventPollTimer) {
    dispatch_source_cancel(self.eventPollTimer);
    self.eventPollTimer = nil;
  }
  resolve(@YES);
}

#ifdef RCT_NEW_ARCH_ENABLED
- (void)configureEventPolling:(double)intervalMs
                      resolve:(RCTPromiseResolveBlock)resolve
                       reject:(RCTPromiseRejectBlock)reject
#else
RCT_EXPORT_METHOD(configureEventPolling:(double)intervalMs
                        resolve:(RCTPromiseResolveBlock)resolve
                         rejecter:(RCTPromiseRejectBlock)reject)
#endif
{
  self.eventPollIntervalMs = (NSUInteger)fmax(10.0, fmin(1000.0, intervalMs));
  // If already running, restart with new interval
  if (self.eventPollTimer) {
    dispatch_source_cancel(self.eventPollTimer);
    self.eventPollTimer = nil;
    [self startEventPolling];
  }
  resolve(@YES);
}

#pragma mark - RCTEventEmitter

- (NSArray<NSString *> *)supportedEvents
{
  return @[@"AudioPlaybackFinished", @"elementaryEvent"];
}

// Listener tracking works on both old and new arch.
// RCTEventEmitter.sendEventWithName: logs a "no listeners" warning when
// _listenerCount == 0. Our override suppresses it, and the poll timer
// also gates on _hasEventListeners to avoid needless work.
- (void)addListener:(NSString *)eventName {
  [super addListener:eventName];
  _listenerCount++;
  _hasEventListeners = YES;
}
- (void)removeListeners:(double)count {
  [super removeListeners:count];
  _listenerCount -= (int)count;
  if (_listenerCount <= 0) {
    _listenerCount = 0;
    _hasEventListeners = NO;
  }
}

// Suppress "Sending event with no listeners registered" warning.
// Events are guarded by _hasEventListeners in startEventPolling so this
// should rarely be called without listeners, but during app startup the
// processQueuedEvents timer can fire before JS has subscribed.
- (void)sendEventWithName:(NSString *)eventName body:(id)body {
  if (!_hasEventListeners) return; // silently discard
  [super sendEventWithName:eventName body:body];
}

#ifdef RCT_NEW_ARCH_ENABLED
- (std::shared_ptr<facebook::react::TurboModule>)getTurboModule:
    (const facebook::react::ObjCTurboModule::InitParams &)params
{
    return std::make_shared<facebook::react::NativeElementarySpecJSI>(params);
}
#endif

@end

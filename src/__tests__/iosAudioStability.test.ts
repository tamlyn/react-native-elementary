import fs from 'node:fs';
import path from 'node:path';

const source = fs.readFileSync(
  path.resolve(__dirname, '../../ios/Elementary.mm'),
  'utf8'
);

it('checks the output format before connecting or restarting the engine', () => {
  expect(source).toContain('std::isfinite(format.sampleRate)');
  const initializer = source.slice(
    source.indexOf('- (BOOL)initializeAudioEngineIfNeeded'),
    source.indexOf('- (void)startEventPolling')
  );
  expect(
    initializer.indexOf('hasUsableOutputFormat:outputFormat')
  ).toBeLessThan(initializer.indexOf('connect:sourceNode'));
  const route = source.slice(
    source.indexOf('- (void)handleEngineConfigChange:')
  );
  const guard = route.indexOf('hasUsableOutputFormat:newFormat');
  expect(guard).toBeGreaterThanOrEqual(0);
  expect(guard).toBeLessThan(route.indexOf('startAndReturnError'));
});

it('leaves manual recovery to the app and honors the iOS resume hint', () => {
  const interruption = source.slice(
    source.indexOf('- (void)handleAudioInterruption:'),
    source.indexOf('- (void)handleEngineConfigChange:')
  );
  expect(interruption).toMatch(
    /!strongSelf.manualLifecycle && \(options & AVAudioSessionInterruptionOptionShouldResume\)[\s\S]*if \(!resume\) strongSelf.sessionExplicitlyInactive = YES;[\s\S]*endInterruption\(resume\)/
  );
  const route = source.slice(
    source.indexOf('- (void)handleEngineConfigChange:')
  );
  expect(route).toContain(
    'if (strongSelf.manualLifecycle) strongSelf.sessionExplicitlyInactive = YES;'
  );
  expect(route).toContain('settle(generation) && !settledSelf.manualLifecycle');
});

it('keeps the manual startup gate separate from an explicit stop', () => {
  const configure = source.slice(
    source.indexOf('- (void)configureAudioSession:'),
    source.indexOf('#pragma mark - Diagnostics')
  );
  expect(configure).toContain(
    'self.manualActivationPending = manual && !self.audioSessionActive;'
  );
  expect(configure).not.toContain('self.sessionExplicitlyInactive =');
  expect(source).toContain(
    'if (active && self.manualActivationPending) return NO;'
  );
  expect(source).toMatch(
    /manualActivationPending = NO;\s*self.sessionExplicitlyInactive = NO;/
  );
});

it('only falls back to the current session for implicit defaults', () => {
  expect(source).toContain(
    'desiredAudioSessionOptions = AVAudioSessionCategoryOptionMixWithOthers;'
  );
  const session = source.slice(
    source.indexOf('- (BOOL)setAudioSessionActiveOnMainThread:'),
    source.indexOf('- (AVAudioSessionCategory)audioSessionCategoryFromString:')
  );
  expect(session).toMatch(
    /error:&configurationError\]\) \{\s*if \(self.hasExplicitSessionConfiguration\) \{[^}]*\*error = configurationError;\s*return NO;\s*\}\s*NSLog\(@"\[Elementary\] Using current session:[\s\S]*setActive:active error:error/
  );
  expect(session).toContain('active && self.sessionExplicitlyInactive');
});

it('rejects failed changes before replacing the last accepted configuration', () => {
  const configure = source.slice(
    source.indexOf('- (void)configureAudioSession:'),
    source.indexOf('- (void)disableAudioSessionManagement')
  );
  expect(configure).toMatch(
    /applySessionCategory:requestedCategory[^}]*reject\(@"E_AUDIO_SESSION"[^}]*return;\s*\}\s*self.shouldManageAudioSession = YES;\s*self.hasExplicitSessionConfiguration = YES;/
  );
  expect(configure).toContain(
    'self.desiredAudioSessionOptions = requestedOptions;'
  );
  expect(configure).not.toContain('setActive:');
  expect(configure).toContain(
    'if (self.audioSessionActive) [self requestPreferredBufferDuration]'
  );
});

it('never skips deactivation after a failed request or ownership handoff', () => {
  const transition = source.slice(
    source.indexOf('- (BOOL)setAudioSessionActiveOnMainThread:'),
    source.indexOf('- (AVAudioSessionCategory)audioSessionCategoryFromString:')
  );
  expect(transition).not.toContain('self.audioSessionActive == active');
  expect(transition).toMatch(
    /if \(active && self.audioSessionActive\)[\s\S]*setActive:active error:error/
  );
});

it('restarts a stopped engine on reactivation without a cold start', () => {
  const activate = source.slice(
    source.indexOf('- (void)activateAudioSession:'),
    source.indexOf('- (void)deactivateAudioSession:')
  );
  expect(activate).toMatch(
    /dispatch_async[\s\S]*sessionExplicitlyInactive = NO;[\s\S]*setAudioSessionActive:YES[\s\S]*!self.audioEngine.isRunning/
  );
  expect(source).toMatch(
    /sessionExplicitlyInactive = YES;\s*\[self.audioEngine pause\];[\s\S]*setAudioSessionActive:NO/
  );
  expect(activate).toContain('startAndReturnError:&engineError');
  expect(activate).not.toContain('initializeAudioEngineIfNeeded');
});

it('queues cold property updates behind a pending render without starting the engine', () => {
  const property = source.slice(
    source.indexOf('- (void)setProperty:'),
    source.indexOf('- (void)getSampleRate:')
  );
  expect(property).not.toContain('initializeAudioEngineIfNeeded');
  expect(property).toMatch(
    /dispatch_async[\s\S]*if \(!self.audioEngineInitialized\) return;/
  );
});

it('does not initialize the audio engine to report diagnostics', () => {
  const diagnostics = source.slice(
    source.indexOf('RCT_EXPORT_METHOD(getAudioInfo:'),
    source.indexOf('#pragma mark - React Native Methods')
  );
  expect(diagnostics).not.toContain('dispatchMainWithEngineInit');
  expect(diagnostics).toContain('if (!self.audioEngineInitialized');
  expect(diagnostics).toContain('@"runtimeReady": @NO');
});

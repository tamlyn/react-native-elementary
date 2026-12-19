import fs from 'node:fs';
import path from 'node:path';

const source = fs.readFileSync(
  path.resolve(__dirname, '../../ios/Elementary.mm'),
  'utf8'
);

it('rejects invalid output formats before connecting or replacing the runtime', () => {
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
  expect(route.indexOf('hasUsableOutputFormat:newFormat')).toBeLessThan(
    route.indexOf('strongSelf.runtime =')
  );
});

it('falls back to the current session at startup and after route changes', () => {
  expect(source).toContain(
    'desiredAudioSessionOptions = AVAudioSessionCategoryOptionMixWithOthers;'
  );
  const session = source.slice(
    source.indexOf('- (BOOL)setAudioSessionActiveOnMainThread:'),
    source.indexOf('- (AVAudioSessionCategory)audioSessionCategoryFromString:')
  );
  expect(session).toMatch(
    /configureAudioSessionWithError:&configurationError[^}]*\}\s*BOOL success = .*setActive:active error:error/
  );
  expect(session).toContain('active && self.sessionExplicitlyInactive');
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

it('does not initialize the audio engine to report diagnostics', () => {
  const diagnostics = source.slice(
    source.indexOf('RCT_EXPORT_METHOD(getAudioInfo:'),
    source.indexOf('#pragma mark - React Native Methods')
  );
  expect(diagnostics).not.toContain('dispatchMainWithEngineInit');
  expect(diagnostics).toContain('if (!self.audioEngineInitialized');
  expect(diagnostics).toContain('@"runtimeReady": @NO');
});

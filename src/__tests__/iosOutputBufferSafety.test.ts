import fs from 'node:fs';
import path from 'node:path';

const source = fs.readFileSync(
  path.resolve(__dirname, '../../ios/Elementary.mm'),
  'utf8'
);

describe('iOS render buffer safety', () => {
  it('only gives Elementary the output buffers supplied to the render callback', () => {
    expect(source).not.toContain(
      'for (UInt8 channel = 0; channel < numOutputChannels; channel++)'
    );
    expect(source).toContain(
      'MIN(suppliedBufferCount, (UInt32)numOutputChannels)'
    );
    expect(source).toContain(
      'outputBuffer->data(), actualChannels, frameCount'
    );
    expect(source).toContain(
      'frameCount > buffer.mDataByteSize / sizeof(float)'
    );
    expect(source).toContain('blockOutput, blockChannels, blockSize, nullptr');
  });

  it('keeps every replaceable runtime pointer access behind the mutex', () => {
    const method = (start: string, end: string) =>
      source.slice(
        source.indexOf(start),
        source.indexOf(end, source.indexOf(start))
      );
    const methods = [
      method(
        'RCT_EXPORT_METHOD(getAudioInfo:',
        '#pragma mark - React Native Methods'
      ),
      method('- (void)setProperty:', '- (void)getSampleRate:'),
      method('- (void)loadAudioResource:', '- (void)unloadAudioResource:'),
      method('- (void)unloadAudioResource:', '- (void)getDocumentsDirectory:'),
    ];

    expect(source).not.toContain(
      'self.audioEngineInitialized && self.runtime != nullptr'
    );
    expect(source).not.toContain(
      'initializeAudioEngineIfNeeded] || self.runtime == nullptr'
    );
    for (const body of methods) {
      expect(
        body.indexOf('std::lock_guard<std::mutex>')
      ).toBeGreaterThanOrEqual(0);
      expect(body.indexOf('self.runtime')).toBeGreaterThan(
        body.indexOf('std::lock_guard<std::mutex>')
      );
    }
  });

  it('renders without taking the control mutex on either platform', () => {
    const render = source.slice(
      source.indexOf('initWithRenderBlock:'),
      source.indexOf('[self.audioEngine attachNode:sourceNode]')
    );
    expect(render).toContain('_renderRuntime.withCurrent(');
    expect(render).not.toMatch(/_runtimeMutex|try_to_lock|self\.runtime/);
    const android = fs.readFileSync(
      path.resolve(__dirname, '../../cpp/audioengine.h'),
      'utf8'
    );
    const process = android.slice(android.indexOf('void process('));
    expect(process).toContain('fixedBlockRenderer.render(');
    expect(process).not.toMatch(/runtimeMutex|try_to_lock|scratchData.resize/);
  });

  it('keeps the graph and sample bank across route changes', () => {
    expect(source).toMatch(
      /Runtime fixed block size[\s\S]*?lock\(_runtimeMutex\);[\s\S]*?registerSineBank\(\*runtime\);\s*\[self replaceRuntimeLocked:runtime/
    );
    expect(source).toMatch(
      /dispatch_source_set_event_handler[\s\S]*?pollRuntimeEvents\(strongSelf->_runtimeMutex,[\s\S]*?return strongSelf\.runtime;/
    );

    const initializerStart = source.indexOf(
      '- (BOOL)initializeAudioEngineIfNeeded'
    );
    const initializerEnd = source.indexOf(
      '- (void)startEventPolling',
      initializerStart
    );
    const initializer = source.slice(initializerStart, initializerEnd);
    const initialRuntime = initializer.indexOf(
      '[self replaceRuntimeLocked:runtime'
    );
    const initialEngineStart = initializer.indexOf('startAndReturnError');
    expect(source).toMatch(
      /_renderRuntime\.retire\(\);\s*_fixedBlockRenderer\.configure\(channels, blockSize\);\s*self\.runtime = runtime;\s*_renderRuntime\.publish\(runtime\.get\(\)\);/
    );
    expect(initialRuntime).toBeGreaterThanOrEqual(0);
    expect(initialEngineStart).toBeGreaterThanOrEqual(0);
    expect(initialRuntime).toBeLessThan(initialEngineStart);

    const handlerStart = source.indexOf('- (void)handleEngineConfigChange:');
    const handlerEnd = source.indexOf(
      '+ (BOOL) requiresMainQueueSetup',
      handlerStart
    );
    const handler = source.slice(handlerStart, handlerEnd);
    expect(initializer).toContain('engineFormat.sampleRate, bufferSize');
    expect(handler).toContain('startAndReturnError');
    expect(handler).not.toMatch(/replaceRuntimeLocked|std::make_shared/);
  });
});

import fs from 'node:fs';
import path from 'node:path';

const source = fs.readFileSync(
  path.resolve(__dirname, '../../ios/Elementary.mm'),
  'utf8'
);

it('decodes iOS readback imports without initializing the live audio engine', () => {
  const start = source.indexOf('- (void)loadAudioResourceForReadback:');
  const end = source.indexOf('- (void)loadResource:', start);
  expect(start).toBeGreaterThanOrEqual(0);
  expect(end).toBeGreaterThan(start);
  const readback = source.slice(start, end);
  expect(readback).toContain(
    'AudioResourceLoader::loadFile(keyStr, filePathStr, true)'
  );
  expect(readback).toContain('self->_pcmReadback.put');
  expect(readback).not.toContain('dispatchMainWithEngineInit');
  expect(readback).not.toContain('initializeAudioEngineIfNeeded');
  expect(readback).not.toContain('self.audioEngine');
});

it.each([
  ['loadAudioResourceForReadback', 'std::string keyStr', 'E_LOAD_FAILED'],
  ['readAudioResourcePCM', 'std::string keyStr', 'E_PCM_READ'],
  ['unloadAudioResource', '_pcmReadback.erase', 'resolve(@(NO))'],
])(
  'guards invalid iOS strings before native access in %s',
  (name, access, response) => {
    const start = source.indexOf(`- (void)${name}:`);
    const end = source.indexOf('\n#ifdef RCT_NEW_ARCH_ENABLED', start);
    const method = source.slice(start, end);
    const guard = method.indexOf('if (keyUTF8 == nullptr');
    const nativeAccess = method.indexOf(access);
    expect(guard).toBeGreaterThanOrEqual(0);
    expect(nativeAccess).toBeGreaterThan(guard);
    const guarded = method.slice(guard, nativeAccess);
    expect(guarded).toContain(response);
    expect(guarded).toContain('return;');
    if (name === 'loadAudioResourceForReadback') {
      expect(guarded).toContain('filePathUTF8 == nullptr');
    }
  }
);

it('releases readback data even if iOS playback was never initialized', () => {
  const unload = source.slice(source.indexOf('- (void)unloadAudioResource:'));
  const erase = unload.indexOf('_pcmReadback.erase');
  const coldReturn = unload.indexOf('if (!self.audioEngineInitialized)');
  expect(erase).toBeGreaterThanOrEqual(0);
  expect(coldReturn).toBeGreaterThan(erase);
  expect(unload.slice(coldReturn)).toContain('resolve(@(removedReadback))');
});

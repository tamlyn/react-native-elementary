const { execFileSync } = require('node:child_process');
const { mkdtempSync, rmSync } = require('node:fs');
const { tmpdir } = require('node:os');
const path = require('node:path');

const root = path.resolve(__dirname, '..');
const temporary = mkdtempSync(path.join(tmpdir(), 'elementary-readback-'));

try {
  const executable = path.join(temporary, 'pcm-readback-tests');
  execFileSync(
    process.env.CXX || 'clang++',
    [
      '-std=c++17',
      '-pthread',
      '-fsanitize=address,undefined',
      '-fno-omit-frame-pointer',
      path.join(root, 'cpp/tests/PCMReadbackTests.cpp'),
      path.join(root, 'cpp/AudioResourceLoader.cpp'),
      '-o',
      executable,
    ],
    { stdio: 'inherit' }
  );
  execFileSync(executable, [path.join(root, 'cpp/__fixtures__'), temporary], {
    stdio: 'inherit',
    timeout: 60000,
  });

  const engineExecutable = path.join(temporary, 'audio-engine-readback-tests');
  execFileSync(
    process.env.CXX || 'clang++',
    [
      '-std=c++17',
      '-pthread',
      '-fsanitize=address,undefined',
      '-fno-omit-frame-pointer',
      '-DMA_ENABLE_ONLY_SPECIFIC_BACKENDS',
      '-DMA_ENABLE_NULL',
      '-I',
      path.join(root, 'cpp/vendor/elementary/runtime'),
      path.join(root, 'cpp/tests/AudioEngineReadbackTests.cpp'),
      path.join(root, 'cpp/audioengine.cpp'),
      path.join(root, 'cpp/AudioResourceLoader.cpp'),
      '-o',
      engineExecutable,
    ],
    { stdio: 'inherit' }
  );
  execFileSync(
    engineExecutable,
    [path.join(root, 'cpp/__fixtures__/stereo-48k.flac')],
    { stdio: 'inherit', timeout: 60000 }
  );
} finally {
  rmSync(temporary, { recursive: true, force: true });
}

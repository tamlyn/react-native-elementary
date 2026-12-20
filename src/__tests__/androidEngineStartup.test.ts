import fs from 'node:fs';
import path from 'node:path';

const source = fs.readFileSync(
  path.resolve(
    __dirname,
    '../../android/src/main/java/com/elementary/ElementaryModule.kt'
  ),
  'utf8'
);

it('keeps cold property updates from committing the default Android engine settings', () => {
  const property = source.slice(
    source.indexOf('fun setProperty('),
    source.indexOf('fun getAudioInfo(')
  );
  expect(property).toMatch(
    /if \(!engineReady\) return[\s\S]*nativeApplyInstructions\(batch\)/
  );
  expect(property).not.toContain('ensureEngine()');
});

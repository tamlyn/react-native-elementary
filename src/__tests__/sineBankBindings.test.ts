import fs from 'node:fs';
import path from 'node:path';

it.each(['ios/Elementary.mm', 'cpp/audioengine.h'])(
  'registers mc.sineBank before rendering in %s',
  (file) => {
    const source = fs.readFileSync(
      path.resolve(__dirname, '../..', file),
      'utf8'
    );
    expect(source).toContain('registerSineBank(');
  }
);

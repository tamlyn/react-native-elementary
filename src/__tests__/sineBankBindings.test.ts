import fs from 'node:fs';
import path from 'node:path';

it.each(['ios/Elementary.mm', 'cpp/audioengine.h'])(
  'registers mc.sineBank before rendering in %s',
  (file) => {
    const source = fs.readFileSync(
      path.resolve(__dirname, '../..', file),
      'utf8'
    );
    const registration = source.indexOf('registerSineBank(');
    expect(registration).toBeGreaterThan(
      source.indexOf(
        file.startsWith('ios')
          ? 'Runtime fixed block size'
          : 'DeviceProxy(double'
      )
    );
    expect(registration).toBeGreaterThan(0);
    expect(registration).toBeLessThan(
      source.indexOf(
        file.startsWith('ios')
          ? 'startAndReturnError'
          : 'int applyInstructions('
      )
    );
  }
);

# react-native-elementary

> Use [Elementary Audio][elem] in your React Native app

[![Alpha](https://img.shields.io/badge/status-alpha-orange)](https://github.com/tamlyn/react-native-elementary/releases)

[elem]: https://elementary.audio

## Project status

Alpha. The API is subject to change.

### Supported platforms

- iOS
- Android

### Supported features

- Native Elementary Audio renderer via `useRenderer` hook
- Real-time `setProperty` for graph parameter updates
- iOS audio session configuration and management
- Configurable event polling (`el.snapshot`, `el.meter`, `el.scope`, `el.fft`)
- Audio resource loading via VFS and bounded PCM readback

### Known issues

- Native node types (`el.metro`, `el.time`, `el.fft`, `el.convolve`) are not yet
  supported (see [#4][i4])
- Audio I/O may not update automatically when device connection changes;
  engine restart on route change is handled, re-graph against new route is pending
  (see [#15][i15])

[i4]: https://github.com/tamlyn/react-native-elementary/issues/4
[i15]: https://github.com/tamlyn/react-native-elementary/issues/15

## Installation

```sh
npm install react-native-elementary
```

## Usage

```jsx
import { el } from '@elemaudio/core';
import { useRenderer } from 'react-native-elementary';

const MyComponent = () => {
  const { core } = useRenderer();

  if (!core) {
    return <Text>Initialising audio...</Text>;
  }

  return (
    <View>
      <Button
        title="Play"
        onPress={() => core.render(el.cycle(440), el.cycle(441))}
      />
    </View>
  );
};
```

## Sine bank

`mc.sineBank` takes an elapsed-time signal in seconds and up to 64
`[frequencyHz, gain, phaseRadians]` triples in one flat `partials` array.
The absolute frequency must be below half the engine rate. An invalid partial
rejects the entire bank instead of silently dropping frequencies.

## Engine settings

Optional: configure before activation, rendering or loading any resources. Once
the engine is initialized, changes reject with `E_ENGINE_STARTED`.

```tsx
import { configureEngine, getEngineInfo } from 'react-native-elementary';

await configureEngine({
  sampleRate: 48000,
  blockSize: 256,
  iosPreferredBufferFrames: 128,
});
```

The engine supports 44100 (default) and 48000 Hz. Buffer sizes are integers
from 32 to 4096 frames. Without `blockSize`, Android uses 1024 frames and iOS
chooses a fixed DSP block from the initial I/O duration. The iOS hardware request
(default 512 frames) is a preference, independent of the DSP block size.

`await getEngineInfo()` reports `sampleRate`, `blockSize`, `preferredBufferFrames`
(iOS only), `runtimeReady`, `engineRunning`, `outputSampleRate` and
`outputBufferFrames` (the backend period on Android). Zero means unknown or
not applicable. Inspecting the engine does not start it. `getSampleRate()`
returns the configured DSP rate even before startup. The legacy native
`getAudioInfo()` reports zero channels and rate until the runtime exists.
`setProperty()` updates existing nodes only. Calling it before the first graph
does not create an engine or prevent a later `configureEngine()` call.

## Retriggering one-shot samples

Two `setProperty` writes can land between audio callbacks. If the sample never
sees the low value, the next tap can be silent. Use a dedicated gate instead:

```ts
import { triggerPulse } from 'react-native-elementary';

const gate = el.const({ key: 'kick-gate', value: 0 });
const kick = el.sample({ path: 'kick', mode: 'trigger' }, gate, 1);
await core.render(kick, kick); // Load the sample and install the graph first.
const cancel = triggerPulse(gate.hash); // Call on each tap.
```

The audio thread emits a low sample then a one-sample high. No release timer
is needed. Multiple requests before processing collapse to the latest one.
Call `cancel()` when retiring the pad so a pending hit doesn't fire when its
cached graph returns. Cancellation won't stop a sample that already started.
Like `setProperty`, this targets an existing node, not a future graph. Keep
using `value` for sustained notes and continuous controls. Rebuild the native
app before using this helper.

## Audio session

For simple playback apps, no setup is required. `react-native-elementary` lazily
configures and activates an iOS `AVAudioSession` with playback-oriented defaults
before the native audio engine starts.

To pause other apps’ audio instead of mixing with it, pass an empty options list.
Await the result before the first render or resource load:

```tsx
import { configureAudioSession } from 'react-native-elementary';

await configureAudioSession({ iosCategory: 'playback', iosOptions: [] });
```

This applies the category, mode and options immediately without activating the
session. If iOS refuses the settings, the promise rejects with `E_AUDIO_SESSION`
and Elementary keeps the last accepted configuration. Handle the error before
starting playback. Only apps that skip configuration get automatic fallback to
the current session. `activateAudioSession()` also rejects if iOS later refuses
to restore explicit settings.

The mode defaults to `default`. Omitted options default to `['mixWithOthers']`
for `playback` and `[]` for other categories. Playback already supports Bluetooth
A2DP output without the `allowBluetoothA2DP` option.

If your app or another audio library owns `AVAudioSession`, opt out of
Elementary's session management before the first render or resource load:

```tsx
import { disableAudioSessionManagement } from 'react-native-elementary';

disableAudioSessionManagement();
```

Call `await activateAudioSession()` before the first render or playback load
when using `lifecycle: 'manual'` or `disableAudioSessionManagement()`. Check
for `false` on Android (focus or device unavailable). Call `deactivateAudioSession()`
to stop. Manual mode leaves backgrounding and resumption after interruptions or
iOS route changes to the app. The host must meet OS background playback rules.
Disabling management also leaves iOS session activation and Android focus to the host.

Android requests focus at first render or activation, not module import. Configure
before playback or after deactivation. `androidAudioFocus` accepts `gain` (default),
`transient`, `transientMayDuck` or `none`. Focus request attributes default to
`androidUsage: 'media'` and `androidContentType: 'music'`; `game` usage and `speech`
or `sonification` content are also supported. `androidDucking: 'pause'` requests
pause on duckable loss; `'system'` lets Android duck automatically where supported.
Explicit focus loss callbacks still stop playback. Automatic mode follows Android
host pause/resume and only resumes iOS interruptions when iOS recommends it.

## Reclaiming retired graphs

If you replace many graphs on one long-lived `core` (`useRenderer()` or
`new NativeRenderer()`), you can reclaim unused nodes between sessions:

```tsx
await deactivateAudioSession();
const removedIds = await core.gc();
// Activate again when you are ready to play.
```

Like [Elementary’s web renderer](https://www.elementary.audio/docs/packages/web-renderer#gc),
`core.gc()` returns a `Promise<number[]>` with the removed node IDs, or an
empty array if nothing was reclaimed. The call is optional.
It does not unload audio files, clear the active graph or force a JS GC.
Use it at a quiet boundary, not on every note: collection walks the graph
on a native control thread (the main queue on iOS). Await it before restarting
playback or sending direct `setProperty`/trigger updates. Renderer diffs and
ref updates wait for the returned IDs to be pruned; a retired ref needs to be
rendered again before it can be updated.

Only the sole renderer that has submitted graphs can collect. Once multiple
renderers have submitted, collection is disabled for that module lifetime.
A running device or unmatched native batch count rejects with
`E_GC_UNAVAILABLE` without pruning. If collection fails with an unknown
outcome, reload the JS and native runtime together before rendering again;
the library blocks further diffs rather than reuse potentially stale IDs.

## Reading audio files

The native decoder supports **WAV, MP3 and FLAC** on iOS and Android. Use
`loadAudioResource` for VFS playback. The engine defaults to 44.1 kHz on both platforms.
`getSampleRate()` reports that rate, not the hardware rate. Playback loads convert
samples to the engine rate and average all input channels for `el.sample` by
default (`channel: 'mixdown'`). To play the sides of a stereo file separately:

```tsx
await loadAudioResource('left', path, { channel: 0 });
await loadAudioResource('right', path, { channel: 1 });
```

Indices start at zero. A missing channel rejects the load. Selecting a channel
returns mono metadata. PCM readback always retains the original rate and channels.

Playback accepts 8–192 kHz sources. A load rejects before decoding if its
estimated PCM and resampling buffers would exceed 128 MiB across all channels.

If you need decoded samples for slicing,
resampling or waveform analysis, use the readback API:

```tsx
import {
  loadAudioResourceForReadback,
  readAudioResourcePCM,
  unloadAudioResource,
} from 'react-native-elementary';

const key = 'import-1'; // Use a unique key for each import.
try {
  const info = await loadAudioResourceForReadback(key, '/path/to/drums.flac');
  const frameCount = Math.min(16384, info.sampleCount);
  const pcm = await readAudioResourcePCM(key, 0, frameCount);
  // Process pcm, then read further chunks using later startFrame offsets.
} finally {
  await unloadAudioResource(key);
}
```

`loadAudioResourceForReadback` returns the same `AudioResourceInfo` metadata as
ordinary resource loading. PCM chunks are interleaved floats at the file's source
sample rate. Offsets and counts are **frames**, so a stereo chunk contains twice
as many scalar samples as its frame count.

Readback loads are limited to mono/stereo, 8–192 kHz, 60 seconds and 32 MiB of
decoded float samples per file. These limits are checked before PCM allocation;
they do not restrict ordinary VFS loads. Each read accepts integer offsets and
1–16,384 frames, entirely inside the decoded file. Only explicit readback loads
retain PCM, and `unloadAudioResource` releases it. On iOS, decoding and unloading
readback-only files does not cold-start `AVAudioEngine`.

Missing, corrupt or unsupported files reject with `E_LOAD_FAILED`. Invalid ranges
or missing readback keys reject with `E_PCM_READ`. **M4A/AAC is not supported** by
the current decoder; convert those files to WAV, MP3 or FLAC first. MP3 may include
encoder delay/padding, so frame offsets refer to the PCM returned by its decoder.

Rebuild the native app and regenerate codegen/Pods when adopting these methods;
a JavaScript-only update cannot add the native bridge APIs.

## Event polling

By default, `react-native-elementary` does **not** start polling for runtime events. This avoids unnecessary JS thread overhead for apps that only use `setProperty` for real-time updates and don't need `el.snapshot`, `el.meter`, or `el.scope` data.

If your app needs snapshot/meter/scope events, opt in explicitly:

```tsx
import { startEventPolling, stopEventPolling, configureEventPolling } from 'react-native-elementary';

// Start polling at default ~30Hz (33ms)
await startEventPolling();

// Or configure a different rate before starting:
await configureEventPolling(100); // 100ms ≈ 10Hz (drift correction only)
await startEventPolling();

// Stop polling when you don't need events anymore:
await stopEventPolling();
```

### Listening for events

Events are emitted on the `elementaryEvent` channel via `NativeEventEmitter`. Each callback receives a single event object with a `type` field and event-specific data:

```tsx
import { NativeEventEmitter, NativeModules } from 'react-native';

const elementaryEmitter = new NativeEventEmitter(NativeModules.Elementary);

const subscription = elementaryEmitter.addListener('elementaryEvent', (event) => {
  // event = { type: 'snapshot', source: 'playhead', data: 1.25 }
  // event = { type: 'meter',   source: 'level',   data: 0.75 }
  // event = { type: 'scope',  data: [...] }
  console.log(event.type, event);
});

// Don't forget to remove on unmount:
subscription.remove();
```

### Polling rates

| Interval | Rate | Use case |
|----------|------|----------|
| 33ms | ~30Hz | Smooth metering, playhead UI |
| 100ms | ~10Hz | Drift correction only, minimal overhead |

Values are clamped to 10–1000ms.

## Contributing

See the [contributing guide](CONTRIBUTING.md) to learn how to contribute to the repository and the development workflow.

## License

MIT

---

Made with [create-react-native-library](https://github.com/callstack/react-native-builder-bob)
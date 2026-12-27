# Changelog

## 0.4.1-beta.6

### Features

- Add `NativeRenderer.gc()` on iOS and Android. After `await deactivateAudioSession()`, call `await core.gc()` to free unused audio nodes and get their IDs. The renderer updates its cache before the next render. GC requires a single renderer and does not unload samples. Rebuild the native app before using this API.

## 0.4.1-beta.5

### Migration

- `configureAudioSession()` now returns `Promise<void>` instead of `void`. Rebuild your iOS and Android apps after upgrading. If you call it, `await` it before the first render or resource load and handle `E_AUDIO_SESSION` if iOS rejects your settings. Apps using the default playback setup can skip the call.

### Features

- Add bounded PCM readback for native WAV, MP3 and FLAC imports through `loadAudioResourceForReadback` and `readAudioResourcePCM`. M4A/AAC is not supported.
- Playback defaults to 44.1 kHz across routes. Use `configureEngine()` before startup to select 48 kHz, a DSP block size or a preferred iOS buffer size. `getEngineInfo()` reports the configured and effective settings.
- `loadAudioResource()` resamples to the DSP rate and mixes all channels to mono by default. Pass `{ channel: 0 }` to select the first source channel instead. PCM readback retains the source rate and channels.
- Choose automatic or manual playback lifecycle and configure Android focus, usage, content type and ducking through `configureAudioSession()`.
- Add the `mc.sineBank` node on iOS and Android.
- Use `triggerPulse(gate.hash)` to retrigger one-shot samples on the audio thread without a JavaScript timer. Rebuild the native app before using it.

### Bug Fixes

- Bound resampling filter memory for uncommon source rates so the filter table no longer crowds out larger samples.
- Preserve the graph across iOS route changes and respect explicit deactivation during interruption recovery.
- Wait for Android audio focus before starting playback and escape queued event data correctly.
- Synchronize render updates with event polling, fix event buffer reuse and reject non-finite property values.

## 0.4.1-beta.4

### Bug Fixes

- **ios:** Prime the Simulator audio route before cold engine startup and reject unusable output formats.
- **ios:** Adapt variable-size host callbacks to fixed DSP blocks, preserving feedback history and preventing buffer overruns. Carry-over can add up to one runtime block of latency.
- **ios:** Serialize runtime event collection with graph updates and route replacement; deliver events after unlocking so listeners can safely re-enter.
- **ios:** Keep `getAudioInfo` status-only: before initialization it returns zero channels/sample rate and false readiness/running flags without starting audio.

## 0.4.1-beta.2

### Features

- **Event polling opt-in** — `startEventPolling()`, `stopEventPolling()`, `configureEventPolling(intervalMs)` to control runtime event polling (el.snapshot, el.meter, el.scope, el.fft). Polling is no longer started automatically, reducing JS thread overhead for apps that don't need events.

### Bug Fixes

- **Android new arch:** Add missing `startEventPolling`, `stopEventPolling`, `configureEventPolling` overrides in `ElementaryTurboModule.java` (fixes build failure)
- **Lint:** Fix Prettier formatting for `configureAudioSession` params in `NativeElementary.ts`

## 0.4.1-beta.1

### Features

- **ios:** Expose explicit audio session controls (configuration options for audio session category, mode, and options)
- **setProperty** for real-time parameter updates on both iOS and Android
- **getBundlePath** and **getAudioInfo** accessors on iOS; **getBundlePath** and **setProperty** on Android bridge
- **Runtime events** — poll `processQueuedEvents` and emit runtime events to JavaScript on both platforms

### Bug Fixes

- **ios:** Configure `AVAudioSession` before engine init to prevent buffer mismatch
- **ios:** Avoid invalid audio session active check
- **ios:** Use raw value `0x4` for `allowBluetoothHFP` option
- **android:** Handle audio interruptions, config changes, and channel count safety
- **android:** Improve audio device recovery after focus loss
- **android:** Lock `runtimeMutex` in `loadAudioResource`/`unloadAudioResource` to prevent heap corruption
- **android:** Add mutex to prevent heap corruption from concurrent runtime access
- Defer audio engine restart on config change to prevent RPC deadlock

## 0.4.0

- VFS audio resource loading and upgrade to Elementary v4
- New architecture support

## 0.3.0

- Initial public release

## 0.2.0 - 0.2.2

- Early development releases
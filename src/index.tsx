import { NativeModules, Platform } from 'react-native';
import { Renderer } from '@elemaudio/core';
import { useRef } from 'react';
import NativeElementary, {
  type AudioResourceInfo,
  type EngineInfo,
} from './NativeElementary';

export type { AudioResourceInfo, EngineInfo };

export type EngineOptions = {
  sampleRate?: 44100 | 48000;
  blockSize?: number;
  iosPreferredBufferFrames?: number;
};

export type IOSAudioSessionCategory =
  | 'ambient'
  | 'soloAmbient'
  | 'playback'
  | 'record'
  | 'playAndRecord'
  | 'multiRoute';

export type IOSAudioSessionMode =
  | 'default'
  | 'voiceChat'
  | 'videoChat'
  | 'gameChat'
  | 'measurement'
  | 'moviePlayback'
  | 'spokenAudio'
  | 'voicePrompt'
  | 'videoRecording';

export type IOSAudioSessionOption =
  | 'mixWithOthers'
  | 'duckOthers'
  | 'defaultToSpeaker'
  | 'allowBluetoothA2DP'
  | 'allowBluetoothHFP'
  | 'allowAirPlay'
  | 'interruptSpokenAudioAndMixWithOthers';

export type AudioSessionOptions = {
  lifecycle?: 'automatic' | 'manual';
  androidAudioFocus?: 'gain' | 'transient' | 'transientMayDuck' | 'none';
  androidUsage?: 'media' | 'game';
  androidContentType?: 'music' | 'speech' | 'sonification';
  androidDucking?: 'pause' | 'system';
  iosCategory?: IOSAudioSessionCategory;
  iosMode?: IOSAudioSessionMode;
  iosOptions?: IOSAudioSessionOption[];
};

const LINKING_ERROR =
  `The package 'react-native-elementary' doesn't seem to be linked. Make sure: \n\n` +
  Platform.select({ ios: "- You have run 'pod install'\n", default: '' }) +
  '- You rebuilt the app after installing the package\n' +
  '- You are not using Expo Go\n';

const Elementary = NativeElementary || NativeModules.Elementary;

const ElementaryModule =
  Elementary ??
  new Proxy(
    {},
    {
      get() {
        throw new Error(LINKING_ERROR);
      },
    }
  );

/** Configure before activation, rendering or loading resources. */
export async function configureEngine({
  sampleRate = 44100,
  blockSize,
  iosPreferredBufferFrames,
}: EngineOptions = {}): Promise<void> {
  if (sampleRate !== 44100 && sampleRate !== 48000) {
    throw new RangeError('sampleRate must be 44100 or 48000');
  }
  for (const frames of [blockSize, iosPreferredBufferFrames]) {
    if (
      frames !== undefined &&
      (!Number.isInteger(frames) || frames < 32 || frames > 4096)
    ) {
      throw new RangeError(
        'Buffer sizes must be integers from 32 to 4096 frames'
      );
    }
  }
  return ElementaryModule.configureEngine(
    sampleRate,
    blockSize ?? 0,
    iosPreferredBufferFrames ?? 512
  );
}

/** Inspect the configured engine and active output without starting playback. */
export function getEngineInfo(): Promise<EngineInfo> {
  return ElementaryModule.getEngineInfo();
}

/** Returns the DSP sample rate, which may differ from the hardware rate. */
export function getSampleRate(): Promise<number> {
  return ElementaryModule.getSampleRate();
}

/**
 * Activate playback. Android resolves false if focus or startup is denied.
 */
export function activateAudioSession(): Promise<boolean> {
  return ElementaryModule.activateAudioSession();
}

/**
 * Stop playback until the next explicit activation.
 */
export function deactivateAudioSession(): Promise<boolean> {
  return ElementaryModule.deactivateAudioSession();
}

/**
 * Configure playback policy before using the renderer. Await before rendering.
 */
export function configureAudioSession({
  lifecycle = 'automatic',
  androidAudioFocus = 'gain',
  androidUsage = 'media',
  androidContentType = 'music',
  androidDucking = 'pause',
  iosCategory = 'playback',
  iosMode = 'default',
  iosOptions = iosCategory === 'playback' ? ['mixWithOthers'] : [],
}: AudioSessionOptions = {}): Promise<void> {
  return ElementaryModule.configureAudioSession(
    iosCategory,
    iosMode,
    iosOptions,
    lifecycle,
    androidAudioFocus,
    androidUsage,
    androidContentType,
    androidDucking
  );
}

/**
 * Leave AVAudioSession or Android audio focus to the host. Activate manually.
 */
export function disableAudioSessionManagement(): void {
  ElementaryModule.disableAudioSessionManagement();
}

/** Load an audio file into the VFS for use with el.sample(), el.table(), etc. */
export async function loadAudioResource(
  key: string,
  filePath: string,
  { channel = 'mixdown' }: { channel?: number | 'mixdown' } = {}
): Promise<AudioResourceInfo> {
  if (
    channel !== 'mixdown' &&
    (!Number.isInteger(channel) || channel < 0 || channel > 0x7fffffff)
  ) {
    throw new RangeError('channel must be a zero-based index or mixdown');
  }
  return ElementaryModule.loadAudioResource(
    key,
    filePath,
    channel === 'mixdown' ? -1 : channel
  );
}

/** Decode WAV/MP3/FLAC with import limits; retain PCM until unloadAudioResource. */
export function loadAudioResourceForReadback(
  key: string,
  filePath: string
): Promise<AudioResourceInfo> {
  return ElementaryModule.loadAudioResourceForReadback(key, filePath);
}

/** Read interleaved PCM from a readback load, in chunks of at most 16384 frames. */
export function readAudioResourcePCM(
  key: string,
  startFrame: number,
  frameCount: number
): Promise<number[]> {
  return ElementaryModule.readAudioResourcePCM(key, startFrame, frameCount);
}

/** Release an audio resource and any retained PCM readback data. */
export function unloadAudioResource(key: string): Promise<boolean> {
  return ElementaryModule.unloadAudioResource(key);
}

/** Get the app's documents directory path */
export function getDocumentsDirectory(): Promise<string> {
  return ElementaryModule.getDocumentsDirectory();
}

/** Get the app bundle's resource path (for loading bundled assets) */
export function getBundlePath(): Promise<string> {
  return ElementaryModule.getBundlePath();
}

/**
 * Start polling for Elementary runtime events (el.snapshot, el.meter,
 * el.scope, el.fft). Events are delivered via the 'elementaryEvent'
 * NativeEventEmitter.
 *
 * Polling is NOT started automatically — you must call this if your
 * app needs snapshot/meter/scope events. Apps that only use setProperty
 * for real-time updates can skip polling entirely for zero bridge overhead.
 *
 * Each event payload is a plain object with at least a `type` field
 * (e.g. "snapshot", "meter", "scope") plus event-specific keys such as
 * `source`, `data`, etc.
 *
 * Call stopEventPolling() to halt polling and release native timer resources.
 */
export function startEventPolling(): Promise<boolean> {
  return ElementaryModule.startEventPolling();
}

/**
 * Stop polling for Elementary runtime events.
 * Releases native timer resources (Android Handler / iOS dispatch_source_t).
 * Call startEventPolling() to resume.
 */
export function stopEventPolling(): Promise<boolean> {
  return ElementaryModule.stopEventPolling();
}

/**
 * Configure the event polling interval in milliseconds.
 * Must be called before startEventPolling, or polling will be restarted
 * with the new interval.
 *
 * Typical values:
 *   - 33ms (~30Hz): smooth metering and playhead updates
 *   - 100ms (~10Hz): drift correction only, minimal JS thread overhead
 *
 * Values are clamped to 10-1000ms.
 */
export function configureEventPolling(intervalMs: number): Promise<boolean> {
  return ElementaryModule.configureEventPolling(intervalMs);
}

/**
 * Update a property on a graph node without re-rendering the entire graph.
 * Writes can coalesce between audio callbacks. For a one-shot sample gate,
 * use triggerPulse instead of writing 'value' low then high.
 *
 * @param nodeHash - The elem node hash (from node.hash after creating with el.*)
 * @param key - The property name to update (e.g. 'value')
 * @param value - The new finite numeric value
 * @throws RangeError if value is NaN or infinite.
 */
export function setProperty(
  nodeHash: number,
  key: string,
  value: number
): void {
  if (!Number.isFinite(value)) {
    throw new RangeError('setProperty value must be finite');
  }
  ElementaryModule.setProperty(nodeHash, key, value);
}

let pulseTicket = 0;

/**
 * Pulse a dedicated zero-valued el.const feeding a trigger-mode sample.
 * The latest pending press wins. Call the returned function to cancel it
 * before processing, not to stop an already playing sample.
 */
export function triggerPulse(nodeHash: number): () => void {
  if (!Number.isInteger(nodeHash) || nodeHash < 0 || nodeHash > 0x7fffffff) {
    throw new RangeError('Expected an Elementary node hash');
  }
  pulseTicket = (pulseTicket % 0xffffffff) + 1;
  const ticket = pulseTicket;
  setProperty(nodeHash, 'rnTriggerPulse', ticket);
  return () => setProperty(nodeHash, 'rnTriggerPulse', -ticket);
}

// The native module has one graph, but each Renderer has its own diff cache.
// Only count actual submissions (React can construct and discard renderers).
// A second submitter permanently rules out collection for this JS module.
let graph:
  | { kind: 'empty' | 'shared' }
  | { kind: 'owned'; owner: symbol; batches: number }
  | { kind: 'collecting'; owner: symbol; pending: Promise<number> }
  | { kind: 'failed'; error: unknown } = { kind: 'empty' };

function afterCollection<T>(work: () => Promise<T>): Promise<T> {
  if (graph.kind === 'failed') return Promise.reject(graph.error);
  if (graph.kind !== 'collecting') return work();
  // Recheck the gate on wakeup, including after a pre-mutation refusal.
  const resume = (): Promise<T> => afterCollection(work);
  return graph.pending.then(resume, resume);
}

/**
 * Native renderer for Elementary Audio.
 *
 * Note: Elementary v4 no longer requires a sampleRate argument in the
 * constructor. The sample rate is determined internally by the native
 * audio engine.
 */
export class NativeRenderer extends Renderer {
  private readonly owner = Symbol();

  constructor() {
    super((instructions: unknown) => {
      ElementaryModule.applyInstructions(JSON.stringify(instructions));
      if (graph.kind === 'empty') {
        graph = { kind: 'owned', owner: this.owner, batches: 1 };
      } else if (graph.kind === 'owned') {
        if (graph.owner === this.owner) graph.batches++;
        else graph = { kind: 'shared' };
      }
    });
  }

  // Both render() and ref setters mutate the delegate *before* sending a
  // batch. Waiting in the constructor callback would already be too late.
  renderWithOptions(...args: Parameters<Renderer['renderWithOptions']>) {
    return afterCollection(() => super.renderWithOptions(...args));
  }

  createRef(
    ...args: Parameters<Renderer['createRef']>
  ): ReturnType<Renderer['createRef']> {
    const [node, update] = super.createRef(...args);
    return [node, (props) => afterCollection(() => update(props))];
  }

  /** After deactivation, reclaim retired nodes and return the number pruned. */
  async collectGarbage(): Promise<number> {
    const current = graph;
    if (current.kind === 'failed') throw current.error;
    if (current.kind === 'collecting' && current.owner === this.owner)
      return current.pending;
    if (current.kind !== 'owned' || current.owner !== this.owner) {
      throw new Error('Graph collection requires the sole submitting renderer');
    }
    if (typeof ElementaryModule.collectGarbage !== 'function') {
      throw new Error('Rebuild the native module to enable graph collection');
    }
    const pending = ElementaryModule.collectGarbage(current.batches)
      .then((ids: number[]) => {
        if (
          !Array.isArray(ids) ||
          !ids.every(
            (id) =>
              Number.isInteger(id) && id >= -2147483648 && id <= 2147483647
          )
        ) {
          throw new Error('Invalid native graph collection reply');
        }
        this.prune(ids);
        graph = current;
        return ids.length;
      })
      .catch((error: unknown) => {
        // Only a refusal before native mutation can safely reopen the cache.
        graph =
          (error as { code?: string } | null)?.code === 'E_GC_UNAVAILABLE'
            ? current
            : { kind: 'failed', error };
        throw error;
      });
    graph = { kind: 'collecting', owner: this.owner, pending };
    return pending;
  }
}

export function useRenderer(): { core: NativeRenderer } {
  const ref = useRef<NativeRenderer | null>(null);

  if (!ref.current) {
    ref.current = new NativeRenderer();
  }

  return { core: ref.current };
}

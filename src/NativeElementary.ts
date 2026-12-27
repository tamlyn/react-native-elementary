import type { TurboModule } from 'react-native';
import { TurboModuleRegistry } from 'react-native';

// Custom type for audio resource metadata
export type AudioResourceInfo = {
  key: string;
  channels: number;
  sampleCount: number;
  sampleRate: number;
  durationMs: number;
};

export type EngineInfo = {
  sampleRate: number;
  blockSize: number;
  preferredBufferFrames: number;
  outputSampleRate: number;
  outputBufferFrames: number;
  engineRunning: boolean;
  runtimeReady: boolean;
};

export interface Spec extends TurboModule {
  configureEngine(
    sampleRate: number,
    blockSize: number,
    preferredBufferFrames: number
  ): Promise<void>;
  getEngineInfo(): Promise<EngineInfo>;
  getSampleRate(): Promise<number>;
  applyInstructions(message: string): void;
  collectGarbage(expectedBatches: number): Promise<number[]>;

  // Real-time property updates (no graph re-render, audio-thread safe)
  // nodeHash is the elem node hash (int32), key is the property name, value is the new value
  setProperty(nodeHash: number, key: string, value: number): void;

  addListener(eventName: string): void;
  removeListeners(count: number): void;

  // VFS methods
  loadAudioResource(
    key: string,
    filePath: string,
    channel: number
  ): Promise<AudioResourceInfo>;
  unloadAudioResource(key: string): Promise<boolean>;
  // Bounded (60s, mono/stereo, 32 MiB PCM) load retaining PCM until unload.
  loadAudioResourceForReadback(
    key: string,
    filePath: string
  ): Promise<AudioResourceInfo>;
  // Interleaved samples at the source rate; integer ranges, max 16384 frames.
  readAudioResourcePCM(
    key: string,
    startFrame: number,
    frameCount: number
  ): Promise<number[]>;

  // Path helpers
  getDocumentsDirectory(): Promise<string>;
  getBundlePath(): Promise<string>;

  // Event polling control
  // Start/stop polling for el.snapshot, el.meter, el.scope, el.fft events.
  // Polling is NOT started automatically — consumers must opt in.
  // Use configureEventPolling to change the poll interval before starting.
  startEventPolling(): Promise<boolean>;
  stopEventPolling(): Promise<boolean>;
  configureEventPolling(intervalMs: number): Promise<boolean>;

  // Playback lifecycle and platform-specific session policy
  activateAudioSession(): Promise<boolean>;
  deactivateAudioSession(): Promise<boolean>;
  configureAudioSession(
    category: string,
    mode: string,
    options: string[],
    lifecycle: string,
    focus: string,
    usage: string,
    content: string,
    ducking: string
  ): Promise<void>;
  disableAudioSessionManagement(): void;
}

export default TurboModuleRegistry.getEnforcing<Spec>('Elementary');

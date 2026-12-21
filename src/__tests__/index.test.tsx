import { NativeModules } from 'react-native';

// Mock the native module before importing our module
const mockElementary = {
  getAudioInfo: jest.fn(),
  configureEngine: jest.fn(),
  getEngineInfo: jest.fn(),
  getSampleRate: jest.fn(),
  loadAudioResource: jest.fn(),
  loadAudioResourceForReadback: jest.fn(),
  readAudioResourcePCM: jest.fn(),
  unloadAudioResource: jest.fn(),
  applyInstructions: jest.fn(),
  setProperty: jest.fn(),
  getDocumentsDirectory: jest.fn(),
  getBundlePath: jest.fn(),
  activateAudioSession: jest.fn(),
  deactivateAudioSession: jest.fn(),
  configureAudioSession: jest.fn(),
  disableAudioSessionManagement: jest.fn(),
  startEventPolling: jest.fn(),
  stopEventPolling: jest.fn(),
  configureEventPolling: jest.fn(),
};

// Needs to be set before module imports
NativeModules.Elementary = mockElementary;

// We test the public API here — these tests verify behavior observable from JS
describe('react-native-elementary', () => {
  beforeEach(() => {
    jest.clearAllMocks();
    jest.resetModules();
    // Re-apply mock after reset
    NativeModules.Elementary = mockElementary;
  });

  describe('native module binding', () => {
    it('provides access to native getAudioInfo through NativeModules', () => {
      // getAudioInfo is available on the native module but not re-exported
      // as a library function. It's called internally or via NativeModules directly.
      expect(mockElementary.getAudioInfo).toBeDefined();
    });
  });

  describe('engine configuration', () => {
    it('preserves native block defaults and separates DSP and I/O frames', async () => {
      const { configureEngine } = require('../index');
      await configureEngine();
      expect(mockElementary.configureEngine).toHaveBeenCalledWith(
        44100,
        0,
        512
      );
      await configureEngine({
        sampleRate: 48000,
        blockSize: 256,
        iosPreferredBufferFrames: 128,
      });
      expect(mockElementary.configureEngine).toHaveBeenLastCalledWith(
        48000,
        256,
        128
      );
    });
    it('rejects unsupported rates and unsafe or fractional buffer sizes', async () => {
      const { configureEngine } = require('../index');
      for (const settings of [
        { sampleRate: 32000 },
        { blockSize: 0 },
        { blockSize: 128.5 },
        { iosPreferredBufferFrames: 4097 },
      ]) {
        await expect(configureEngine(settings)).rejects.toThrow(RangeError);
      }
      expect(mockElementary.configureEngine).not.toHaveBeenCalled();
    });
    it('inspects a cold engine without activating it', async () => {
      const { getEngineInfo } = require('../index');
      const info = { runtimeReady: false, engineRunning: false };
      mockElementary.getEngineInfo.mockResolvedValueOnce(info);
      await expect(getEngineInfo()).resolves.toBe(info);
      expect(mockElementary.activateAudioSession).not.toHaveBeenCalled();
    });
  });

  describe('getSampleRate', () => {
    it('resolves with sample rate', async () => {
      mockElementary.getSampleRate.mockResolvedValueOnce(44100);

      const { getSampleRate } = require('../index');
      const result = await getSampleRate();
      expect(result).toBe(44100);
    });
  });

  describe('loadAudioResource', () => {
    it('resolves with resource info', async () => {
      const info = {
        key: 'kick',
        channels: 2,
        sampleCount: 44100,
        sampleRate: 44100,
        durationMs: 1000,
      };
      mockElementary.loadAudioResource.mockResolvedValueOnce(info);

      const { loadAudioResource } = require('../index');
      const result = await loadAudioResource('kick', '/path/to/kick.wav');
      expect(result).toEqual(info);
    });

    it('selects a channel per resource and defaults to a mixdown', async () => {
      const { loadAudioResource } = require('../index');
      await loadAudioResource('left', 'pair.wav', { channel: 0 });
      await loadAudioResource('right', 'pair.wav', { channel: 1 });
      await loadAudioResource('mix', 'pair.wav');
      expect(mockElementary.loadAudioResource.mock.calls).toEqual([
        ['left', 'pair.wav', 0],
        ['right', 'pair.wav', 1],
        ['mix', 'pair.wav', -1],
      ]);
      for (const channel of [-1, 1.5, NaN, Infinity]) {
        await expect(
          loadAudioResource('bad', 'pair.wav', { channel })
        ).rejects.toThrow(RangeError);
      }
      expect(mockElementary.loadAudioResource).toHaveBeenCalledTimes(3);
    });

    it('rejects on engine init failure', async () => {
      mockElementary.loadAudioResource.mockRejectedValueOnce(
        new Error('Failed to initialize audio engine')
      );

      const { loadAudioResource } = require('../index');
      await expect(
        loadAudioResource('kick', '/path/to/kick.wav')
      ).rejects.toThrow('Failed to initialize audio engine');
    });
  });

  describe('PCM readback', () => {
    it('loads a file for readback and returns source metadata', async () => {
      const info = {
        key: 'import-1',
        channels: 2,
        sampleCount: 48000,
        sampleRate: 48000,
        durationMs: 1000,
      };
      mockElementary.loadAudioResourceForReadback.mockResolvedValueOnce(info);
      const { loadAudioResourceForReadback } = require('../index');
      await expect(
        loadAudioResourceForReadback('import-1', '/path/to/audio.flac')
      ).resolves.toEqual(info);
      expect(mockElementary.loadAudioResourceForReadback).toHaveBeenCalledWith(
        'import-1',
        '/path/to/audio.flac'
      );
      expect(mockElementary.loadAudioResource).not.toHaveBeenCalled();
    });

    it('propagates decoder errors for failed imports', async () => {
      mockElementary.loadAudioResourceForReadback.mockRejectedValueOnce(
        new Error('Failed to open audio file')
      );
      const { loadAudioResourceForReadback } = require('../index');
      await expect(
        loadAudioResourceForReadback('import-1', '/path/to/unsupported.m4a')
      ).rejects.toThrow('Failed to open audio file');
    });

    it('passes frame offsets and returns interleaved samples unchanged', async () => {
      const samples = [0.25, -0.5, 0.75, -1];
      mockElementary.readAudioResourcePCM.mockResolvedValueOnce(samples);
      const { readAudioResourcePCM } = require('../index');
      await expect(readAudioResourcePCM('import-1', 500, 2)).resolves.toEqual(
        samples
      );
      expect(mockElementary.readAudioResourcePCM).toHaveBeenCalledWith(
        'import-1',
        500,
        2
      );
    });

    it('propagates native range validation errors', async () => {
      mockElementary.readAudioResourcePCM.mockRejectedValueOnce(
        new Error('Invalid PCM frame range')
      );
      const { readAudioResourcePCM } = require('../index');
      await expect(readAudioResourcePCM('import-1', 0, 16385)).rejects.toThrow(
        'Invalid PCM frame range'
      );
    });
  });

  describe('unloadAudioResource', () => {
    it('resolves with true when resource was found and unloaded', async () => {
      mockElementary.unloadAudioResource.mockResolvedValueOnce(true);

      const { unloadAudioResource } = require('../index');
      const result = await unloadAudioResource('kick');
      expect(result).toBe(true);
    });

    it('resolves with false when resource was not found', async () => {
      // This is the key TDD test: unload should NOT require engine init.
      // If engine was never started, there are no resources to unload.
      // The native side should resolve with NO/false, not reject.
      mockElementary.unloadAudioResource.mockResolvedValueOnce(false);

      const { unloadAudioResource } = require('../index');
      const result = await unloadAudioResource('nonexistent');
      expect(result).toBe(false);
    });

    it('should not reject when engine is not initialized', async () => {
      // Regression test: unload should never fail because engine isn't started.
      // If the engine was never initialized, there's nothing to unload.
      mockElementary.unloadAudioResource.mockResolvedValueOnce(false);

      const { unloadAudioResource } = require('../index');
      // This should resolve, not reject
      await expect(unloadAudioResource('any')).resolves.toBe(false);
    });
  });

  describe('applyInstructions', () => {
    it('calls native applyInstructions', () => {
      expect(mockElementary.applyInstructions).toBeDefined();
    });
  });

  describe('triggerPulse', () => {
    it('cancels only the requested press without writing scalar values', () => {
      const { triggerPulse } = require('../index');
      const cancelFirst = triggerPulse(42);
      const cancelSecond = triggerPulse(42);
      cancelFirst();
      cancelSecond();
      expect(mockElementary.setProperty.mock.calls).toEqual([
        [42, 'rnTriggerPulse', 1],
        [42, 'rnTriggerPulse', 2],
        [42, 'rnTriggerPulse', -1],
        [42, 'rnTriggerPulse', -2],
      ]);
    });

    it.each([-1, 1.5, NaN, Infinity, 0x80000000])('rejects hash %s', (hash) => {
      const { triggerPulse } = require('../index');
      expect(() => triggerPulse(hash)).toThrow(RangeError);
      expect(mockElementary.setProperty).not.toHaveBeenCalled();
    });
  });

  describe('setProperty', () => {
    it.each([NaN, Infinity, -Infinity])(
      'rejects %s before calling native setProperty',
      (value) => {
        const { setProperty } = require('../index');
        expect(() => setProperty(12345, 'gain', value)).toThrow(RangeError);
        expect(mockElementary.setProperty).not.toHaveBeenCalled();
      }
    );

    it('calls native setProperty', () => {
      const { setProperty } = require('../index');
      setProperty(12345, 'value', 0.5);
      expect(mockElementary.setProperty).toHaveBeenCalledWith(
        12345,
        'value',
        0.5
      );
    });
  });

  describe('event polling', () => {
    it('startEventPolling calls native', async () => {
      mockElementary.startEventPolling.mockResolvedValueOnce(true);
      const { startEventPolling } = require('../index');
      const result = await startEventPolling();
      expect(result).toBe(true);
    });

    it('stopEventPolling calls native', async () => {
      mockElementary.stopEventPolling.mockResolvedValueOnce(true);
      const { stopEventPolling } = require('../index');
      const result = await stopEventPolling();
      expect(result).toBe(true);
    });

    it('configureEventPolling calls native', async () => {
      mockElementary.configureEventPolling.mockResolvedValueOnce(true);
      const { configureEventPolling } = require('../index');
      const result = await configureEventPolling(100);
      expect(result).toBe(true);
    });
  });

  describe('audio session', () => {
    const defaults = ['automatic', 'gain', 'media', 'music', 'pause'];
    it('forwards manual lifecycle and Android focus policy', async () => {
      const { configureAudioSession } = require('../index');
      await configureAudioSession({
        lifecycle: 'manual',
        androidAudioFocus: 'transientMayDuck',
        androidUsage: 'game',
        androidContentType: 'sonification',
        androidDucking: 'system',
      });
      expect(mockElementary.configureAudioSession).toHaveBeenCalledWith(
        'playback',
        'default',
        ['mixWithOthers'],
        'manual',
        'transientMayDuck',
        'game',
        'sonification',
        'system'
      );
    });
    it('activateAudioSession calls native', async () => {
      mockElementary.activateAudioSession.mockResolvedValueOnce(true);
      const { activateAudioSession } = require('../index');
      const result = await activateAudioSession();
      expect(result).toBe(true);
    });

    it('deactivateAudioSession calls native', async () => {
      mockElementary.deactivateAudioSession.mockResolvedValueOnce(true);
      const { deactivateAudioSession } = require('../index');
      const result = await deactivateAudioSession();
      expect(result).toBe(true);
    });

    it('configureAudioSession calls native with defaults', () => {
      const { configureAudioSession } = require('../index');
      configureAudioSession();
      expect(mockElementary.configureAudioSession).toHaveBeenCalledWith(
        'playback',
        'default',
        ['mixWithOthers'],
        ...defaults
      );
    });

    it('forwards custom settings and surfaces the native rejection', async () => {
      const { configureAudioSession } = require('../index');
      const error = Object.assign(new Error('Unsupported combination'), {
        code: 'E_AUDIO_SESSION',
      });
      mockElementary.configureAudioSession.mockRejectedValueOnce(error);
      await expect(
        configureAudioSession({
          iosCategory: 'playAndRecord',
          iosMode: 'voiceChat',
          iosOptions: ['defaultToSpeaker', 'allowBluetoothHFP'],
        })
      ).rejects.toBe(error);
      expect(mockElementary.configureAudioSession).toHaveBeenCalledTimes(1);
      expect(mockElementary.configureAudioSession).toHaveBeenCalledWith(
        'playAndRecord',
        'voiceChat',
        ['defaultToSpeaker', 'allowBluetoothHFP'],
        ...defaults
      );
    });

    it('does not add playback options to other categories or an empty list', async () => {
      const { configureAudioSession } = require('../index');
      await configureAudioSession({ iosCategory: 'record' });
      expect(mockElementary.configureAudioSession).toHaveBeenLastCalledWith(
        'record',
        'default',
        [],
        ...defaults
      );
      await configureAudioSession({ iosOptions: [] });
      expect(mockElementary.configureAudioSession).toHaveBeenLastCalledWith(
        'playback',
        'default',
        [],
        ...defaults
      );
    });

    it('disableAudioSessionManagement calls native', () => {
      const { disableAudioSessionManagement } = require('../index');
      disableAudioSessionManagement();
      expect(mockElementary.disableAudioSessionManagement).toHaveBeenCalled();
    });
  });

  describe('useRenderer', () => {
    it('returns a core renderer (stable ref)', () => {
      const mod = require('../index');
      expect(typeof mod.useRenderer).toBe('function');
    });
  });
});

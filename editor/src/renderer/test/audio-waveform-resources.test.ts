import { describe, expect, it } from 'vite-plus/test';
import {
  AUDIO_PCM_BUDGET_BYTES,
  AUDIO_PEAK_BUCKETS,
  audioLoopPreviewOffset,
  estimateAudioPcmBytes,
} from '../../shared/audio-waveform';
import {
  AudioWaveformResources,
  calculateAudioPeaks,
} from '../editors/assets/audio-waveform-resources';

describe('audio waveform admission', () => {
  it('uses decoded Float32 size, not encoded size, and rejects unknown metadata', () => {
    expect(estimateAudioPcmBytes({ durationSeconds: 1, channels: 2 }, 48000)).toBe(384000);
    expect(estimateAudioPcmBytes({ durationSeconds: 360, channels: 2 }, 48000)).toBeGreaterThan(
      AUDIO_PCM_BUDGET_BYTES,
    );
    expect(estimateAudioPcmBytes({ durationSeconds: null, channels: 2 }, 48000)).toBeNull();
    expect(estimateAudioPcmBytes({ durationSeconds: 1, channels: null }, 48000)).toBeNull();
    expect(estimateAudioPcmBytes({ durationSeconds: 1.00001, channels: 2 }, 44100)).toBe(352808);
  });

  it('holds a canceled decode until it settles and accounts for live buffers across tabs', () => {
    const resources = new AudioWaveformResources();
    const first = resources.reserve(AUDIO_PCM_BUDGET_BYTES / 2)!;
    expect(resources.reserve(4)).toBeNull();
    first.release();
    expect(resources.reserve(4)).toBeNull();
    first.settle(true);
    const second = resources.reserve(AUDIO_PCM_BUDGET_BYTES)!;
    second.settle(true);
    expect(resources.reserve(4)).toBeNull();
    second.release();
    const third = resources.reserve(4)!;
    third.settle(false);
    third.release();
    expect(resources.reserve(AUDIO_PCM_BUDGET_BYTES)).not.toBeNull();
  });

  it('wakes a waiting view when the running decode settles', async () => {
    const resources = new AudioWaveformResources();
    const first = resources.reserve(4)!;
    let woke = false;
    const waiting = resources.whenIdle().then(() => (woke = true));
    await Promise.resolve();
    expect(woke).toBe(false);
    first.settle(true);
    await waiting;
    expect(resources.reserve(4)).not.toBeNull();
  });

  it('evicts least recently used peaks and never caches PCM buffers', () => {
    const resources = new AudioWaveformResources();
    const peaks = new Float32Array(AUDIO_PEAK_BUCKETS * 2);
    for (let index = 0; index < 64; index++) resources.cachePeaks(String(index), peaks);
    expect(resources.getPeaks('0')).toBe(peaks);
    resources.cachePeaks('64', peaks);
    expect(resources.getPeaks('1')).toBeUndefined();
    expect(resources.getPeaks('0')).toBe(peaks);
    resources.cachePeaks('oversized', new Float32Array(10000));
    expect(resources.getPeaks('oversized')).toBeUndefined();
    const large = new Float32Array(10000);
    resources.cachePeaks('view', large.subarray(0, AUDIO_PEAK_BUCKETS * 2));
    expect(resources.getPeaks('view')?.buffer.byteLength).toBe(4096);
  });

  it('aggregates both channels into compact actual min/max buckets', () => {
    const left = new Float32Array(1024).fill(0.25);
    const right = new Float32Array(1024).fill(0.5);
    right[0] = -0.75;
    const buffer = {
      length: left.length,
      numberOfChannels: 2,
      getChannelData: (channel: number) => (channel === 0 ? left : right),
    } as AudioBuffer;
    const peaks = calculateAudioPeaks(buffer);
    expect(peaks.byteLength).toBe(4096);
    expect(Array.from(peaks.slice(0, 4))).toEqual([-0.75, 0.5, 0.25, 0.5]);
  });

  it('starts the seam audition three seconds before the loop end, clamped to zero', () => {
    expect(audioLoopPreviewOffset(12000)).toBe(9);
    expect(audioLoopPreviewOffset(1000)).toBe(0);
  });
});

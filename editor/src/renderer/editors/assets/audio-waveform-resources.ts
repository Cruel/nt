import {
  AUDIO_PCM_BUDGET_BYTES,
  AUDIO_PEAK_BUCKETS,
  AUDIO_PEAK_CACHE_LIMIT,
} from '../../../shared/audio-waveform';

export class AudioWaveformResources {
  private reservedBytes = 0;
  private isDecoding = false;
  private idle: Array<() => void> = [];
  private readonly peaks = new Map<string, Float32Array>();

  reserve(bytes: number) {
    if (
      this.isDecoding ||
      !Number.isSafeInteger(bytes) ||
      bytes <= 0 ||
      bytes > AUDIO_PCM_BUDGET_BYTES - this.reservedBytes
    )
      return null;
    this.isDecoding = true;
    this.reservedBytes += bytes;
    let pending = true;
    let released = false;
    return {
      // Cancellation does not release an in-flight decode's reservation.
      settle: (retainBuffer: boolean) => {
        if (!pending) return;
        pending = false;
        this.isDecoding = false;
        if (!retainBuffer || released) this.reservedBytes -= bytes;
        if (!retainBuffer) released = true;
        for (const resume of this.idle.splice(0)) resume();
      },
      release: () => {
        if (released) return;
        released = true;
        if (!pending) this.reservedBytes -= bytes;
      },
    };
  }

  get decoding() {
    return this.isDecoding;
  }

  /** Resolves once no decode is running, so a second view of an Asset can take its turn. */
  whenIdle(): Promise<void> {
    return this.isDecoding ? new Promise((resolve) => this.idle.push(resolve)) : Promise.resolve();
  }

  getPeaks(hash: string) {
    const value = this.peaks.get(hash);
    if (value) {
      this.peaks.delete(hash);
      this.peaks.set(hash, value);
    }
    return value;
  }

  cachePeaks(hash: string, peaks: Float32Array) {
    if (peaks.length !== AUDIO_PEAK_BUCKETS * 2) return;
    this.peaks.delete(hash);
    // A view of a decoded channel must never pin its large backing allocation.
    this.peaks.set(hash, peaks.byteLength === peaks.buffer.byteLength ? peaks : peaks.slice());
    while (this.peaks.size > AUDIO_PEAK_CACHE_LIMIT) {
      this.peaks.delete(this.peaks.keys().next().value!);
    }
  }
}

export const audioWaveformResources = new AudioWaveformResources();

export function calculateAudioPeaks(buffer: AudioBuffer): Float32Array {
  const peaks = new Float32Array(AUDIO_PEAK_BUCKETS * 2);
  const channels = Array.from({ length: buffer.numberOfChannels }, (_, channel) =>
    buffer.getChannelData(channel),
  );
  for (let bucket = 0; bucket < AUDIO_PEAK_BUCKETS; bucket++) {
    const start = Math.floor((bucket * buffer.length) / AUDIO_PEAK_BUCKETS);
    const end = Math.floor(((bucket + 1) * buffer.length) / AUDIO_PEAK_BUCKETS);
    if (start === end) continue;
    let minimum = Infinity;
    let maximum = -Infinity;
    for (const samples of channels) {
      for (let index = start; index < end; index++) {
        minimum = Math.min(minimum, samples[index]!);
        maximum = Math.max(maximum, samples[index]!);
      }
    }
    peaks[bucket * 2] = minimum;
    peaks[bucket * 2 + 1] = maximum;
  }
  return peaks;
}

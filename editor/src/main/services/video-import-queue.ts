import type {
  VideoPreparationStatus,
  VideoSourceTimingResult,
} from '../../shared/prepared-media-contracts';
import { invokeNovelTeaNativeOperation } from '../../shared/noveltea-cli-subprocess';
import { videoSourceTimingResultSchema } from '../../shared/prepared-media';

interface Job {
  projectRoot: string;
  session: string;
  sourcePath: string;
  revision: string;
}

interface Entry {
  job: Job;
  status: VideoPreparationStatus;
  demanded: boolean;
  visibleUntil?: number;
  timing?: VideoSourceTimingResult;
}
async function prepare(job: Job) {
  return videoSourceTimingResultSchema.parse(
    await invokeNovelTeaNativeOperation('prepare-import-video', {
      projectRoot: job.projectRoot,
      sourcePath: job.sourcePath,
      revision: job.revision,
    }),
  );
}

export class VideoImportQueue {
  private readonly entries = new Map<string, Entry>();
  private running = 0;
  invalidate() {
    this.entries.clear();
  }
  private session?: string;
  constructor(
    private readonly encode: (job: Job) => Promise<VideoSourceTimingResult> = prepare,
    private readonly current: (session: string) => boolean = () => true,
  ) {}

  status(job: Job) {
    const entry = this.lookup(job);
    // Explorer only polls mounted rows. Expire the priority when a row scrolls away.
    if (entry) entry.visibleUntil = Date.now() + 2500;
    return entry?.status ?? { state: 'idle' as const };
  }
  timing(job: Job) {
    return this.lookup(job)?.timing;
  }
  private lookup(job: Job) {
    const entry = this.entries.get(job.sourcePath);
    return this.session === job.session && entry?.job.revision === job.revision ? entry : undefined;
  }
  request(job: Job, demanded = false, preview?: Partial<VideoPreparationStatus>) {
    if (this.session !== job.session) {
      this.entries.clear();
      this.session = job.session;
    }
    let entry = this.lookup(job);
    if (!entry) {
      const tooLarge = (preview?.width ?? 0) > 8192 || (preview?.height ?? 0) > 8192;
      entry = {
        job,
        demanded,
        status: tooLarge
          ? {
              ...preview,
              state: 'failed',
              message: 'Video dimensions exceed the 8192 × 8192 playback limit.',
            }
          : { ...preview, state: 'queued' },
      };
      this.entries.set(job.sourcePath, entry);
    }
    if (demanded) entry.demanded = true;
    this.pump();
    return entry.status;
  }
  private pump() {
    // Reserve one additional, thread-limited slot only for interactive requests.
    if (this.running >= 2) return;
    let next: Entry | undefined;
    const now = Date.now();
    for (const entry of this.entries.values()) {
      if (entry.status.state !== 'queued') continue;
      if (entry.demanded) {
        next = entry;
        break;
      }
      if (
        !this.running &&
        (!next || ((entry.visibleUntil ?? 0) > now && (next.visibleUntil ?? 0) <= now))
      )
        next = entry;
    }
    if (next && this.current(next.job.session)) void this.run(next);
  }
  private async run(entry: Entry) {
    this.running++;
    entry.status.state = 'preparing';
    try {
      entry.timing = await this.encode(entry.job);
      entry.status.endpointMs = entry.timing.endpointMs;
      entry.status.state = 'ready';
    } catch (error) {
      entry.status.state = 'failed';
      entry.status.message = error instanceof Error ? error.message.slice(0, 1024) : String(error);
    } finally {
      this.running--;
      this.pump();
    }
  }
}

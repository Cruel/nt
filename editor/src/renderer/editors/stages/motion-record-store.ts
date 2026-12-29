import { create } from 'zustand';
import type { CompositionValue } from './CompositionInputControl';
import type { UnrecordedReason } from './motion-record';

export interface MotionTimelineState {
  /** The selected inline track, or null while a catalog track or nothing is selected. */
  track: string | null;
  /** Position of the playhead on the preview clock. */
  timeMs: number;
  recording: boolean;
  /** Each new value stops the preview at the playhead. */
  hold: number;
  /** A Composition's test values, which may set the rate of an entry. */
  testInputs?: Readonly<Record<string, CompositionValue>>;
  /** Why the last recorded edit changed the base value instead. */
  unrecorded: UnrecordedReason | null;
}

export const idleTimeline: MotionTimelineState = {
  track: null,
  timeMs: 0,
  recording: false,
  hold: 0,
  unrecorded: null,
};

interface MotionRecordStore {
  timelines: Readonly<Record<string, MotionTimelineState>>;
  update: (owner: string, patch: Partial<MotionTimelineState>) => void;
  remove: (owner: string) => void;
}

export const motionOwnerKey = (collection: 'stages' | 'compositions', id: string) =>
  `${collection}/${id}`;

/** What each open timeline points at. It is never saved and never enters Undo. */
export const useMotionRecordStore = create<MotionRecordStore>((set) => ({
  timelines: {},
  update: (owner, patch) =>
    set(({ timelines }) => {
      const current = timelines[owner] ?? idleTimeline;
      const changed = (Object.keys(patch) as (keyof MotionTimelineState)[]).some(
        (key) => patch[key] !== current[key],
      );
      return changed ? { timelines: { ...timelines, [owner]: { ...current, ...patch } } } : {};
    }),
  remove: (owner) =>
    set(({ timelines }) => {
      const { [owner]: _removed, ...rest } = timelines;
      return { timelines: rest };
    }),
}));

export const motionTimeline = (owner: string): MotionTimelineState =>
  useMotionRecordStore.getState().timelines[owner] ?? idleTimeline;

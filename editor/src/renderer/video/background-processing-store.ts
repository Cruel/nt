import { create } from 'zustand';
import {
  EMPTY_BACKGROUND_PROCESSING_SNAPSHOT,
  type BackgroundProcessingSnapshot,
} from '../../shared/background-processing';

interface BackgroundProcessingState {
  snapshot: BackgroundProcessingSnapshot;
  setSnapshot: (snapshot: BackgroundProcessingSnapshot) => void;
  refresh: (projectSessionId?: string | null) => Promise<void>;
  reset: () => void;
}

export const useBackgroundProcessingStore = create<BackgroundProcessingState>()((set) => ({
  snapshot: EMPTY_BACKGROUND_PROCESSING_SNAPSHOT,
  setSnapshot: (snapshot) => set({ snapshot }),
  refresh: async (projectSessionId = null) => {
    try {
      const next = await window.noveltea.videoPreparationSnapshot(projectSessionId);
      set({ snapshot: next });
    } catch {
      /* Ignore refresh errors when no session is active. */
    }
  },
  reset: () => set({ snapshot: EMPTY_BACKGROUND_PROCESSING_SNAPSHOT }),
}));

export function subscribeBackgroundProcessingEvents(): () => void {
  if (typeof window === 'undefined' || !window.noveltea?.onVideoPreparationEvent) {
    return () => undefined;
  }
  return window.noveltea.onVideoPreparationEvent((snapshot) => {
    useBackgroundProcessingStore.getState().setSnapshot(snapshot);
  });
}

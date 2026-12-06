import { useEffect } from 'react';
import { usePreferencesStore } from '@/stores/preferences-store';
import type { WorldViewportStyle } from '../../shared/preview-protocol';

/** Style is sent independently of configuration and document publication. */
export function useWorldViewportStyle(
  send:
    | ((
        style: WorldViewportStyle,
        showHitRegions: boolean,
        fadeHitRegions?: boolean,
        canvasStyle?: WorldViewportStyle,
      ) => Promise<unknown>)
    | null,
  showHitRegions = false,
  onError?: (message: string) => void,
  generation?: string | null,
  fadeHitRegions = false,
) {
  useEffect(() => {
    if (!send) return;
    let disposed = false;
    let frame: number | undefined;
    let sequence = 0;
    const publish = () => {
      frame = undefined;
      const current = ++sequence;
      void send(
        usePreferencesStore.getState().worldViewportStyle,
        showHitRegions,
        fadeHitRegions,
        usePreferencesStore.getState().canvasViewportStyle,
      ).catch((error) => {
        if (!disposed && current === sequence)
          onError?.(error instanceof Error ? error.message : String(error));
      });
    };
    const unsubscribe = usePreferencesStore.subscribe((state, previous) => {
      if (
        state.worldViewportStyle === previous.worldViewportStyle &&
        state.canvasViewportStyle === previous.canvasViewportStyle
      )
        return;
      ++sequence;
      if (frame === undefined) frame = requestAnimationFrame(publish);
    });
    publish();
    return () => {
      disposed = true;
      unsubscribe();
      if (frame !== undefined) cancelAnimationFrame(frame);
    };
  }, [send, showHitRegions, onError, generation, fadeHitRegions]);
}

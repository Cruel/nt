import { useCallback, useLayoutEffect, useMemo, useRef, useState } from 'react';
import { useProjectStore } from '@/project/project-store';
import type { EnginePreviewSession, PreviewShortcutMode } from '../../shared/preview-protocol';
import type { PreviewWheelPolicy } from '../../shared/preview-wheel-routing';

function appendSessionParams(
  url: string,
  params: Record<string, string | number | boolean | undefined>,
) {
  const next = new URL(url);
  for (const [key, value] of Object.entries(params)) {
    if (value !== undefined) next.searchParams.set(key, String(value));
  }
  return next.toString();
}

export type EnginePreviewSource = { kind: 'project' } | { kind: 'builtin'; scene: 'viewport-demo' };

interface EnginePreviewHostOptions {
  embedded: boolean;
  wheelPolicy?: PreviewWheelPolicy;
  audioEnabled?: boolean;
  source?: EnginePreviewSource;
  shortcutFrameMode?: PreviewShortcutMode;
}

export function useEnginePreviewHost({
  embedded,
  wheelPolicy = 'preview-input',
  audioEnabled = false,
  source,
  shortcutFrameMode = 'interactive',
}: EnginePreviewHostOptions) {
  const [initialShortcutFrameMode] = useState(shortcutFrameMode);
  const scene = source?.kind === 'builtin' ? source.scene : null;
  const projectSessionId = useProjectStore((state) => (scene ? null : state.projectSessionId));
  const sourceKey = scene ? `builtin:${scene}` : `project:${projectSessionId ?? ''}`;
  const [loaded, setLoaded] = useState<{ sourceKey: string; session: EnginePreviewSession } | null>(
    null,
  );
  const session = loaded?.sourceKey === sourceKey ? loaded.session : null;
  const [iframeKey, setIframeKey] = useState(0);
  const iframeRef = useRef<HTMLIFrameElement | null>(null);
  const currentSource = useRef<{ key: string; sequence: number; live: boolean } | null>(null);
  useLayoutEffect(() => {
    const acquisition = { key: sourceKey, sequence: 0, live: true };
    currentSource.current = acquisition;
    return () => {
      acquisition.live = false;
    };
  }, [sourceKey]);

  const loadSession = useCallback(
    async (reload = false) => {
      const acquisition = currentSource.current;
      if (!acquisition?.live || acquisition.key !== sourceKey)
        throw new Error('Preview host acquisition was superseded.');
      if (!scene && !projectSessionId)
        throw new Error('Engine preview requires an active Project session.');
      const request = ++acquisition.sequence;
      const nextSession = scene
        ? await window.noveltea.getBuiltinPreviewSession(scene)
        : reload
          ? await window.noveltea.reloadEnginePreview(projectSessionId!)
          : await window.noveltea.getEnginePreviewSession(projectSessionId!);
      if (!acquisition.live || request !== acquisition.sequence)
        throw new Error('Preview host acquisition was superseded.');
      setLoaded({ sourceKey, session: nextSession });
      setIframeKey((key) => key + 1);
      return nextSession;
    },
    [projectSessionId, scene, sourceKey],
  );

  const iframeSrc = useMemo(() => {
    if (!session) return null;
    if (!embedded && audioEnabled) return session.url;
    return appendSessionParams(session.url, {
      demo: embedded ? 'none' : undefined,
      noImgui: embedded ? '1' : undefined,
      wheelPolicy: embedded ? wheelPolicy : undefined,
      audio: audioEnabled ? undefined : 0,
      previewShortcuts:
        !scene &&
        embedded &&
        (initialShortcutFrameMode === 'edit' || initialShortcutFrameMode === 'passive-preview')
          ? initialShortcutFrameMode
          : undefined,
    });
  }, [audioEnabled, embedded, initialShortcutFrameMode, scene, session, wheelPolicy]);

  return useMemo(
    () => ({
      iframeRef,
      iframeKey,
      iframeSrc,
      session,
      loadSession,
    }),
    [iframeKey, iframeSrc, loadSession, session],
  );
}

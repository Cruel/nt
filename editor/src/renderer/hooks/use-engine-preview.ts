import { useCallback, useMemo } from 'react';
import { useEnginePreviewHost, type EnginePreviewSource } from '@/hooks/use-engine-preview-host';
import { usePreviewTransport } from '@/hooks/use-preview-transport';
import type { PreviewToEditorMessage } from '../../shared/preview-protocol';
import type { PreviewWheelPolicy } from '../../shared/preview-wheel-routing';

export function useEnginePreview({
  embedded = false,
  onReady,
  onMessage,
  onError,
  timeoutMs = 5000,
  wheelPolicy,
  audioEnabled = false,
  source,
}: {
  embedded?: boolean;
  onReady: () => void;
  onMessage: (message: PreviewToEditorMessage) => void | boolean;
  onError: (message: string) => void;
  timeoutMs?: number;
  wheelPolicy?: PreviewWheelPolicy;
  audioEnabled?: boolean;
  source?: EnginePreviewSource;
}) {
  const host = useEnginePreviewHost({ embedded, wheelPolicy, audioEnabled, source });
  const { iframeRef, iframeKey, iframeSrc, session, loadSession: loadHostSession } = host;
  const transport = usePreviewTransport({
    iframeRef,
    session,
    onReady,
    onMessage,
    onError,
    timeoutMs,
    measureProjectViewport: source?.kind !== 'builtin',
  });
  const loadSession = useCallback(
    (reload = false) => {
      transport.cleanupPort();
      return loadHostSession(reload);
    },
    [loadHostSession, transport],
  );

  return useMemo(
    () => ({
      ...transport,
      iframeRef,
      iframeKey,
      iframeSrc,
      session,
      loadSession,
      cleanupPort: transport.cleanupPort,
    }),
    [iframeKey, iframeRef, iframeSrc, loadSession, session, transport],
  );
}

export type EnginePreviewController = ReturnType<typeof useEnginePreview>;

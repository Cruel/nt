// Browser entrypoint for the Electron viewport certification. It uses the
// actual editor input surface, event routing and preview transport hook.
import { useEffect, useRef } from 'react';
import { usePreferencesStore } from '../src/renderer/stores/preferences-store';
import { createRoot } from 'react-dom/client';
import { usePreviewTransport } from '../src/renderer/hooks/use-preview-transport';
import type { EnginePreviewController } from '../src/renderer/hooks/use-engine-preview';
import { StageViewportInputSurface } from '../src/renderer/preview/StageViewportInputSurface';
import { dispatchStageViewportEvent } from '../src/renderer/preview/stage-viewport-events';
import type { PreviewToEditorMessage, StageViewportInput } from '../src/shared/preview-protocol';

const session = {
  url: '/index.html?sessionToken=cert-host',
  origin: location.origin,
  sessionToken: 'cert-host',
};
const routeId = 'cert-host-route';
const witness = {
  ready: false,
  savedCameraPreferences: () => usePreferencesStore.getState().cameraPreview,
  messages: [] as PreviewToEditorMessage[],
  inputs: [] as StageViewportInput[],
  cameraPreferences: [] as (
    | import('../src/shared/camera-preview-preferences').CameraPreviewPlacement
    | null
  )[],
  errors: [] as string[],
  transport: null as ReturnType<typeof usePreviewTransport> | null,
};
Object.assign(window, { hostWitness: witness });
// Preserve the native method descriptor; the wrapper forwards its receiver.
const postMessage = Object.getOwnPropertyDescriptor(MessagePort.prototype, 'postMessage')!
  .value as typeof MessagePort.prototype.postMessage;
MessagePort.prototype.postMessage = function (message, ...args: unknown[]) {
  if (message?.type === 'stage-viewport-input') witness.inputs.push(message);
  if (message?.type === 'set-stage-camera-preview')
    witness.cameraPreferences.push(message.preferences);
  Reflect.apply(postMessage, this, [message, ...args]);
};

function Host() {
  const iframeRef = useRef<HTMLIFrameElement>(null);
  const transport = usePreviewTransport({
    iframeRef,
    session,
    onReady: () => {
      witness.ready = true;
    },
    onError: (error) => witness.errors.push(error),
    onMessage: (message) => {
      witness.messages.push(message);
      if (message.type === 'stage-viewport-hover' || message.type === 'stage-viewport-drag')
        return dispatchStageViewportEvent(routeId, message);
    },
  });
  useEffect(() => {
    witness.transport = transport;
  }, [transport]);
  return (
    <>
      <iframe ref={iframeRef} src={session.url} title="Engine" />
      <StageViewportInputSurface
        controller={transport as unknown as EnginePreviewController}
        routeId={routeId}
        ownerTabId="cert-host"
        visible
        activate={() => {}}
      />
    </>
  );
}

createRoot(document.getElementById('host')!).render(<Host />);

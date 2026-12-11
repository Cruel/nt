import { createRoot } from 'react-dom/client';
import { useState } from 'react';
import { WorldViewportSettings } from '../src/renderer/components/WorldViewportSettings';
import { useProjectStore } from '../src/renderer/project/project-store';
import { usePreviewManagerStore } from '../src/renderer/preview/preview-manager-store';
import { initEditorI18n } from '../src/renderer/i18n';

// Hold only the first released delta at the real MessageChannel boundary.
// Native pointer handling and speculative overlays continue independently.
const originalPost = Object.getOwnPropertyDescriptor(MessagePort.prototype, 'postMessage')!
  .value as typeof MessagePort.prototype.postMessage;
const observed = new WeakSet<MessagePort>();
const witness = {
  holdDelta: false,
  held: null as (() => void) | null,
  outgoing: [] as Record<string, unknown>[],
  incoming: [] as Record<string, unknown>[],
  projectBefore: useProjectStore.getState(),
  managerBefore: usePreviewManagerStore.getState(),
  storesUnchanged: () =>
    useProjectStore.getState() === witness.projectBefore &&
    usePreviewManagerStore.getState() === witness.managerBefore,
};
Object.assign(window, { builtinWitness: witness });
MessagePort.prototype.postMessage = function (message, ...args: unknown[]) {
  if (!observed.has(this)) {
    observed.add(this);
    this.addEventListener('message', (event) => {
      if (event.data?.type) witness.incoming.push(event.data);
    });
  }
  if (message?.type) witness.outgoing.push(message);
  if (message?.type === 'apply-stage-transform-delta' && witness.holdDelta) {
    witness.holdDelta = false;
    witness.held = () => {
      witness.held = null;
      Reflect.apply(originalPost, this, [message, ...args]);
    };
    return;
  }
  Reflect.apply(originalPost, this, [message, ...args]);
};

function Witness() {
  const [visible, setVisible] = useState(true);
  const [mounted, setMounted] = useState(false);
  return (
    <>
      <button id="visibility" onClick={() => setVisible((v) => !v)}>
        Visibility
      </button>
      <button id="mount" onClick={() => setMounted((v) => !v)}>
        Mount
      </button>
      {mounted && <WorldViewportSettings visible={visible} />}
    </>
  );
}

void initEditorI18n({ language: 'en-US' }).then(() => {
  createRoot(document.getElementById('host')!).render(<Witness />);
});

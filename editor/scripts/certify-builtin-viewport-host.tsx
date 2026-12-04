import { createRoot } from 'react-dom/client';
import { useState } from 'react';
import { BuiltinViewportPreview } from '../src/renderer/preview/BuiltinViewportPreview';

function Witness() {
  const [visible, setVisible] = useState(true);
  const [mounted, setMounted] = useState(true);
  return (
    <>
      <button id="visibility" onClick={() => setVisible((v) => !v)}>
        Visibility
      </button>
      <button id="mount" onClick={() => setMounted((v) => !v)}>
        Mount
      </button>
      {mounted && <BuiltinViewportPreview visible={visible} />}
    </>
  );
}

createRoot(document.getElementById('host')!).render(<Witness />);

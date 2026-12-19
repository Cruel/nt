import { HotkeysProvider, useHotkeys } from '@tanstack/react-hotkeys';
import { useEffect, useId, useState, type ReactNode } from 'react';
import {
  EDITOR_HOTKEYS,
  EDITOR_HOTKEY_IDS,
  EDITOR_HOTKEY_METADATA,
  electronPlatformToHotkeyPlatform,
  toTanStackCustomHotkeys,
} from '../../shared/editor-hotkeys';
import { usePreferencesStore } from '@/stores/preferences-store';
import { dispatchEditorHotkey } from './editor-hotkey-dispatcher';

function EditorHotkeyBindings() {
  useHotkeys(
    EDITOR_HOTKEY_IDS.filter((id) => {
      const metadata = EDITOR_HOTKEY_METADATA[id];
      return metadata.owner === 'renderer' && metadata.scope !== 'viewport-edit';
    }).map((id) => ({
      hotkey: EDITOR_HOTKEYS[id],
      callback: (event: KeyboardEvent) => {
        dispatchEditorHotkey(id, event);
      },
      options: {
        scope: 'editor',
        preventDefault: false,
        stopPropagation: false,
        target: window,
      },
    })),
  );
  useEffect(() => window.noveltea.onEditorShortcut(dispatchEditorHotkey), []);
  return null;
}

export function EditorHotkeysProvider({ children }: { children: ReactNode }) {
  const overrides = usePreferencesStore((state) => state.hotkeys);
  const [platform, setPlatform] = useState<ReturnType<typeof electronPlatformToHotkeyPlatform>>();
  useEffect(() => {
    let active = true;
    void window.noveltea.getAppInfo?.().then((info) => {
      if (active) setPlatform(electronPlatformToHotkeyPlatform(info.platform));
    });
    return () => {
      active = false;
    };
  }, []);
  return (
    <HotkeysProvider
      appHotkeys={EDITOR_HOTKEYS}
      customHotkeys={toTanStackCustomHotkeys(overrides)}
      defaultOptions={{ platform, hotkey: { ignoreDefaultPrevented: true } }}
      scope="editor"
    >
      <EditorHotkeyBindings />
      {children}
    </HotkeysProvider>
  );
}

export function ModalHotkeyScope({ children }: { children: ReactNode }) {
  const scope = useId();
  return (
    <HotkeysProvider scope={scope} exclusive>
      {children}
    </HotkeysProvider>
  );
}

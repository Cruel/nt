import { HotkeysProvider, useHotkeys } from '@tanstack/react-hotkeys';
import type { CustomHotkeys } from '@tanstack/hotkeys';
import { useCallback, useEffect, useId, useMemo, useState, type ReactNode } from 'react';
import {
  EDITOR_HOTKEYS,
  EDITOR_HOTKEY_IDS,
  EDITOR_HOTKEY_METADATA,
  electronPlatformToHotkeyPlatform,
  toTanStackCustomHotkeys,
  type EditorHotkeyOverrides,
} from '../../shared/editor-hotkeys';
import { usePreferencesStore } from '@/stores/preferences-store';
import { dispatchEditorHotkey } from './editor-hotkey-dispatcher';

const RENDERER_HOTKEY_IDS = EDITOR_HOTKEY_IDS.filter((id) => {
  const metadata = EDITOR_HOTKEY_METADATA[id];
  return metadata.owner === 'renderer' && metadata.scope !== 'viewport-edit';
});

function EditorHotkeyBindings() {
  useHotkeys(
    RENDERER_HOTKEY_IDS.map((id) => ({
      hotkey: EDITOR_HOTKEYS[id],
      callback: (event: KeyboardEvent) => {
        dispatchEditorHotkey(id, event);
      },
      options: {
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
  const customHotkeys = useMemo(() => toTanStackCustomHotkeys(overrides), [overrides]);
  const defaultOptions = useMemo(
    () => ({
      platform,
      hotkey: { ignoreDefaultPrevented: true },
      formatForDisplay: platform === 'mac' ? { separatorToken: '' } : undefined,
    }),
    [platform],
  );
  const handleCustomHotkeysChange = useCallback((next: CustomHotkeys<typeof EDITOR_HOTKEYS>) => {
    usePreferencesStore.getState().setHotkeyOverrides(next as EditorHotkeyOverrides);
  }, []);
  return (
    <HotkeysProvider
      appHotkeys={EDITOR_HOTKEYS}
      customHotkeys={customHotkeys}
      onCustomHotkeysChange={handleCustomHotkeysChange}
      defaultOptions={defaultOptions}
    >
      <HotkeysProvider scope="workbench">
        <EditorHotkeyBindings />
        {children}
      </HotkeysProvider>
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

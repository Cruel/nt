import { detectPlatform, type HotkeyChord, type HotkeyPlatform } from '@tanstack/hotkeys';
import { useDefaultHotkeysOptions, useFormatForDisplay } from '@tanstack/react-hotkeys';
import { useCallback } from 'react';
import { resolvePrimaryEditorHotkey, type EditorHotkeyId } from '../../shared/editor-hotkeys';
import { usePreferencesStore } from '@/stores/preferences-store';

export type OsClipboardHotkeyChord = 'Mod+X' | 'Mod+C' | 'Mod+V';

export function useHotkeyPlatform(): HotkeyPlatform {
  return useDefaultHotkeysOptions().platform ?? detectPlatform();
}

export function useFormatHotkeyChord(): (chord: HotkeyChord | null | undefined) => string | null {
  const formatForDisplay = useFormatForDisplay();
  const platform = useHotkeyPlatform();
  return useCallback(
    (chord: HotkeyChord | null | undefined) => {
      if (!chord) return null;
      const formatted = formatForDisplay(
        chord,
        platform === 'mac' ? { platform, separatorToken: '' } : { platform },
      );
      return formatted || null;
    },
    [formatForDisplay, platform],
  );
}

export function useCommandHotkeyLabels(): (id: EditorHotkeyId) => string | null {
  const overrides = usePreferencesStore((state) => state.hotkeys);
  const platform = useHotkeyPlatform();
  const formatChord = useFormatHotkeyChord();
  return useCallback(
    (id: EditorHotkeyId) => {
      const primary = resolvePrimaryEditorHotkey(id, overrides, platform);
      return formatChord(primary);
    },
    [formatChord, overrides, platform],
  );
}

export function useCommandHotkeyLabel(id: EditorHotkeyId | undefined): string | null {
  const formatCommand = useCommandHotkeyLabels();
  return id ? formatCommand(id) : null;
}

export function useOsClipboardHotkeyLabel(chord: OsClipboardHotkeyChord): string | null {
  const formatChord = useFormatHotkeyChord();
  return formatChord(chord);
}

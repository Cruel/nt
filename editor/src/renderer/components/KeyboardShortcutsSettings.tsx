import {
  detectPlatform,
  type HotkeyChord,
  type HotkeyPlatform,
  type RecorderRejection,
} from '@tanstack/hotkeys';
import {
  useDefaultHotkeysOptions,
  useFormatForDisplay,
  useHeldKeys,
  useHotkeyRecorder,
} from '@tanstack/react-hotkeys';
import { AlertTriangle, Info, RotateCcw, X } from 'lucide-react';
import { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import { useTranslation } from 'react-i18next';
import { Badge } from '@/components/ui/badge';
import { Button } from '@/components/ui/button';
import { Card, CardContent, CardHeader, CardTitle } from '@/components/ui/card';
import {
  Dialog,
  DialogContent,
  DialogDescription,
  DialogFooter,
  DialogHeader,
  DialogTitle,
} from '@/components/ui/dialog';
import { SearchInput } from '@/components/ui/search-input';
import { usePreferencesStore } from '@/stores/preferences-store';
import { useOptionalWorkbenchEditorLocation } from '@/workbench/workbench-editor-location';
import {
  EDITOR_HOTKEY_CATEGORY_LABEL_KEYS,
  EDITOR_HOTKEY_CATEGORY_ORDER,
  EDITOR_HOTKEY_IDS,
  EDITOR_HOTKEY_METADATA,
  findEditorHotkeyConflicts,
  resolveEffectiveEditorHotkeys,
  validateEditorHotkeyBinding,
  type EditorHotkeyCategory,
  type EditorHotkeyId,
  type EditorHotkeyOverrides,
  type EditorHotkeyValidationError,
} from '../../shared/editor-hotkeys';

interface PendingConflict {
  readonly targetId: EditorHotkeyId;
  readonly chord: HotkeyChord;
  readonly conflictingIds: readonly EditorHotkeyId[];
  readonly flyOverlap: boolean;
}

interface ValidationFeedback {
  readonly commandId: EditorHotkeyId;
  readonly message: string;
}

const VALIDATION_ERROR_CODES = new Set<EditorHotkeyValidationError>([
  'not-rebindable',
  'invalid-chord',
  'modifier-only',
  'modifier-or-function-key-required',
  'viewport-reserved-key',
]);

function formatHeldModifier(key: string, platform: HotkeyPlatform): string | null {
  switch (key) {
    case 'Control':
      return platform === 'mac' ? '⌃' : 'Ctrl';
    case 'Meta':
      return platform === 'mac' ? '⌘' : platform === 'windows' ? 'Win' : 'Super';
    case 'Alt':
      return platform === 'mac' ? '⌥' : 'Alt';
    case 'Shift':
      return platform === 'mac' ? '⇧' : 'Shift';
    default:
      return null;
  }
}

export function KeyboardShortcutsSettings({ visible = true }: { visible?: boolean }) {
  const { t } = useTranslation(['settings', 'common']);
  const hotkeyOverrides = usePreferencesStore((state) => state.hotkeys);
  const setHotkeyOverride = usePreferencesStore((state) => state.setHotkeyOverride);
  const setHotkeyOverrides = usePreferencesStore((state) => state.setHotkeyOverrides);
  const resetHotkeyOverride = usePreferencesStore((state) => state.resetHotkeyOverride);
  const resetAllHotkeys = usePreferencesStore((state) => state.resetAllHotkeys);

  const location = useOptionalWorkbenchEditorLocation();
  const isVisible = visible && (location?.isVisible ?? true);

  const formatForDisplay = useFormatForDisplay();
  const heldKeys = useHeldKeys();
  const defaultHotkeysOptions = useDefaultHotkeysOptions();
  const platform: HotkeyPlatform = defaultHotkeysOptions.platform ?? detectPlatform();

  const [searchQuery, setSearchQuery] = useState('');
  const [recordingId, setRecordingId] = useState<EditorHotkeyId | null>(null);
  const [validationError, setValidationError] = useState<ValidationFeedback | null>(null);
  const [pendingConflict, setPendingConflict] = useState<PendingConflict | null>(null);
  const [flyOverlapNoticeId, setFlyOverlapNoticeId] = useState<EditorHotkeyId | null>(null);
  const [resetAllDialogOpen, setResetAllDialogOpen] = useState(false);

  const recordingIdRef = useRef<EditorHotkeyId | null>(null);
  const recordingLockActiveRef = useRef(false);
  const activeRecorderRowRef = useRef<HTMLDivElement | null>(null);

  const syncMainRecordingLock = useCallback((active: boolean) => {
    if (recordingLockActiveRef.current === active) return;
    recordingLockActiveRef.current = active;
    void window.noveltea.setHotkeyRecording?.(active);
  }, []);

  const validationMessageForRejection = useCallback(
    (rejection: RecorderRejection): string => {
      if (
        rejection.reason === 'validation' &&
        rejection.message &&
        VALIDATION_ERROR_CODES.has(rejection.message as EditorHotkeyValidationError)
      ) {
        return t(`settings:shortcuts.validation.${rejection.message}`);
      }
      if (
        rejection.reason === 'whitespace' ||
        rejection.reason === 'alt-graph' ||
        rejection.reason === 'missing-code'
      ) {
        return t(`settings:shortcuts.validation.${rejection.reason}`);
      }
      return t('settings:shortcuts.validation.invalid-chord');
    },
    [t],
  );

  const recorder = useHotkeyRecorder({
    maxSteps: 1,
    platform,
    ignoreInputs: false,
    cancelOnBlur: true,
    validate: (chord, context) => {
      const targetId = recordingIdRef.current;
      if (!targetId) return false;
      const result = validateEditorHotkeyBinding(targetId, chord, context.platform);
      if (!result.valid) {
        return result.error ?? 'invalid-chord';
      }
      return true;
    },
    onRecord: (chord, context) => {
      const targetId = recordingIdRef.current;
      recordingIdRef.current = null;
      setRecordingId(null);
      setValidationError(null);
      syncMainRecordingLock(false);
      if (!targetId) return;

      const validation = validateEditorHotkeyBinding(targetId, chord, context.platform);
      const hasFlyOverlap = validation.notes.includes('viewport-fly-overlap');
      const currentOverrides = usePreferencesStore.getState().hotkeys;
      const conflicts = findEditorHotkeyConflicts(
        targetId,
        chord,
        currentOverrides,
        context.platform,
        { event: context.event },
      );

      if (conflicts.length > 0) {
        setPendingConflict({
          targetId,
          chord,
          conflictingIds: conflicts,
          flyOverlap: hasFlyOverlap,
        });
        return;
      }

      setPendingConflict(null);
      setHotkeyOverride(targetId, chord);
      setFlyOverlapNoticeId(hasFlyOverlap ? targetId : null);
    },
    onClear: () => {
      const targetId = recordingIdRef.current;
      recordingIdRef.current = null;
      setRecordingId(null);
      setValidationError(null);
      setPendingConflict(null);
      syncMainRecordingLock(false);
      if (!targetId) return;
      setHotkeyOverride(targetId, null);
      setFlyOverlapNoticeId((current) => (current === targetId ? null : current));
    },
    onCancel: () => {
      recordingIdRef.current = null;
      setRecordingId(null);
      setValidationError(null);
      syncMainRecordingLock(false);
    },
    onReject: (rejection) => {
      const targetId = recordingIdRef.current;
      if (!targetId) return;
      setValidationError({
        commandId: targetId,
        message: validationMessageForRejection(rejection),
      });
    },
  });

  const cancelActiveRecording = useCallback(() => {
    if (recordingIdRef.current === null && !recordingLockActiveRef.current) return;
    recordingIdRef.current = null;
    setRecordingId(null);
    setValidationError(null);
    recorder.cancelRecording();
    syncMainRecordingLock(false);
  }, [recorder, syncMainRecordingLock]);

  const startRecordingFor = useCallback(
    (id: EditorHotkeyId) => {
      if (!EDITOR_HOTKEY_METADATA[id].rebindable) return;
      if (recordingIdRef.current === id) {
        cancelActiveRecording();
        return;
      }
      if (recordingIdRef.current !== null) {
        recorder.stopRecording();
      }
      recordingIdRef.current = id;
      setRecordingId(id);
      setValidationError(null);
      setPendingConflict(null);
      syncMainRecordingLock(true);
      recorder.startRecording();
    },
    [cancelActiveRecording, recorder, syncMainRecordingLock],
  );

  // Cancel recording when the Settings tab or browser document becomes hidden.
  useEffect(() => {
    if (!isVisible && recordingIdRef.current !== null) {
      cancelActiveRecording();
    }
  }, [cancelActiveRecording, isVisible]);

  // Cancel recording on click-outside or document visibility change.
  useEffect(() => {
    if (recordingId === null) return;
    const handlePointerDown = (event: PointerEvent) => {
      const container = activeRecorderRowRef.current;
      if (container && event.target instanceof Node && container.contains(event.target)) {
        return;
      }
      cancelActiveRecording();
    };
    const handleVisibilityChange = () => {
      if (document.hidden) cancelActiveRecording();
    };
    document.addEventListener('pointerdown', handlePointerDown, true);
    document.addEventListener('visibilitychange', handleVisibilityChange);
    return () => {
      document.removeEventListener('pointerdown', handlePointerDown, true);
      document.removeEventListener('visibilitychange', handleVisibilityChange);
    };
  }, [cancelActiveRecording, recordingId]);

  // Unconditionally release the main recording lock on unmount.
  useEffect(() => {
    return () => {
      recordingIdRef.current = null;
      syncMainRecordingLock(false);
    };
  }, [syncMainRecordingLock]);

  const heldModifierLabel = useMemo(() => {
    const formatted = heldKeys
      .map((key) => formatHeldModifier(key, platform))
      .filter((label): label is string => label !== null);
    if (formatted.length === 0) return null;
    return formatted.join(' + ');
  }, [heldKeys, platform]);

  const hasCustomOverrides = Object.keys(hotkeyOverrides).length > 0;

  const groupedCommands = useMemo(() => {
    const normalizedQuery = searchQuery.trim().toLowerCase();
    const unboundLabel = t('settings:shortcuts.badges.unbound').toLowerCase();
    const groups: Array<{
      category: EditorHotkeyCategory;
      categoryLabel: string;
      commands: EditorHotkeyId[];
    }> = [];

    for (const category of EDITOR_HOTKEY_CATEGORY_ORDER) {
      const categoryLabel = t(`settings:${EDITOR_HOTKEY_CATEGORY_LABEL_KEYS[category]}`);
      const commands = EDITOR_HOTKEY_IDS.filter((id) => {
        const meta = EDITOR_HOTKEY_METADATA[id];
        if (meta.category !== category) return false;
        if (!normalizedQuery) return true;

        const label = t(`settings:${meta.labelKey}`).toLowerCase();
        const description = t(`settings:${meta.descriptionKey}`).toLowerCase();
        const chords = resolveEffectiveEditorHotkeys(id, hotkeyOverrides, platform);
        const formattedBindings =
          chords.length > 0
            ? chords.map((chord) => formatForDisplay(chord).toLowerCase()).join(' ')
            : `${unboundLabel} unbound`;

        return (
          label.includes(normalizedQuery) ||
          description.includes(normalizedQuery) ||
          categoryLabel.toLowerCase().includes(normalizedQuery) ||
          id.toLowerCase().includes(normalizedQuery) ||
          formattedBindings.includes(normalizedQuery)
        );
      });

      if (commands.length > 0) {
        groups.push({ category, categoryLabel, commands });
      }
    }

    return groups;
  }, [formatForDisplay, hotkeyOverrides, platform, searchQuery, t]);

  function resolveConflictAndAssign() {
    if (!pendingConflict) return;
    const next: EditorHotkeyOverrides = { ...usePreferencesStore.getState().hotkeys };
    for (const conflictId of pendingConflict.conflictingIds) {
      next[conflictId] = null;
    }
    next[pendingConflict.targetId] = pendingConflict.chord;
    setHotkeyOverrides(next);
    setFlyOverlapNoticeId(pendingConflict.flyOverlap ? pendingConflict.targetId : null);
    setPendingConflict(null);
  }

  function handleResetAllShortcuts() {
    cancelActiveRecording();
    resetAllHotkeys();
    setPendingConflict(null);
    setValidationError(null);
    setFlyOverlapNoticeId(null);
    setResetAllDialogOpen(false);
  }

  return (
    <section data-workbench-anchor="settings.shortcuts" className="grid min-w-0 gap-4">
      <div className="flex flex-wrap items-center justify-between gap-3">
        <p className="text-xs text-muted-foreground">{t('settings:shortcuts.description')}</p>
        <Button
          type="button"
          variant="outline"
          size="sm"
          disabled={!hasCustomOverrides}
          onClick={() => setResetAllDialogOpen(true)}
        >
          <RotateCcw />
          {t('settings:shortcuts.resetAll')}
        </Button>
      </div>

      <SearchInput
        value={searchQuery}
        onValueChange={setSearchQuery}
        placeholder={t('settings:shortcuts.searchPlaceholder')}
        aria-label={t('settings:shortcuts.searchAriaLabel')}
        clearAriaLabel={t('settings:shortcuts.clearSearch')}
      />

      {groupedCommands.length === 0 ? (
        <p className="rounded-md border border-dashed px-4 py-8 text-center text-xs text-muted-foreground">
          {t('settings:shortcuts.noMatches')}
        </p>
      ) : (
        <div className="grid gap-4">
          {groupedCommands.map(({ category, categoryLabel, commands }) => (
            <Card key={category} size="sm">
              <CardHeader className="gap-0">
                <CardTitle>{categoryLabel}</CardTitle>
              </CardHeader>
              <CardContent className="grid divide-y">
                {commands.map((id) => {
                  const meta = EDITOR_HOTKEY_METADATA[id];
                  const commandLabel = t(`settings:${meta.labelKey}`);
                  const commandDescription = t(`settings:${meta.descriptionKey}`);
                  const effectiveChords = resolveEffectiveEditorHotkeys(
                    id,
                    hotkeyOverrides,
                    platform,
                  );
                  const primaryChord = effectiveChords[0] ?? null;
                  const isModified = Object.hasOwn(hotkeyOverrides, id);
                  const isRecordingThis = recordingId === id;
                  const rowValidationError =
                    validationError?.commandId === id ? validationError.message : null;
                  const rowConflict = pendingConflict?.targetId === id ? pendingConflict : null;
                  const showFlyOverlapNote =
                    meta.scope === 'viewport-edit' &&
                    primaryChord !== null &&
                    (flyOverlapNoticeId === id ||
                      (isModified &&
                        validateEditorHotkeyBinding(id, primaryChord, platform).notes.includes(
                          'viewport-fly-overlap',
                        )));

                  return (
                    <div
                      key={id}
                      ref={isRecordingThis ? activeRecorderRowRef : undefined}
                      data-workbench-anchor={`settings.shortcuts.${id}`}
                      tabIndex={-1}
                      className="grid gap-2 py-3 first:pt-0 last:pb-0 focus:outline-none focus-visible:ring-2 focus-visible:ring-ring"
                    >
                      <div className="flex flex-wrap items-center justify-between gap-3">
                        <div className="min-w-0 flex-1 space-y-0.5">
                          <div className="flex flex-wrap items-center gap-1.5">
                            <span className="text-xs font-medium">{commandLabel}</span>
                            {meta.scope !== 'global' ? (
                              <Badge variant="outline" className="px-1.5 py-0 text-[10px]">
                                {t(`settings:shortcuts.scopes.${meta.scope}`)}
                              </Badge>
                            ) : null}
                            {isModified ? (
                              <Badge variant="secondary" className="px-1.5 py-0 text-[10px]">
                                {t('settings:shortcuts.badges.modified')}
                              </Badge>
                            ) : null}
                            {!meta.rebindable ? (
                              <Badge variant="outline" className="px-1.5 py-0 text-[10px]">
                                {t('settings:shortcuts.badges.nonRebindable')}
                              </Badge>
                            ) : null}
                          </div>
                          <p className="text-xs text-muted-foreground">{commandDescription}</p>
                        </div>

                        <div className="flex shrink-0 items-center gap-1.5">
                          <Button
                            type="button"
                            size="sm"
                            variant={isRecordingThis ? 'default' : 'outline'}
                            disabled={!meta.rebindable}
                            aria-label={t('settings:shortcuts.actions.record', {
                              command: commandLabel,
                            })}
                            aria-pressed={isRecordingThis}
                            onClick={() => startRecordingFor(id)}
                            className="min-w-28 justify-center font-mono text-[11px]"
                          >
                            {isRecordingThis ? (
                              heldModifierLabel ? (
                                t('settings:shortcuts.recording.held', { keys: heldModifierLabel })
                              ) : (
                                t('settings:shortcuts.recording.prompt')
                              )
                            ) : primaryChord ? (
                              <kbd className="font-mono">{formatForDisplay(primaryChord)}</kbd>
                            ) : (
                              <span className="font-sans text-muted-foreground">
                                {t('settings:shortcuts.badges.unbound')}
                              </span>
                            )}
                          </Button>

                          {meta.rebindable ? (
                            <>
                              <Button
                                type="button"
                                size="icon-sm"
                                variant="ghost"
                                disabled={effectiveChords.length === 0}
                                aria-label={t('settings:shortcuts.actions.unbindCommand', {
                                  command: commandLabel,
                                })}
                                title={t('settings:shortcuts.actions.unbind')}
                                onClick={() => {
                                  if (isRecordingThis) cancelActiveRecording();
                                  setPendingConflict((current) =>
                                    current?.targetId === id ? null : current,
                                  );
                                  setFlyOverlapNoticeId((current) =>
                                    current === id ? null : current,
                                  );
                                  setHotkeyOverride(id, null);
                                }}
                              >
                                <X className="size-3.5" />
                              </Button>

                              <Button
                                type="button"
                                size="icon-sm"
                                variant="ghost"
                                disabled={!isModified}
                                aria-label={t('settings:shortcuts.actions.resetCommand', {
                                  command: commandLabel,
                                })}
                                title={t('settings:shortcuts.actions.reset')}
                                onClick={() => {
                                  if (isRecordingThis) cancelActiveRecording();
                                  setPendingConflict((current) =>
                                    current?.targetId === id ? null : current,
                                  );
                                  setFlyOverlapNoticeId((current) =>
                                    current === id ? null : current,
                                  );
                                  resetHotkeyOverride(id);
                                }}
                              >
                                <RotateCcw className="size-3.5" />
                              </Button>
                            </>
                          ) : null}
                        </div>
                      </div>

                      {isRecordingThis ? (
                        <p className="text-[11px] text-muted-foreground">
                          {t('settings:shortcuts.recording.hint')}
                        </p>
                      ) : null}

                      {rowValidationError ? (
                        <p
                          role="alert"
                          className="flex items-center gap-1.5 text-[11px] text-destructive"
                        >
                          <AlertTriangle className="size-3.5 shrink-0" />
                          <span>{rowValidationError}</span>
                        </p>
                      ) : null}

                      {rowConflict ? (
                        <div
                          role="alert"
                          className="flex flex-wrap items-center justify-between gap-2 rounded-md border border-destructive/40 bg-destructive/5 px-3 py-2 text-xs"
                        >
                          <div className="flex items-center gap-1.5 text-foreground">
                            <AlertTriangle className="size-3.5 shrink-0 text-destructive" />
                            <span>
                              {t('settings:shortcuts.conflict.message', {
                                shortcut: formatForDisplay(rowConflict.chord),
                                commands: rowConflict.conflictingIds
                                  .map((conflictId) =>
                                    t(`settings:${EDITOR_HOTKEY_METADATA[conflictId].labelKey}`),
                                  )
                                  .join(', '),
                              })}
                            </span>
                          </div>
                          <div className="flex items-center gap-1.5">
                            <Button
                              type="button"
                              size="sm"
                              variant="outline"
                              onClick={() => setPendingConflict(null)}
                            >
                              {t('settings:shortcuts.actions.cancel')}
                            </Button>
                            <Button type="button" size="sm" onClick={resolveConflictAndAssign}>
                              {t('settings:shortcuts.actions.assignAndUnbind')}
                            </Button>
                          </div>
                        </div>
                      ) : null}

                      {showFlyOverlapNote ? (
                        <p className="flex items-center gap-1.5 text-[11px] text-muted-foreground">
                          <Info className="size-3.5 shrink-0" />
                          <span>{t('settings:shortcuts.notes.viewportFlyOverlap')}</span>
                        </p>
                      ) : null}
                    </div>
                  );
                })}
              </CardContent>
            </Card>
          ))}
        </div>
      )}

      <Dialog open={resetAllDialogOpen} onOpenChange={setResetAllDialogOpen}>
        <DialogContent className="max-w-md">
          <DialogHeader>
            <DialogTitle>{t('settings:shortcuts.resetAllDialog.title')}</DialogTitle>
            <DialogDescription>
              {t('settings:shortcuts.resetAllDialog.description')}
            </DialogDescription>
          </DialogHeader>
          <DialogFooter>
            <Button type="button" variant="outline" onClick={() => setResetAllDialogOpen(false)}>
              {t('common:actions.cancel')}
            </Button>
            <Button type="button" variant="destructive" onClick={handleResetAllShortcuts}>
              {t('settings:shortcuts.resetAllDialog.confirm')}
            </Button>
          </DialogFooter>
        </DialogContent>
      </Dialog>
    </section>
  );
}

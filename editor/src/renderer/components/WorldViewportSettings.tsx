import { useCallback, useEffect, useRef, useState } from 'react';
import { useTranslation } from 'react-i18next';
import { Button } from '@/components/ui/button';
import { ColorField } from '@/components/ui/color-field';
import { usePreferencesStore } from '@/stores/preferences-store';
import { BuiltinViewportPreview } from '@/preview/BuiltinViewportPreview';
import { useOptionalWorkbenchEditorLocation } from '@/workbench/workbench-editor-location';
import {
  CAMERA_PREVIEW_SIZE_RANGE,
  cameraPreviewVisibilityKey,
  DEFAULT_CAMERA_PREVIEW,
} from '../../shared/camera-preview-preferences';
import { resolvePrimaryEditorHotkey } from '../../shared/editor-hotkeys';
import { detectPlatform } from '@tanstack/hotkeys';
import { useDefaultHotkeysOptions, useFormatForDisplay } from '@tanstack/react-hotkeys';
import { buildSettingsTab } from '@/workbench/editor-registry';
import { navigateToWorkbenchTarget } from '@/workbench/workbench-navigation';
import { formatNumber } from '@/i18n/formatting';
import {
  WORLD_VIEWPORT_STYLE_RANGES,
  type WorldViewportStyle,
} from '../../shared/preview-protocol';

type NumericStyle = keyof typeof WORLD_VIEWPORT_STYLE_RANGES;

export function WorldViewportSettings({ visible = true }: { visible?: boolean }) {
  const { t, i18n } = useTranslation('settings');
  const cameraPreview = usePreferencesStore((s) => s.cameraPreview);
  const setCameraPreview = usePreferencesStore((s) => s.setCameraPreview);
  const hotkeyOverrides = usePreferencesStore((s) => s.hotkeys);
  const formatForDisplay = useFormatForDisplay();
  const hotkeyPlatform = useDefaultHotkeysOptions().platform ?? detectPlatform();
  const cameraPreviewShortcutChord = resolvePrimaryEditorHotkey(
    'viewport.toggleCameraPreview',
    hotkeyOverrides,
    hotkeyPlatform,
  );
  const [space, setSpace] = useState<'canvas-2d' | 'world-3d'>('world-3d');
  const visibility = cameraPreviewVisibilityKey(space);
  const location = useOptionalWorkbenchEditorLocation();
  const style = usePreferencesStore((s) =>
    space === 'canvas-2d' ? s.canvasViewportStyle : s.worldViewportStyle,
  );
  const setStyle = usePreferencesStore((s) =>
    space === 'canvas-2d' ? s.setCanvasViewportStyle : s.setWorldViewportStyle,
  );
  const reset = usePreferencesStore((s) =>
    space === 'canvas-2d' ? s.resetCanvasViewportStyle : s.resetWorldViewportStyle,
  );
  const [showHitRegions, setShowHitRegions] = useState(false);
  const [previewTolerance, setPreviewTolerance] = useState<'hidden' | 'shown' | 'fading'>('hidden');
  const toleranceTimeout = useRef<ReturnType<typeof setTimeout> | undefined>(undefined);
  const tolerancePointer = useRef<number | null>(null);
  const scheduleToleranceFade = useCallback(() => {
    clearTimeout(toleranceTimeout.current);
    if (tolerancePointer.current === null)
      toleranceTimeout.current = setTimeout(() => setPreviewTolerance('fading'), 2000);
  }, []);
  const finishToleranceGesture = useCallback(
    (event?: PointerEvent) => {
      if (
        tolerancePointer.current === null ||
        (event && event.pointerId !== tolerancePointer.current)
      )
        return;
      tolerancePointer.current = null;
      scheduleToleranceFade();
    },
    [scheduleToleranceFade],
  );
  useEffect(() => {
    const blur = () => finishToleranceGesture();
    window.addEventListener('pointerup', finishToleranceGesture, true);
    window.addEventListener('pointercancel', finishToleranceGesture, true);
    window.addEventListener('blur', blur);
    return () => {
      window.removeEventListener('pointerup', finishToleranceGesture, true);
      window.removeEventListener('pointercancel', finishToleranceGesture, true);
      window.removeEventListener('blur', blur);
      clearTimeout(toleranceTimeout.current);
    };
  }, [finishToleranceGesture]);
  const changeNumericStyle = (key: NumericStyle, value: number) => {
    if (key === 'pickTolerance' && value !== style.pickTolerance) {
      setPreviewTolerance('shown');
      scheduleToleranceFade();
    }
    setStyle({ [key]: value });
  };
  const format = (value: number) =>
    formatNumber(value, i18n.language, { maximumFractionDigits: 2 });
  const padding =
    style.pickTolerance === 0 ? 0 : Math.max(3, style.gizmoSize * style.pickTolerance);
  const canvasPadding =
    style.pickTolerance === 0 ? 0 : Math.max(3, style.gizmoSize * (42 / 80) * style.pickTolerance);
  const slider = (key: NumericStyle, step: number, multiplier = 1, suffix = '') => {
    const [min, max] = WORLD_VIEWPORT_STYLE_RANGES[key];
    const label = t(`viewport.${key}`);
    return (
      <label className="grid gap-1 text-xs" key={key}>
        <span className="flex justify-between gap-2">
          <span>{label}</span>
          <output className="tabular-nums">
            {format(style[key] * multiplier)}
            {suffix}
          </output>
        </span>
        <input
          type="range"
          aria-label={label}
          aria-valuetext={`${format(style[key] * multiplier)}${suffix}`}
          min={min * multiplier}
          max={max * multiplier}
          step={step * multiplier}
          value={style[key] * multiplier}
          onPointerDown={
            key === 'pickTolerance'
              ? (event) => {
                  if (event.button !== 0 || tolerancePointer.current !== null) return;
                  tolerancePointer.current = event.pointerId;
                  clearTimeout(toleranceTimeout.current);
                  setPreviewTolerance('shown');
                  // Keep release/cancellation observable even outside the slider.
                  event.currentTarget.setPointerCapture?.(event.pointerId);
                }
              : undefined
          }
          onLostPointerCapture={
            key === 'pickTolerance'
              ? (event) => finishToleranceGesture(event.nativeEvent)
              : undefined
          }
          onChange={(event) => changeNumericStyle(key, Number(event.target.value) / multiplier)}
          className="w-full accent-primary"
        />
      </label>
    );
  };
  const modes: WorldViewportStyle['selectionStyle'][] = ['silhouette', 'bounds', 'both'];
  return (
    <section data-workbench-anchor="settings.viewport3d" className="@container grid min-w-0 gap-4">
      <div className="flex flex-wrap items-center justify-between gap-2">
        <p className="text-xs text-muted-foreground">{t('viewport.description')}</p>
        <Button
          variant="outline"
          size="sm"
          onClick={() => {
            reset();
            setCameraPreview({
              ...DEFAULT_CAMERA_PREVIEW,
              canvasEnabled: visibility === 'canvasEnabled' ? false : cameraPreview.canvasEnabled,
              worldEnabled: visibility === 'worldEnabled' ? false : cameraPreview.worldEnabled,
            });
          }}
        >
          {t('viewport.restoreDefaults')}
        </Button>
      </div>
      <div className="grid items-start gap-4 @min-[780px]:grid-cols-[minmax(0,1fr)_minmax(260px,320px)]">
        <div className="grid min-w-0 gap-2 @min-[780px]:sticky @min-[780px]:top-0">
          <div className="flex gap-1 text-xs" role="group" aria-label={t('viewport.previewSpace')}>
            {(['canvas-2d', 'world-3d'] as const).map((value) => (
              <Button
                key={value}
                size="sm"
                variant={space === value ? 'secondary' : 'ghost'}
                aria-pressed={space === value}
                onClick={() => {
                  clearTimeout(toleranceTimeout.current);
                  tolerancePointer.current = null;
                  setPreviewTolerance('hidden');
                  setSpace(value);
                }}
              >
                {t(value === 'canvas-2d' ? 'viewport.canvas2d' : 'viewport.world3d')}
              </Button>
            ))}
          </div>
          <div key={space} className="grid min-w-0 gap-1">
            <BuiltinViewportPreview
              space={space}
              visible={visible && (location?.isVisible ?? true)}
              showHitRegions={showHitRegions || previewTolerance === 'shown'}
              fadeHitRegions={!showHitRegions && previewTolerance === 'fading'}
            />
            <p className="text-xs text-muted-foreground">
              {t(space === 'canvas-2d' ? 'viewport.canvasHint' : 'viewport.cameraHint')}
            </p>
          </div>
          <label className="flex items-center gap-2 text-xs">
            <input
              type="checkbox"
              checked={showHitRegions}
              onChange={(event) => {
                setShowHitRegions(event.target.checked);
                if (previewTolerance === 'fading') setPreviewTolerance('hidden');
              }}
            />
            {t('viewport.showHitRegions')}
          </label>
        </div>
        <div className="grid gap-4 @min-[650px]:@max-[779px]:grid-cols-2">
          <div className="grid content-start gap-3">
            <fieldset className="grid gap-2 text-xs">
              <label className="flex items-center gap-2">
                <input
                  type="checkbox"
                  checked={cameraPreview[visibility]}
                  onChange={(e) => setCameraPreview({ [visibility]: e.target.checked })}
                />
                {t('viewport.showCameraPreview')}
              </label>
              <label className="grid gap-1">
                <span className="flex justify-between">
                  <span>{t('viewport.cameraPreviewSize')}</span>
                  <output>{cameraPreview.size}%</output>
                </span>
                <input
                  type="range"
                  aria-label={t('viewport.cameraPreviewSize')}
                  min={CAMERA_PREVIEW_SIZE_RANGE.min}
                  max={CAMERA_PREVIEW_SIZE_RANGE.max}
                  step={1}
                  value={cameraPreview.size}
                  onChange={(e) => setCameraPreview({ size: Number(e.target.value) })}
                  className="w-full accent-primary"
                />
              </label>
              <div className="flex flex-wrap items-center justify-between gap-2">
                <span>{t('viewport.cameraPreviewShortcut')}</span>
                <div className="flex items-center gap-1.5">
                  <kbd className="rounded border bg-muted px-2 py-0.5 font-mono text-[11px]">
                    {cameraPreviewShortcutChord
                      ? formatForDisplay(cameraPreviewShortcutChord)
                      : t('viewport.cameraPreviewShortcutUnbound')}
                  </kbd>
                  <Button
                    type="button"
                    size="sm"
                    variant="outline"
                    onClick={() =>
                      navigateToWorkbenchTarget({
                        tab: buildSettingsTab(),
                        target: {
                          id: 'settings.shortcuts.viewport.toggleCameraPreview',
                          focus: true,
                          flash: true,
                        },
                      })
                    }
                  >
                    {t('viewport.configureShortcut')}
                  </Button>
                </div>
              </div>
            </fieldset>
            {slider('gizmoSize', 1, 1, ' px')}
            {slider('gizmoThickness', 0.05, 1, '×')}
            {slider('gizmoOpacity', 0.01, 100, '%')}
            {slider('pickTolerance', 0.01, 100, '%')}
            <p className="text-xs text-muted-foreground">
              {t('viewport.padding', {
                pixels: format(space === 'canvas-2d' ? canvasPadding : padding),
              })}
            </p>
            <p className="text-xs text-muted-foreground">{t('viewport.toleranceDescription')}</p>
          </div>
          <div className="grid content-start gap-3">
            {space === 'world-3d' && (
              <fieldset className="grid gap-1 text-xs">
                <legend className="mb-1">{t('viewport.selectionStyle')}</legend>
                <div className="flex flex-wrap gap-3">
                  {modes.map((mode) => (
                    <label key={mode} className="flex items-center gap-1">
                      <input
                        type="radio"
                        name="viewport-selection-style"
                        checked={style.selectionStyle === mode}
                        onChange={() => setStyle({ selectionStyle: mode })}
                      />
                      {t(`viewport.${mode}`)}
                    </label>
                  ))}
                </div>
              </fieldset>
            )}
            {slider('outlineWidth', 0.25, 1, ' px')}
            <div className="grid gap-1 text-xs">
              <span>{t('viewport.editableColor')}</span>
              <ColorField
                value={style.editableColor}
                ariaLabel={t('viewport.editableColor')}
                onValueChange={(color) => setStyle({ editableColor: color ?? '' })}
              />
            </div>
            <div className="grid gap-1 text-xs">
              <span>{t('viewport.readOnlyColor')}</span>
              <ColorField
                value={style.readOnlyColor}
                ariaLabel={t('viewport.readOnlyColor')}
                onValueChange={(color) => setStyle({ readOnlyColor: color ?? '' })}
              />
            </div>
            {space === 'world-3d' && (
              <label className="flex items-center gap-2 text-xs">
                <input
                  type="checkbox"
                  disabled={style.selectionStyle === 'silhouette'}
                  checked={style.occludedBounds}
                  onChange={(event) => setStyle({ occludedBounds: event.target.checked })}
                />
                {t('viewport.occludedBounds')}
              </label>
            )}
          </div>
        </div>
      </div>
    </section>
  );
}

import { useTranslation } from 'react-i18next';
import { Check, Video } from 'lucide-react';
import { Button } from '@/components/ui/button';
import type { StageTransientScrubController } from '@/preview/use-stage-transient-scrub';
import type { StageNodeData } from '../../../../shared/project-schema/authoring-spatial';
import type { StageSpace } from '../stage-node-presets';
import { ScrubNumberField } from './ScrubNumberField';

type CameraData = NonNullable<StageNodeData['camera']>;

export interface StageCameraInspectorProps {
  camera: CameraData;
  space: StageSpace;
  disabled: boolean;
  isStage: boolean;
  isActiveViewportCamera: boolean;
  transientScrub?: StageTransientScrubController;
  onCommit: (next: CameraData) => Promise<boolean>;
  onSetActiveViewportCamera?: () => Promise<boolean>;
}

export function StageCameraInspector({
  camera,
  space,
  disabled,
  isStage,
  isActiveViewportCamera,
  transientScrub,
  onCommit,
  onSetActiveViewportCamera,
}: StageCameraInspectorProps) {
  const { t } = useTranslation('workspace');
  const is2d = space === 'canvas-2d';

  const commitCamera = async (next: CameraData): Promise<boolean> => {
    if (disabled) return false;
    transientScrub?.markCommitted(true);
    const ok = await onCommit(next);
    if (!ok) transientScrub?.cancel();
    return ok;
  };

  const scrubNumericField = (
    field: 'fovDeg' | 'verticalSize' | 'zoom' | 'near' | 'far' | 'referenceSize' | 'containment',
    value: unknown,
  ) => {
    if (disabled) return;
    const current = (camera as Record<string, unknown>)[field];
    transientScrub?.previewOps([
      {
        op: current === undefined ? 'add' : 'replace',
        path: `/camera/${field}`,
        value,
      },
    ]);
  };
  const cancelScrub = transientScrub ? () => transientScrub.cancel() : undefined;
  const maybeScrub = (
    field: 'fovDeg' | 'verticalSize' | 'zoom' | 'near' | 'far' | 'referenceSize' | 'containment',
    transform?: (next: number) => unknown,
  ) =>
    transientScrub
      ? (next: number) => scrubNumericField(field, transform ? transform(next) : next)
      : undefined;

  const handleProjectionChange = (projection: CameraData['projection']) => {
    if (projection === camera.projection) return;
    if (projection === 'canvas-2d') {
      void commitCamera({ projection: 'canvas-2d', referenceSize: [1920, 1080] });
    } else if (projection === 'perspective-3d') {
      const near =
        camera.projection === 'orthographic-3d' && (camera.near ?? 0.1) > 0 ? camera.near : 0.1;
      const far =
        camera.projection === 'orthographic-3d' && camera.far !== undefined ? camera.far : 100;
      void commitCamera({ projection: 'perspective-3d', fovDeg: 50, near, far });
    } else {
      const near =
        camera.projection === 'perspective-3d' && camera.near !== undefined ? camera.near : 0.1;
      const far =
        camera.projection === 'perspective-3d' && camera.far !== undefined ? camera.far : 100;
      void commitCamera({ projection: 'orthographic-3d', verticalSize: 6, near, far });
    }
  };

  return (
    <div className="space-y-2">
      <label className="flex items-center justify-between gap-2">
        <span className="text-[11px] text-muted-foreground">
          {t('stageInspector.camera.projection')}
        </span>
        <select
          aria-label={t('stageInspector.camera.projection')}
          value={camera.projection}
          disabled={disabled || is2d}
          onChange={(event) =>
            handleProjectionChange(event.currentTarget.value as CameraData['projection'])
          }
          className="h-6 rounded border border-input bg-background px-1.5 text-xs disabled:opacity-50"
        >
          {is2d ? (
            <option value="canvas-2d">{t('stageInspector.camera.canvas2d')}</option>
          ) : (
            <>
              <option value="perspective-3d">{t('stageInspector.camera.perspective3d')}</option>
              <option value="orthographic-3d">{t('stageInspector.camera.orthographic3d')}</option>
            </>
          )}
        </select>
      </label>

      {camera.projection === 'perspective-3d' ? (
        <>
          <ScrubNumberField
            label={t('stageInspector.camera.fovDeg')}
            ariaLabel={t('stageInspector.camera.fovDeg')}
            value={camera.fovDeg ?? 50}
            min={1}
            max={179}
            step={1}
            precision={2}
            suffix="°"
            disabled={disabled}
            onScrub={maybeScrub('fovDeg')}
            onScrubCancel={cancelScrub}
            onCommit={(fovDeg) => commitCamera({ ...camera, fovDeg })}
          />
          <div className="grid grid-cols-2 gap-1.5">
            <ScrubNumberField
              label={t('stageInspector.camera.near')}
              ariaLabel={t('stageInspector.camera.near')}
              value={camera.near ?? 0.1}
              min={0.001}
              step={0.05}
              disabled={disabled}
              onScrub={maybeScrub('near')}
              onScrubCancel={cancelScrub}
              onCommit={(near) => commitCamera({ ...camera, near })}
            />
            <ScrubNumberField
              label={t('stageInspector.camera.far')}
              ariaLabel={t('stageInspector.camera.far')}
              value={camera.far ?? 100}
              min={0.01}
              step={1}
              disabled={disabled}
              onScrub={maybeScrub('far')}
              onScrubCancel={cancelScrub}
              onCommit={(far) => commitCamera({ ...camera, far })}
            />
          </div>
        </>
      ) : null}

      {camera.projection === 'orthographic-3d' ? (
        <>
          <ScrubNumberField
            label={t('stageInspector.camera.verticalSize')}
            ariaLabel={t('stageInspector.camera.verticalSize')}
            value={camera.verticalSize ?? 6}
            min={0.01}
            step={0.1}
            disabled={disabled}
            onScrub={maybeScrub('verticalSize')}
            onScrubCancel={cancelScrub}
            onCommit={(verticalSize) => commitCamera({ ...camera, verticalSize })}
          />
          <div className="grid grid-cols-2 gap-1.5">
            <ScrubNumberField
              label={t('stageInspector.camera.near')}
              ariaLabel={t('stageInspector.camera.near')}
              value={camera.near ?? 0.1}
              step={0.1}
              disabled={disabled}
              onScrub={maybeScrub('near')}
              onScrubCancel={cancelScrub}
              onCommit={(near) => commitCamera({ ...camera, near })}
            />
            <ScrubNumberField
              label={t('stageInspector.camera.far')}
              ariaLabel={t('stageInspector.camera.far')}
              value={camera.far ?? 100}
              step={1}
              disabled={disabled}
              onScrub={maybeScrub('far')}
              onScrubCancel={cancelScrub}
              onCommit={(far) => commitCamera({ ...camera, far })}
            />
          </div>
        </>
      ) : null}

      {camera.projection === 'canvas-2d' ? (
        <>
          <ScrubNumberField
            label={t('stageInspector.camera.zoom')}
            ariaLabel={t('stageInspector.camera.zoom')}
            value={camera.zoom ?? 1}
            min={0.01}
            step={0.05}
            disabled={disabled}
            onScrub={maybeScrub('zoom')}
            onScrubCancel={cancelScrub}
            onCommit={(zoom) => commitCamera({ ...camera, zoom })}
          />

          <div className="space-y-1">
            <div className="text-[11px] text-muted-foreground">
              {t('stageInspector.camera.referenceSize')}
            </div>
            <div className="grid grid-cols-2 gap-1">
              <ScrubNumberField
                label="W"
                ariaLabel={t('stageInspector.camera.referenceWidth')}
                value={camera.referenceSize?.[0] ?? 1920}
                min={1}
                step={10}
                precision={0}
                disabled={disabled}
                onScrub={maybeScrub('referenceSize', (width) => [
                  width,
                  camera.referenceSize?.[1] ?? 1080,
                ])}
                onScrubCancel={cancelScrub}
                onCommit={(width) =>
                  commitCamera({
                    ...camera,
                    referenceSize: [width, camera.referenceSize?.[1] ?? 1080],
                  })
                }
              />
              <ScrubNumberField
                label="H"
                ariaLabel={t('stageInspector.camera.referenceHeight')}
                value={camera.referenceSize?.[1] ?? 1080}
                min={1}
                step={10}
                precision={0}
                disabled={disabled}
                onScrub={maybeScrub('referenceSize', (height) => [
                  camera.referenceSize?.[0] ?? 1920,
                  height,
                ])}
                onScrubCancel={cancelScrub}
                onCommit={(height) =>
                  commitCamera({
                    ...camera,
                    referenceSize: [camera.referenceSize?.[0] ?? 1920, height],
                  })
                }
              />
            </div>
          </div>

          <div className="space-y-1">
            <div className="flex items-center justify-between">
              <span className="text-[11px] text-muted-foreground">
                {t('stageInspector.camera.containment')}
              </span>
              {camera.containment ? (
                <Button
                  type="button"
                  size="xs"
                  variant="ghost"
                  disabled={disabled}
                  onClick={() => {
                    const { containment: _old, ...rest } = camera;
                    void commitCamera(rest);
                  }}
                >
                  {t('stageInspector.layering2d.clear')}
                </Button>
              ) : (
                <Button
                  type="button"
                  size="xs"
                  variant="outline"
                  disabled={disabled}
                  onClick={() => {
                    const [w, h] = camera.referenceSize ?? [1920, 1080];
                    void commitCamera({
                      ...camera,
                      containment: { x: 0, y: 0, width: w, height: h },
                    });
                  }}
                >
                  {t('stageInspector.camera.addContainment')}
                </Button>
              )}
            </div>
            {camera.containment ? (
              <div className="grid grid-cols-2 gap-1">
                <ScrubNumberField
                  label="X"
                  ariaLabel={t('stageInspector.camera.containmentX')}
                  value={camera.containment.x}
                  step={1}
                  disabled={disabled}
                  onScrub={maybeScrub('containment', (x) => ({ ...camera.containment!, x }))}
                  onScrubCancel={cancelScrub}
                  onCommit={(x) =>
                    commitCamera({ ...camera, containment: { ...camera.containment!, x } })
                  }
                />
                <ScrubNumberField
                  label="Y"
                  ariaLabel={t('stageInspector.camera.containmentY')}
                  value={camera.containment.y}
                  step={1}
                  disabled={disabled}
                  onScrub={maybeScrub('containment', (y) => ({ ...camera.containment!, y }))}
                  onScrubCancel={cancelScrub}
                  onCommit={(y) =>
                    commitCamera({ ...camera, containment: { ...camera.containment!, y } })
                  }
                />
                <ScrubNumberField
                  label="W"
                  ariaLabel={t('stageInspector.camera.containmentWidth')}
                  value={camera.containment.width}
                  min={0.001}
                  step={1}
                  disabled={disabled}
                  onScrub={maybeScrub('containment', (width) => ({
                    ...camera.containment!,
                    width,
                  }))}
                  onScrubCancel={cancelScrub}
                  onCommit={(width) =>
                    commitCamera({ ...camera, containment: { ...camera.containment!, width } })
                  }
                />
                <ScrubNumberField
                  label="H"
                  ariaLabel={t('stageInspector.camera.containmentHeight')}
                  value={camera.containment.height}
                  min={0.001}
                  step={1}
                  disabled={disabled}
                  onScrub={maybeScrub('containment', (height) => ({
                    ...camera.containment!,
                    height,
                  }))}
                  onScrubCancel={cancelScrub}
                  onCommit={(height) =>
                    commitCamera({ ...camera, containment: { ...camera.containment!, height } })
                  }
                />
              </div>
            ) : null}
          </div>
        </>
      ) : null}

      {isStage && onSetActiveViewportCamera ? (
        <div className="pt-1">
          <Button
            type="button"
            size="xs"
            variant={isActiveViewportCamera ? 'secondary' : 'outline'}
            className="w-full justify-center gap-1.5"
            disabled={disabled || isActiveViewportCamera}
            onClick={() => void onSetActiveViewportCamera()}
          >
            {isActiveViewportCamera ? (
              <>
                <Check className="size-3 text-emerald-500" aria-hidden="true" />
                {t('stageInspector.camera.activeViewportCamera')}
              </>
            ) : (
              <>
                <Video className="size-3" aria-hidden="true" />
                {t('stageInspector.camera.setActiveViewportCamera')}
              </>
            )}
          </Button>
        </div>
      ) : null}
    </div>
  );
}

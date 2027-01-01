import { useTranslation } from 'react-i18next';
import { Check, Video } from 'lucide-react';
import { Button } from '@/components/ui/button';
import type { StageTransientScrubController } from '@/preview/use-stage-transient-scrub';
import type { StageNodeData } from '../../../../shared/project-schema/authoring-spatial';
import type { StageSpace } from '../stage-node-presets';
import { liveFields, liveMember } from './live-fields';
import { ScrubNumberField } from './ScrubNumberField';

type CameraData = NonNullable<StageNodeData['camera']>;

export interface StageCameraInspectorProps {
  camera: CameraData;
  space: StageSpace;
  pivot?: readonly number[];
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
  pivot,
  disabled,
  isStage,
  isActiveViewportCamera,
  transientScrub,
  onCommit,
  onSetActiveViewportCamera,
}: StageCameraInspectorProps) {
  const { t } = useTranslation('workspace');
  const is2d = space === 'canvas-2d';

  const live = liveFields({
    path: '/camera',
    data: camera,
    disabled,
    transientScrub,
    onCommit: (next) => (next ? onCommit(next) : Promise.resolve(false)),
  });

  const handleProjectionChange = (projection: CameraData['projection']) => {
    if (projection === camera.projection) return;
    if (projection === 'canvas-2d') {
      void live.commit({ projection: 'canvas-2d', referenceSize: [1920, 1080] });
    } else if (projection === 'perspective-3d') {
      const near =
        camera.projection === 'orthographic-3d' && (camera.near ?? 0.1) > 0 ? camera.near : 0.1;
      const far =
        camera.projection === 'orthographic-3d' && camera.far !== undefined ? camera.far : 100;
      void live.commit({ projection: 'perspective-3d', fovDeg: 50, near, far });
    } else {
      const near =
        camera.projection === 'perspective-3d' && camera.near !== undefined ? camera.near : 0.1;
      const far =
        camera.projection === 'perspective-3d' && camera.far !== undefined ? camera.far : 100;
      void live.commit({ projection: 'orthographic-3d', verticalSize: 6, near, far });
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
            min={1}
            max={179}
            step={1}
            precision={2}
            suffix="°"
            {...live.field('fovDeg', 50)}
          />
          <div className="grid grid-cols-2 gap-1.5">
            <ScrubNumberField
              label={t('stageInspector.camera.near')}
              min={0.001}
              step={0.05}
              {...live.field('near', 0.1)}
            />
            <ScrubNumberField
              label={t('stageInspector.camera.far')}
              min={0.01}
              step={1}
              {...live.field('far', 100)}
            />
          </div>
        </>
      ) : null}

      {camera.projection === 'orthographic-3d' ? (
        <>
          <ScrubNumberField
            label={t('stageInspector.camera.verticalSize')}
            min={0.01}
            step={0.1}
            {...live.field('verticalSize', 6)}
          />
          <div className="grid grid-cols-2 gap-1.5">
            <ScrubNumberField
              label={t('stageInspector.camera.near')}
              step={0.1}
              {...live.field('near', 0.1)}
            />
            <ScrubNumberField
              label={t('stageInspector.camera.far')}
              step={1}
              {...live.field('far', 100)}
            />
          </div>
        </>
      ) : null}

      {camera.projection === 'canvas-2d' ? (
        <>
          <ScrubNumberField
            label={t('stageInspector.camera.zoom')}
            min={0.01}
            step={0.05}
            {...live.field('zoom', 1)}
          />

          <div className="space-y-1">
            <div className="text-[11px] text-muted-foreground">
              {t('stageInspector.camera.referenceSize')}
            </div>
            <div className="grid grid-cols-2 gap-1">
              <ScrubNumberField
                label="W"
                ariaLabel={t('stageInspector.camera.referenceWidth')}
                min={1}
                step={10}
                precision={0}
                {...liveMember(live.field('referenceSize', [1920, 1080]), 0)}
              />
              <ScrubNumberField
                label="H"
                ariaLabel={t('stageInspector.camera.referenceHeight')}
                min={1}
                step={10}
                precision={0}
                {...liveMember(live.field('referenceSize', [1920, 1080]), 1)}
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
                    void live.commit(rest);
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
                    void live.commit({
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
                  step={1}
                  {...liveMember(live.field('containment', camera.containment!), 'x')}
                />
                <ScrubNumberField
                  label="Y"
                  ariaLabel={t('stageInspector.camera.containmentY')}
                  step={1}
                  {...liveMember(live.field('containment', camera.containment!), 'y')}
                />
                <ScrubNumberField
                  label="W"
                  ariaLabel={t('stageInspector.camera.containmentWidth')}
                  min={0.001}
                  step={1}
                  {...liveMember(live.field('containment', camera.containment!), 'width')}
                />
                <ScrubNumberField
                  label="H"
                  ariaLabel={t('stageInspector.camera.containmentHeight')}
                  min={0.001}
                  step={1}
                  {...liveMember(live.field('containment', camera.containment!), 'height')}
                />
              </div>
            ) : null}
          </div>
        </>
      ) : null}

      {pivot?.some((value) => value !== 0) ? (
        <p role="note" className="text-xs text-amber-500">
          {t('stageInspector.camera.pivotAdvisory')}
        </p>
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

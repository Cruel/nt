import { useTranslation } from 'react-i18next';
import { Button } from '@/components/ui/button';
import { Input } from '@/components/ui/input';
import { MaterialApplicationEditor } from '@/components/materials/MaterialApplicationEditor';
import { emptyMaterialApplication } from '../../../shared/project-schema/authoring-material-applications';
import { resolveMaterialData } from '../../../shared/project-schema/authoring-materials';
import type { AuthoringProject } from '../../../shared/project-schema/authoring-project';
import { stageVisualMaskIssue, type StageVisualRegion } from './stage-visual-focus-session';

export function StageVisualFocusFields({
  project,
  regions,
  selectedId,
  onSelect,
  onChange,
  onDelete,
}: {
  project: AuthoringProject;
  regions: readonly StageVisualRegion[];
  selectedId: string | null;
  onSelect: (id: string) => void;
  onChange: (region: StageVisualRegion) => void;
  onDelete: (id: string) => void;
}) {
  const { t } = useTranslation('workspace');
  const region = regions.find((item) => item.id === selectedId);
  const issue = region ? stageVisualMaskIssue(project, region) : null;
  const update = (patch: Partial<StageVisualRegion>) => {
    if (region) onChange({ ...region, ...patch });
  };
  const materials = Object.keys(project.materials).filter(
    (id) => resolveMaterialData(project, id).data?.role === 'hotspot-overlay',
  );
  const images = Object.entries(project.assets).filter(
    ([, record]) => record.data.kind === 'image',
  );
  const maskId = region?.alphaMask?.$ref.id ?? '';
  return (
    <aside
      className="min-w-0 space-y-3 bg-background p-3 text-sm"
      data-stage-visual-focus-fields=""
    >
      <div className="font-medium">{t('hotspots.focus.regions')}</div>
      <div className="space-y-1">
        {regions.map((item) => (
          <Button
            key={item.id}
            type="button"
            size="sm"
            variant={item.id === selectedId ? 'default' : 'ghost'}
            className="w-full justify-start"
            onClick={() => onSelect(item.id)}
          >
            {item.id}
          </Button>
        ))}
      </div>
      {region && (
        <>
          <label className="block space-y-1">
            <span>{t('hotspots.focus.maskAsset')}</span>
            <select
              className="w-full rounded border bg-background p-1"
              value={maskId || (region.sampleVisualAlpha ? '@visual' : '')}
              onChange={(event) => {
                const id = event.currentTarget.value;
                const {
                  alphaMask: _mask,
                  alphaThreshold: _threshold,
                  sampleVisualAlpha: _alpha,
                  maskMode: _mode,
                  maskIndex: _index,
                  ...rest
                } = region;
                onChange(
                  id === '@visual'
                    ? { ...rest, sampleVisualAlpha: true }
                    : id
                      ? {
                          ...rest,
                          alphaMask: { $ref: { collection: 'assets', id } },
                          maskMode: 'alpha',
                        }
                      : rest,
                );
              }}
            >
              <option value="">{t('hotspots.highlight.none')}</option>
              <option value="@visual">{t('hotspots.mode.alpha')}</option>
              {maskId && !images.some(([id]) => id === maskId) && (
                <option value={maskId}>{maskId}</option>
              )}
              {images.map(([id, record]) => (
                <option key={id} value={id}>
                  {record.label}
                </option>
              ))}
            </select>
          </label>
          {maskId && (
            <label className="block space-y-1">
              <span>{t('hotspots.focus.maskMode')}</span>
              <select
                className="w-full rounded border bg-background p-1"
                value={region.maskMode ?? 'alpha'}
                onChange={(event) => {
                  const mode = event.currentTarget.value as NonNullable<
                    StageVisualRegion['maskMode']
                  >;
                  const { maskIndex: _index, ...rest } = region;
                  onChange(
                    mode === 'indexed'
                      ? { ...rest, maskMode: mode, maskIndex: region.maskIndex ?? 1 }
                      : { ...rest, maskMode: mode },
                  );
                }}
              >
                <option value="alpha">{t('hotspots.mode.alpha')}</option>
                <option value="alpha-or-luminance">{t('hotspots.focus.alphaOrLuminance')}</option>
                <option value="indexed">{t('hotspots.focus.indexed')}</option>
              </select>
            </label>
          )}
          {maskId && region.maskMode === 'indexed' ? (
            <label className="block space-y-1">
              <span>{t('hotspots.focus.maskIndex')}</span>
              <Input
                type="number"
                min={1}
                max={255}
                step={1}
                value={region.maskIndex ?? 1}
                onChange={(event) => {
                  const value = event.currentTarget.valueAsNumber;
                  if (Number.isInteger(value) && value >= 1 && value <= 255)
                    update({ maskIndex: value });
                }}
              />
            </label>
          ) : (
            (maskId || region.sampleVisualAlpha) && (
              <label className="block space-y-1">
                <span>{t('hotspots.focus.alphaThreshold')}</span>
                <Input
                  type="number"
                  min={0}
                  max={1}
                  step={0.05}
                  value={region.alphaThreshold ?? 0.5}
                  onChange={(event) => {
                    const value = event.currentTarget.valueAsNumber;
                    if (Number.isFinite(value) && value >= 0 && value <= 1)
                      update({ alphaThreshold: value });
                  }}
                />
              </label>
            )
          )}
          {issue && (
            <p role="alert" className="text-xs text-destructive">
              {t(`hotspots.focus.maskIssues.${issue}`)}
            </p>
          )}
          <label className="block space-y-1">
            <span>{t('hotspots.focus.hitTolerance')}</span>
            <Input
              type="number"
              min={0}
              max={64}
              step={1}
              value={region.hitTolerance ?? 0}
              onChange={(event) => {
                const value = event.currentTarget.valueAsNumber;
                if (Number.isFinite(value) && value >= 0 && value <= 64)
                  update({ hitTolerance: value });
              }}
            />
          </label>
          <label className="block space-y-1">
            <span>{t('hotspots.fields.highlight')}</span>
            <select
              className="w-full rounded border bg-background p-1"
              value={region.highlight?.kind ?? 'none'}
              onChange={(event) => {
                const kind = event.currentTarget.value;
                if (kind === 'material') {
                  if (materials[0])
                    update({
                      highlight: {
                        kind,
                        materialApplication: emptyMaterialApplication(materials[0]),
                      },
                    });
                } else update({ highlight: { kind: kind === 'none' ? 'none' : 'default' } });
              }}
            >
              <option value="default">{t('hotspots.highlight.default')}</option>
              <option value="none">{t('hotspots.highlight.none')}</option>
              <option value="material" disabled={!materials.length}>
                {t('hotspots.highlight.material')}
              </option>
            </select>
          </label>
          {region.highlight?.kind === 'material' && (
            <MaterialApplicationEditor
              project={project}
              value={region.highlight.materialApplication}
              expectedRole="hotspot-overlay"
              allowClear={false}
              onChange={(application) => {
                if (application)
                  update({ highlight: { kind: 'material', materialApplication: application } });
              }}
            />
          )}
          <Button type="button" variant="outline" size="sm" onClick={() => onDelete(region.id)}>
            {t('hotspots.delete')}
          </Button>
        </>
      )}
    </aside>
  );
}

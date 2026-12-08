import { useTranslation } from 'react-i18next';
import { Button } from '@/components/ui/button';
import { Input } from '@/components/ui/input';
import {
  Select,
  SelectContent,
  SelectItem,
  SelectTrigger,
  SelectValue,
} from '@/components/ui/select';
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
  const maskItems = [
    { value: '', label: t('hotspots.highlight.none') },
    { value: '@visual', label: t('hotspots.mode.alpha') },
    ...(maskId && !images.some(([id]) => id === maskId) ? [{ value: maskId, label: maskId }] : []),
    ...images.map(([value, record]) => ({ value, label: record.label })),
  ];
  const modeItems = [
    { value: 'alpha', label: t('hotspots.mode.alpha') },
    { value: 'alpha-or-luminance', label: t('hotspots.focus.alphaOrLuminance') },
    { value: 'indexed', label: t('hotspots.focus.indexed') },
  ];
  const highlightItems = [
    { value: 'default', label: t('hotspots.highlight.default') },
    { value: 'none', label: t('hotspots.highlight.none') },
    { value: 'material', label: t('hotspots.highlight.material') },
  ];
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
            <Select
              items={maskItems}
              value={maskId || (region.sampleVisualAlpha ? '@visual' : '')}
              onValueChange={(id) => {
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
              <SelectTrigger className="w-full" aria-label={t('hotspots.focus.maskAsset')}>
                <SelectValue />
              </SelectTrigger>
              <SelectContent>
                {maskItems.map(({ value, label }) => (
                  <SelectItem key={value} value={value}>
                    {label}
                  </SelectItem>
                ))}
              </SelectContent>
            </Select>
          </label>
          {maskId && (
            <label className="block space-y-1">
              <span>{t('hotspots.focus.maskMode')}</span>
              <Select
                items={modeItems}
                value={region.maskMode ?? 'alpha'}
                onValueChange={(value) => {
                  if (value === null) return;
                  const mode = value as NonNullable<StageVisualRegion['maskMode']>;
                  const { maskIndex: _index, ...rest } = region;
                  onChange(
                    mode === 'indexed'
                      ? { ...rest, maskMode: mode, maskIndex: region.maskIndex ?? 1 }
                      : { ...rest, maskMode: mode },
                  );
                }}
              >
                <SelectTrigger className="w-full" aria-label={t('hotspots.focus.maskMode')}>
                  <SelectValue />
                </SelectTrigger>
                <SelectContent>
                  {modeItems.map(({ value, label }) => (
                    <SelectItem key={value} value={value}>
                      {label}
                    </SelectItem>
                  ))}
                </SelectContent>
              </Select>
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
            <Select
              items={highlightItems}
              value={region.highlight?.kind ?? 'none'}
              onValueChange={(kind) => {
                if (kind === null) return;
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
              <SelectTrigger className="w-full" aria-label={t('hotspots.fields.highlight')}>
                <SelectValue />
              </SelectTrigger>
              <SelectContent>
                {highlightItems.map(({ value, label }) => (
                  <SelectItem
                    key={value}
                    value={value}
                    disabled={value === 'material' && !materials.length}
                  >
                    {label}
                  </SelectItem>
                ))}
              </SelectContent>
            </Select>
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

import { useTranslation } from 'react-i18next';
import type { ModelAssetInspection } from '../../../shared/model-asset-inspection';
import {
  humanoidBoneNames,
  requiredHumanoidBones,
} from '../../../shared/project-schema/humanoid-bones';

export function HumanoidAssetMetadata({
  model,
}: {
  model: NonNullable<ModelAssetInspection['model']>;
}) {
  const { t } = useTranslation('workspace');
  const { humanoid, meta } = model;
  const rows = meta
    ? ([
        ['name', meta.name],
        ['version', meta.version],
        ['authors', meta.authors.join(', ')],
        ['licenseUrl', meta.licenseUrl],
        ['copyrightInformation', meta.copyrightInformation],
        ['contactInformation', meta.contactInformation],
        ['references', meta.references?.join(', ')],
        ['thirdPartyLicenses', meta.thirdPartyLicenses],
        ['avatarPermission', meta.avatarPermission],
        ['commercialUsage', meta.commercialUsage],
        ['creditNotation', meta.creditNotation],
        ['modification', meta.modification],
        ['otherLicenseUrl', meta.otherLicenseUrl],
        ['allowRedistribution', meta.allowRedistribution],
        ['allowExcessivelyViolentUsage', meta.allowExcessivelyViolentUsage],
        ['allowExcessivelySexualUsage', meta.allowExcessivelySexualUsage],
        ['allowPoliticalOrReligiousUsage', meta.allowPoliticalOrReligiousUsage],
        ['allowAntisocialOrHateUsage', meta.allowAntisocialOrHateUsage],
        [
          'thumbnailImage',
          meta.thumbnailImage == null
            ? undefined
            : model.images[meta.thumbnailImage]?.name || String(meta.thumbnailImage + 1),
        ],
      ] as const)
    : [];
  return (
    <>
      {humanoid && (
        <details>
          <summary>
            {t('modelInspector.humanoidCoverage', {
              mapped: humanoidBoneNames.filter((bone) => humanoid.bones[bone] !== undefined).length,
              total: humanoidBoneNames.length,
            })}
          </summary>
          <ul className="space-y-1 text-xs">
            {humanoidBoneNames.map((bone) => {
              const index = humanoid.bones[bone];
              const required = requiredHumanoidBones.has(bone);
              return (
                <li
                  key={bone}
                  className={required && index === undefined ? 'text-destructive' : undefined}
                >
                  {bone} ·{' '}
                  {t(required ? 'modelInspector.requiredBone' : 'modelInspector.optionalBone')} ·{' '}
                  {index === undefined
                    ? t('modelInspector.unmappedBone')
                    : model.nodes[index]?.name || String(index)}
                </li>
              );
            })}
          </ul>
        </details>
      )}
      {meta && (
        <details>
          <summary>{t('modelInspector.vrmMetadata')}</summary>
          {meta.thumbnailDataUrl && (
            <img
              src={meta.thumbnailDataUrl}
              alt={t('modelInspector.vrmThumbnail')}
              className="my-2 max-h-48 max-w-full rounded object-contain"
            />
          )}
          <dl className="grid grid-cols-2 gap-1 break-words text-xs">
            {rows
              .filter(([, value]) => value !== undefined && value !== '')
              .map(([key, value]) => (
                <div key={key} className="contents">
                  <dt>{key}</dt>
                  <dd>
                    {typeof value === 'boolean'
                      ? t(value ? 'modelInspector.permissionYes' : 'modelInspector.permissionNo')
                      : value}
                  </dd>
                </div>
              ))}
          </dl>
        </details>
      )}
      {model.animationOnly && (
        <p className="text-xs text-muted-foreground">{t('modelInspector.animationOnly')}</p>
      )}
      {model.vrmaClips?.map((clip, index) => (
        <p key={index} className="text-xs">
          {clip.name || t('modelInspector.unnamed')} ·{' '}
          {t('modelInspector.duration', { seconds: clip.durationSeconds })}
        </p>
      ))}
    </>
  );
}

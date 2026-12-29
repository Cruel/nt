import {
  buildAssetDetailTabForRecord,
  buildDefaultRecordTab,
  buildCharacterDetailTabForRecord,
  buildDialogueDetailTabForRecord,
  buildLayoutDetailTabForRecord,
  buildMaterialDetailTabForRecord,
  buildProjectSettingsTab,
  buildLocalizationTab,
  buildTypographyTab,
  buildInteractableDetailTabForRecord,
  buildInteractionDetailTabForRecord,
  buildRoomDetailTabForRecord,
  buildSceneDetailTabForRecord,
  buildTestDetailTabForRecord,
  buildVariablesEditorTab,
  buildProjectSourceTab,
} from '@/workbench/editor-registry';
import type { WorkbenchNavigationRequest } from '@/workbench/workbench-navigation';
import type { ToolDiagnostic } from '../../shared/editor-tooling';
import type { ProjectSourceFile } from '../../shared/project-source-files';
import type { AuthoringProject } from '../../shared/project-schema/authoring-project';
import { parseRoomData } from '../../shared/project-schema/authoring-rooms';
import { resolveGameplayInstanceRecord } from '../../shared/project-schema/authoring-archetypes';
import { parseAssetData } from '../../shared/project-schema/authoring-assets';

function decodePointerSegment(segment: string) {
  return segment.replaceAll('~1', '/').replaceAll('~0', '~');
}

export function parseJsonPointer(path: string | null | undefined): string[] {
  if (!path || path[0] !== '/') return [];
  return path.slice(1).split('/').map(decodePointerSegment);
}

/** Prefer a verified structured owner for semantic defects. Parser failures and
 * unrecognized owners must never pretend that their normalized fields exist. */
export function resolveRepairDiagnosticTarget(
  project: AuthoringProject,
  diagnostic: ToolDiagnostic,
  sourceFiles: readonly ProjectSourceFile[] = [],
): WorkbenchNavigationRequest | null {
  const unsafe =
    /(?:syntax|parse|malformed|invalid.source|source.invalid|invalid.yaml|yaml.invalid)/iu.test(
      `${diagnostic.code ?? ''} ${diagnostic.category ?? ''}`,
    );
  // Native admission deliberately exposes malformed/unnormalizable tracked
  // YAML in Files without duplicating valid structured record owners.
  const nativeInvalidSource = sourceFiles.some(
    (file) => file.kind === 'yaml' && file.projectRelativePath === diagnostic.sourcePath,
  );
  if (!unsafe && !nativeInvalidSource) {
    const structured = resolveProjectDiagnosticTarget(project, diagnostic.path);
    if (structured) return structured;
  }
  const fallback = resolveProjectDiagnosticTarget(project, diagnostic, sourceFiles);
  // Do not quietly route an unsafe source diagnostic into a normalized field
  // editor if no physical source editor has been admitted for that path.
  return unsafe || nativeInvalidSource
    ? fallback?.tab.editorType === 'source-file'
      ? fallback
      : null
    : fallback;
}

function recordLabel(project: AuthoringProject, collection: keyof AuthoringProject, id: string) {
  const records = project[collection];
  if (typeof records !== 'object' || records === null || Array.isArray(records)) return id;
  const record = (records as Record<string, { label?: string }>)[id];
  return record?.label || id;
}

function target(tab: WorkbenchNavigationRequest['tab'], id: string): WorkbenchNavigationRequest {
  return { tab, target: { id, block: 'center', flash: true } };
}

function fieldTarget(
  tab: WorkbenchNavigationRequest['tab'],
  id: string,
): WorkbenchNavigationRequest {
  return { tab, target: { id, block: 'center', flash: true, focus: true } };
}

function rowTarget(
  tab: WorkbenchNavigationRequest['tab'],
  id: string,
  payload: Record<string, unknown>,
): WorkbenchNavigationRequest {
  return { tab, target: { id, block: 'center', flash: true, payload } };
}

function indexedSegment(value: string | undefined): number | null {
  if (!value || !/^\d+$/.test(value)) return null;
  const index = Number.parseInt(value, 10);
  return Number.isSafeInteger(index) ? index : null;
}

function dataRecord(
  project: AuthoringProject,
  collection: keyof AuthoringProject,
  id: string,
): Record<string, unknown> | null {
  const records = project[collection];
  if (typeof records !== 'object' || records === null || Array.isArray(records)) return null;
  const record = (records as Record<string, { data?: unknown }>)[id];
  return typeof record?.data === 'object' && record.data !== null && !Array.isArray(record.data)
    ? (record.data as Record<string, unknown>)
    : null;
}

function arrayItemId(
  recordData: Record<string, unknown> | null,
  field: string,
  index: number | null,
): string | null {
  if (index === null || index < 0) return null;
  const items = recordData?.[field];
  if (!Array.isArray(items) || index >= items.length) return null;
  const item = items[index];
  if (typeof item !== 'object' || item === null || Array.isArray(item)) return null;
  const id = (item as { id?: unknown }).id;
  return typeof id === 'string' && id.length > 0 ? id : String(index);
}

export function resolveProjectDiagnosticTarget(
  project: AuthoringProject,
  diagnosticOrPath:
    | Pick<ToolDiagnostic, 'path' | 'navigation' | 'sourcePath' | 'line' | 'column'>
    | string
    | null
    | undefined,
  sourceFiles: readonly ProjectSourceFile[] = [],
): WorkbenchNavigationRequest | null {
  if (typeof diagnosticOrPath === 'object' && diagnosticOrPath?.sourcePath) {
    const source = sourceFiles.find(
      (file) => file.text && file.projectRelativePath === diagnosticOrPath.sourcePath,
    );
    if (source) {
      const tab = buildProjectSourceTab(source);
      return diagnosticOrPath.line
        ? rowTarget(tab, 'source.line', {
            line: diagnosticOrPath.line,
            column: diagnosticOrPath.column ?? 1,
          })
        : { tab };
    }
  }
  const path = typeof diagnosticOrPath === 'string' ? diagnosticOrPath : diagnosticOrPath?.path;
  const navigation =
    typeof diagnosticOrPath === 'object' && diagnosticOrPath !== null
      ? diagnosticOrPath.navigation
      : undefined;

  if (navigation?.kind === 'interactable-instance-property') {
    const instance = project.interactableInstances[navigation.instanceId];
    if (!instance) return null;

    const targetId = `instance.property.${navigation.instanceId}.${navigation.propertyId}`;
    if (instance.location.kind === 'room') {
      const roomId = instance.location.room.$ref.id;
      const room = project.rooms[roomId];
      const roomData = room
        ? parseRoomData(resolveGameplayInstanceRecord(project, 'room', room)?.data)
        : null;
      const claim = roomData?.stages
        .flatMap((mount) => mount.slotClaims ?? [])
        .find((slot) =>
          slot.occupants?.some((entry) => entry.interactable.$ref.id === navigation.instanceId),
        );
      const placementId = claim?.placementId;
      if (room && placementId) {
        return rowTarget(
          buildRoomDetailTabForRecord(roomId, recordLabel(project, 'rooms', roomId)),
          targetId,
          {
            kind: navigation.kind,
            instanceId: navigation.instanceId,
            propertyId: navigation.propertyId,
            placementId,
          },
        );
      }
    }

    const definitionId = instance.definition.$ref.id;
    if (project.interactables[definitionId]) {
      return rowTarget(
        buildInteractableDetailTabForRecord(
          definitionId,
          recordLabel(project, 'interactables', definitionId),
        ),
        targetId,
        {
          kind: navigation.kind,
          instanceId: navigation.instanceId,
          propertyId: navigation.propertyId,
        },
      );
    }
    return null;
  }

  const segments = parseJsonPointer(path);
  const [collection, id, scope, field] = segments;
  const settingsTab = buildProjectSettingsTab();

  if (['profiles', 'unlocks', 'profileProperties', 'inputActions'].includes(collection ?? ''))
    return target(settingsTab, `projectSettings.${collection}`);

  if (collection === 'localization' && id === 'audioLocales')
    return target(buildLocalizationTab(), 'localization.audioLocales');

  if (collection === 'sessionStages') return target(settingsTab, 'projectSettings.sessionStages');

  if (collection === 'entrypoint') {
    return fieldTarget(settingsTab, 'projectSettings.field.entrypoint');
  }

  if (collection === 'project') {
    if (id === 'name') return fieldTarget(settingsTab, 'projectSettings.field.projectName');
    if (id === 'version') return fieldTarget(settingsTab, 'projectSettings.field.projectVersion');
    return target(settingsTab, 'projectSettings.metadata');
  }

  if (collection === 'typography') {
    return target(buildTypographyTab(), 'typography');
  }
  if (collection === 'settings') {
    if (id === 'dialogueLineMetaShape')
      return target(settingsTab, 'projectSettings.dialogueLineMetaShape');
    if (id === 'rollback')
      return target(
        settingsTab,
        scope ? `projectSettings.rollback.${scope}` : 'projectSettings.rollback',
      );
    if (id === 'startup') return target(settingsTab, 'projectSettings.startup');
    if (id === 'ui') {
      if (scope === 'systemLayouts' && field)
        return fieldTarget(settingsTab, `projectSettings.field.systemLayout.${field}`);
      return target(settingsTab, 'projectSettings.runtime');
    }
    if (id === 'text') {
      if (scope === 'defaultFont')
        return fieldTarget(settingsTab, 'projectSettings.field.defaultFont');
      if (scope === 'fontStack') return fieldTarget(settingsTab, 'projectSettings.field.fontStack');
      return target(settingsTab, 'projectSettings.runtime');
    }
    if (id === 'runtime') return target(settingsTab, 'projectSettings.runtime');
    if (id === 'display') {
      if (scope === 'referenceResolution' && field === 'width')
        return fieldTarget(settingsTab, 'projectSettings.field.referenceResolutionWidth');
      if (scope === 'referenceResolution' && field === 'height')
        return fieldTarget(settingsTab, 'projectSettings.field.referenceResolutionHeight');
      if (scope === 'barColor')
        return fieldTarget(settingsTab, 'projectSettings.field.displayBarColor');
      if (scope === 'worldRasterPolicy')
        return fieldTarget(settingsTab, 'projectSettings.field.worldRasterPolicy');
      return target(settingsTab, 'projectSettings.display');
    }
    if (id === 'accessibility') {
      if ((scope === 'uiScale' || scope === 'textScale') && field) {
        const suffix = field.charAt(0).toUpperCase() + field.slice(1);
        return fieldTarget(settingsTab, `projectSettings.field.${scope}${suffix}`);
      }
      return target(settingsTab, 'projectSettings.display');
    }
    if (id === 'titleScreen') {
      if (scope === 'titleImage')
        return fieldTarget(settingsTab, 'projectSettings.field.titleImage');
      if (scope === 'startLabel')
        return fieldTarget(settingsTab, 'projectSettings.field.startLabel');
      return target(settingsTab, 'projectSettings.titleScreen');
    }
    if (id === 'app') {
      const appFieldTargets: Record<string, string> = {
        displayName: 'projectSettings.field.appDisplayName',
        shortName: 'projectSettings.field.appShortName',
        publisher: 'projectSettings.field.publisher',
        applicationId: 'projectSettings.field.applicationId',
        saveNamespace: 'projectSettings.field.saveNamespace',
        versionName: 'projectSettings.field.versionName',
        buildNumber: 'projectSettings.field.buildNumber',
        defaultLocale: 'projectSettings.field.defaultLocale',
        icon: 'projectSettings.field.projectIcon',
        launchImage: 'projectSettings.field.launchImage',
        themeColor: 'projectSettings.field.themeColor',
        accentColor: 'projectSettings.field.accentColor',
        launchBackgroundColor: 'projectSettings.field.launchBackgroundColor',
      };
      if (scope && appFieldTargets[scope]) return fieldTarget(settingsTab, appFieldTargets[scope]);
      if (scope === 'android' && field === 'applicationId')
        return fieldTarget(settingsTab, 'projectSettings.field.androidApplicationId');
      if (scope === 'desktop') {
        const desktopFieldTargets: Record<string, string> = {
          appleBundleId: 'projectSettings.field.appleBundleId',
          linuxDesktopId: 'projectSettings.field.linuxDesktopId',
          windowsIdentity: 'projectSettings.field.windowsIdentity',
        };
        if (field && desktopFieldTargets[field])
          return fieldTarget(settingsTab, desktopFieldTargets[field]);
      }
      return target(settingsTab, 'projectSettings.packageIdentity');
    }
    if (id === 'presentation' && scope === 'roomNavigationTransition') {
      if (field === 'kind') return fieldTarget(settingsTab, 'projectSettings.field.transitionKind');
      if (field === 'durationMs')
        return fieldTarget(settingsTab, 'projectSettings.field.transitionDuration');
      if (field === 'color')
        return fieldTarget(settingsTab, 'projectSettings.field.transitionColor');
      return target(settingsTab, 'projectSettings.roomNavigationTransition');
    }
    return target(settingsTab, 'projectSettings.diagnostics');
  }

  if (!collection || !id) return null;

  if (collection === 'characters' && project.characters[id]) {
    const tab = buildCharacterDetailTabForRecord(id, recordLabel(project, 'characters', id));
    const data = dataRecord(project, 'characters', id);
    if (scope === 'data' && field === 'profiles') {
      const profileIndex = indexedSegment(segments[4]);
      const profiles = Array.isArray(data?.profiles) ? data.profiles : [];
      const profile = profileIndex === null ? null : profiles[profileIndex];
      const profileRecord =
        typeof profile === 'object' && profile !== null && !Array.isArray(profile)
          ? (profile as Record<string, unknown>)
          : null;
      const profileId = typeof profileRecord?.id === 'string' ? profileRecord.id : null;
      if (profileId && segments[5] === 'poses') {
        const poseIndex = indexedSegment(segments[6]);
        const poseId = arrayItemId(profileRecord, 'poses', poseIndex);
        if (poseId)
          return rowTarget(tab, `character.profile.${profileId}.pose.${poseId}`, {
            kind: 'character-pose',
            profileIndex,
            profileId,
            index: poseIndex,
            rowId: poseId,
          });
      }
      if (profileId)
        return rowTarget(tab, `character.profile.${profileId}`, {
          kind: 'character-profile',
          index: profileIndex,
          rowId: profileId,
        });
    }
    if (scope === 'data' && field === 'expressions') {
      const index = indexedSegment(segments[4]);
      const rowId = arrayItemId(data, 'expressions', index);
      if (rowId)
        return rowTarget(tab, `character.expression.${rowId}`, {
          kind: 'character-expression',
          index,
          rowId,
        });
    }
    if (scope === 'data' && field === 'appearances') {
      const index = indexedSegment(segments[4]);
      const rowId = arrayItemId(data, 'appearances', index);
      if (rowId)
        return rowTarget(tab, `character.appearance.${rowId}`, {
          kind: 'character-appearance',
          index,
          rowId,
        });
    }
    const anchor =
      scope === 'data'
        ? field === 'preview'
          ? 'character.preview'
          : field === 'profiles'
            ? 'character.profiles'
            : field === 'expressions'
              ? 'character.expressions'
              : field === 'appearances'
                ? 'character.appearances'
                : field === 'idles'
                  ? 'character.idles'
                  : field === 'defaults'
                    ? 'character.defaults'
                    : 'character.summary'
        : 'character.summary';
    return target(tab, anchor);
  }

  if (collection === 'layouts' && project.layouts[id]) {
    const source = segments.slice(3).join('/');
    const anchor = source.includes('rml')
      ? 'layout.source.rml'
      : source.includes('rcss')
        ? 'layout.source.rcss'
        : source.includes('lua')
          ? 'layout.source.lua'
          : 'layout.summary';
    return target(buildLayoutDetailTabForRecord(id, recordLabel(project, 'layouts', id)), anchor);
  }

  if (
    (collection === 'stages' || collection === 'compositions') &&
    scope === 'data' &&
    field === 'nodes'
  ) {
    const record = project[collection][id];
    let siblings = record?.data.nodes;
    const nodePath: string[] = [];
    let offset = 4;
    while (Array.isArray(siblings) && offset < segments.length) {
      const selector = segments[offset++];
      const index = indexedSegment(selector);
      const node =
        index === null
          ? siblings.find((item) => item.id === selector?.replace(/^@/, ''))
          : siblings[index];
      if (!node) break;
      nodePath.push(node.id);
      if (segments[offset] === 'children') {
        offset++;
        siblings = node.children ?? [];
        continue;
      }
      const anchor =
        node.visual?.kind === 'video' &&
        segments[offset] === 'visual' &&
        segments[offset + 1] === 'audio'
          ? 'visual.audio'
          : segments[offset] === 'simulationSurface' ||
              segments[offset] === 'particleEmitter' ||
              segments[offset] === 'reactiveDrivers'
            ? segments[offset]
            : null;
      if (anchor) {
        const tab = buildDefaultRecordTab({
          id,
          label: recordLabel(project, collection, id),
          collection,
          entityId: id,
          type: collection === 'stages' ? 'stage' : 'composition',
        });
        if (tab) return rowTarget(tab, anchor, { nodePath });
      }
      break;
    }
  }

  if (collection === 'stages' && project.stages[id] && scope === 'data' && field === 'outputs') {
    const tab = buildDefaultRecordTab({
      id,
      label: recordLabel(project, 'stages', id),
      type: 'stage',
      collection,
      entityId: id,
    });
    if (tab) return target(tab, 'outputs.postprocess');
  }

  if (collection === 'rooms' && project.rooms[id]) {
    const tab = buildRoomDetailTabForRecord(id, recordLabel(project, 'rooms', id));
    const data = dataRecord(project, 'rooms', id);
    if (scope === 'data' && field === 'exits') {
      const index = indexedSegment(segments[4]);
      const rowId = arrayItemId(data, 'exits', index);
      if (rowId) return rowTarget(tab, `room.exit.${rowId}`, { kind: 'room-exit', index, rowId });
    }
    if (scope === 'data' && field === 'features') {
      const index = indexedSegment(segments[4]);
      const rowId = arrayItemId(data, 'features', index);
      if (rowId) return target(tab, `room.feature.${rowId}`);
    }
    if (scope === 'traits' || scope === 'localProperties') {
      return target(tab, 'room.properties');
    }
    if (scope === 'data') {
      switch (field) {
        case 'description':
        case 'stages':
        case 'regionBindings':
        case 'dropSurfaces':
        case 'reachability':
        case 'exits':
        case 'features':
        case 'lifecycle':
          return target(tab, `room.${field}`);
        case 'scriptHooks':
          return target(tab, 'room.script-hooks');
      }
    }
    return target(tab, 'room.summary');
  }

  if (collection === 'interactables' && project.interactables[id]) {
    const tab = buildInteractableDetailTabForRecord(id, recordLabel(project, 'interactables', id));
    const data = dataRecord(project, 'interactables', id);
    if (scope === 'data' && field === 'presentation' && segments[4] === 'inputRegions') {
      const presentation = data?.presentation;
      if (
        typeof presentation === 'object' &&
        presentation !== null &&
        !Array.isArray(presentation)
      ) {
        const rowId = arrayItemId(
          presentation as Record<string, unknown>,
          'inputRegions',
          indexedSegment(segments[5]),
        );
        if (rowId)
          return rowTarget(tab, `interactable.hotspot.${rowId}`, {
            kind: 'interactable-hotspot',
            rowId,
          });
      }
      return target(tab, 'interactable.hotspots');
    }
    if (scope === 'data' && field === 'presentation' && segments[4] === 'visual')
      return fieldTarget(tab, 'interactable.visual');
    if (scope === 'data' && field === 'presentation' && segments[4] === 'material')
      return fieldTarget(tab, 'interactable.material');
    return target(tab, 'interactable.summary');
  }

  if (collection === 'interactions' && project.interactions[id]) {
    const tab = buildInteractionDetailTabForRecord(id, recordLabel(project, 'interactions', id));
    const data = dataRecord(project, 'interactions', id);
    if (scope === 'data' && field === 'rules') {
      const index = indexedSegment(segments[4]);
      const rowId = arrayItemId(data, 'rules', index);
      if (rowId)
        return rowTarget(tab, `interaction.rule.${rowId}`, {
          kind: 'interaction-rule',
          index,
          rowId,
        });
    }
    return target(tab, 'interaction.summary');
  }

  if (collection === 'dialogues' && project.dialogues[id]) {
    const tab = buildDialogueDetailTabForRecord(id, recordLabel(project, 'dialogues', id));
    const data = dataRecord(project, 'dialogues', id);
    if (scope === 'data' && field === 'blocks') {
      const blockIndex = indexedSegment(segments[4]);
      const blockId = arrayItemId(data, 'blocks', blockIndex);
      if (blockId && segments[5] === 'segments') {
        const blocks = data?.blocks;
        const block = Array.isArray(blocks) && blockIndex !== null ? blocks[blockIndex] : null;
        const segmentId =
          typeof block === 'object' && block !== null && !Array.isArray(block)
            ? arrayItemId(block as Record<string, unknown>, 'segments', indexedSegment(segments[6]))
            : null;
        if (segmentId)
          return rowTarget(tab, `dialogue.segment.${segmentId}`, {
            kind: 'dialogue-segment',
            blockIndex,
            blockId,
            segmentIndex: indexedSegment(segments[6]),
            segmentId,
          });
      }
      if (blockId)
        return rowTarget(tab, `dialogue.block.${blockId}`, {
          kind: 'dialogue-block',
          blockIndex,
          blockId,
        });
    }
    if (scope === 'data' && field === 'edges') {
      const index = indexedSegment(segments[4]);
      const rowId = arrayItemId(data, 'edges', index);
      if (rowId)
        return rowTarget(tab, `dialogue.edge.${rowId}`, { kind: 'dialogue-edge', index, rowId });
    }
    return target(tab, 'dialogue.summary');
  }
  if (collection === 'scenes' && project.scenes[id]) {
    const tab = buildSceneDetailTabForRecord(id, recordLabel(project, 'scenes', id));
    const data = dataRecord(project, 'scenes', id);
    if (scope === 'data' && field === 'events') {
      const selector = segments[4];
      const index = indexedSegment(selector);
      const event =
        index === null
          ? project.scenes[id].data.events.find(({ id }) => id === selector?.replace(/^@/u, ''))
          : project.scenes[id].data.events[index];
      if (event?.type === 'inject-stage-impulse')
        return rowTarget(tab, 'impulse', { rowId: event.id });
      if (event?.type === 'set-particle-emitting' || event?.type === 'trigger-particle-burst')
        return rowTarget(tab, 'particles', { rowId: event.id });
    }
    if (scope === 'data' && field === 'steps') {
      const index = indexedSegment(segments[4]);
      const rowId = arrayItemId(data, 'steps', index);
      if (rowId) return rowTarget(tab, `scene.step.${rowId}`, { kind: 'scene-step', index, rowId });
    }
    return target(tab, 'scene.summary');
  }
  if (collection === 'tests' && project.tests[id]) {
    const tab = buildTestDetailTabForRecord(id, recordLabel(project, 'tests', id));
    const data = dataRecord(project, 'tests', id);
    if (scope === 'data' && field === 'steps') {
      const stepIndex = indexedSegment(segments[4]);
      const stepId = arrayItemId(data, 'steps', stepIndex);
      if (stepId)
        return rowTarget(tab, `test.step.${stepId}`, { kind: 'test-step', stepIndex, stepId });
    }
    return target(tab, 'test.summary');
  }
  if (collection === 'assets' && project.assets[id]) {
    const tab = buildAssetDetailTabForRecord(id, recordLabel(project, 'assets', id));
    if (scope === 'data' && field === 'attachments') {
      const index = indexedSegment(segments[4]);
      const attachment =
        index === null ? null : parseAssetData(project.assets[id].data)?.attachments[index];
      return target(
        tab,
        attachment
          ? `asset.attachment.${encodeURIComponent(attachment.path)}`
          : 'asset.attachments',
      );
    }
    return target(tab, 'asset.summary');
  }
  if (collection === 'materials' && project.materials[id]) {
    return target(
      buildMaterialDetailTabForRecord(id, recordLabel(project, 'materials', id)),
      'material.summary',
    );
  }
  if (collection === 'variables' && project.variables[id]) {
    return rowTarget(buildVariablesEditorTab(), `variable.row.${id}`, {
      kind: 'variable',
      rowId: id,
    });
  }

  return null;
}

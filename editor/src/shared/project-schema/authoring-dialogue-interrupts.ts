import {
  validateCondition,
  type InterruptPayloadFieldScope,
} from './authoring-condition-validation';
import type { DialogueData, DialogueInterruptRouteData } from './authoring-dialogues';
import type { Condition, InterruptPayloadOperand } from './authoring-flow';
import { parseLayoutData } from './authoring-layouts';
import type { AuthoringProject } from './authoring-project';

export interface DialogueInterruptIssue {
  path: string;
  message: string;
  severity?: 'error' | 'warning';
}

const isRecord = (value: unknown): value is Record<string, unknown> =>
  typeof value === 'object' && value !== null;

export function isInterruptPayloadOperand(value: unknown): value is InterruptPayloadOperand {
  return isRecord(value) && value.kind === 'interrupt-payload';
}

/** Validates Line Interrupts, their payload scope, and Statement Navigation. Paths are relative to the Dialogue data. */
export function validateDialogueInterrupts(
  project: AuthoringProject,
  data: DialogueData,
): DialogueInterruptIssue[] {
  const issues: DialogueInterruptIssue[] = [];
  const report = (path: string, message: string, severity?: DialogueInterruptIssue['severity']) =>
    issues.push({ path, message, severity });
  const unique = (ids: readonly string[], path: string, key: string, label: string) => {
    const seen = new Set<string>();
    ids.forEach((id, index) => {
      if (seen.has(id)) report(`${path}/${index}/${key}`, `Duplicate ${label} '${id}'.`);
      seen.add(id);
    });
  };

  // Operands can appear at any depth in a command, so their scope is checked by walking the value.
  const validateCommands = (
    value: unknown,
    path: string,
    payload?: readonly InterruptPayloadFieldScope[],
  ): void => {
    if (!isRecord(value)) return;
    if (isInterruptPayloadOperand(value)) {
      const field = payload?.find((candidate) => candidate.id === value.fieldId);
      if (!field)
        report(
          `${path}/fieldId`,
          `Line Interrupt payload field '${value.fieldId}' is not in scope here.`,
        );
      else if (!path.endsWith('/value') && field.type !== 'interactable-instance')
        report(
          `${path}/fieldId`,
          `Line Interrupt payload field '${value.fieldId}' is not an Interactable Instance.`,
        );
      return;
    }
    for (const [key, child] of Object.entries(value)) {
      if (key === 'condition' && isRecord(child)) {
        // Conditions outside a route are checked with their owning Line or Choice.
        if (payload)
          issues.push(
            ...validateCondition(project, child as Condition, `${path}/condition`, {
              interruptPayload: payload,
            }),
          );
      } else validateCommands(child, `${path}/${key}`, payload);
    }
  };

  const routeIds = new Set<string>();
  const validateRoutes = (
    routes: readonly DialogueInterruptRouteData[],
    path: string,
    payload: readonly InterruptPayloadFieldScope[],
  ) =>
    routes.forEach((route, index) => {
      const routePath = `${path}/${index}`;
      if (routeIds.has(route.id))
        report(`${routePath}/id`, `Duplicate Line Interrupt route ID '${route.id}'.`);
      routeIds.add(route.id);
      if (route.condition)
        issues.push(
          ...validateCondition(project, route.condition, `${routePath}/condition`, {
            interruptPayload: payload,
          }),
        );
      validateCommands(route.effects, `${routePath}/effects`, payload);
      const { target } = route;
      const [key, blockId] =
        target.kind === 'block'
          ? ['blockId', target.blockId]
          : ['resumeBlockId', target.resumeBlockId];
      const block = data.blocks.find((candidate) => candidate.id === blockId);
      if (!block)
        report(`${routePath}/target/${key}`, `Missing Line Interrupt target block '${blockId}'.`);
      else if (block.type === 'comment')
        report(
          `${routePath}/target/${key}`,
          'A Line Interrupt route cannot target a Comment block.',
        );
      if (target.kind === 'handoff' && isInterruptPayloadOperand(target.payload)) {
        const { fieldId } = target.payload;
        if (!payload.some((field) => field.id === fieldId))
          report(
            `${routePath}/target/payload/fieldId`,
            `Line Interrupt payload field '${fieldId}' is not in scope here.`,
          );
      }
    });

  const interrupts = data.interrupts ?? [];
  unique(
    interrupts.map((interrupt) => interrupt.id),
    'interrupts',
    'id',
    'Line Interrupt ID',
  );
  interrupts.forEach((interrupt, index) => {
    const path = `interrupts/${index}`;
    if (interrupt.icon) {
      const iconId = interrupt.icon.$ref.id;
      const asset = project.assets[iconId];
      if (!asset) report(`${path}/icon`, `Missing assets record '${iconId}'.`);
      else if (
        asset.data &&
        typeof asset.data === 'object' &&
        'kind' in asset.data &&
        asset.data.kind !== 'image'
      )
        report(`${path}/icon`, 'Line Interrupt icon must reference an image asset.');
    }
    unique(
      interrupt.payload.map((field) => field.id),
      `${path}/payload`,
      'id',
      'payload field',
    );
    interrupt.sources.forEach((source, sourceIndex) => {
      const sourcePath = `${path}/sources/${sourceIndex}`;
      if (source.kind === 'input-action' && !project.inputActions?.[source.action])
        report(`${sourcePath}/action`, `Missing Input Action '${source.action}'.`);
      if (source.kind !== 'layout-signal') {
        if (interrupt.payload.length > 0)
          report(sourcePath, 'Only a Layout Signal can supply a Line Interrupt payload.');
        return;
      }
      const layoutId = source.layout.$ref.id;
      if (!project.layouts[layoutId]) {
        report(`${sourcePath}/layout`, `Missing layouts record '${layoutId}'.`);
        return;
      }
      const signal = parseLayoutData(project.layouts[layoutId].data)?.contract.signals[
        source.signalId
      ];
      if (!signal) {
        report(`${sourcePath}/signalId`, `Missing Layout Signal '${source.signalId}'.`);
        return;
      }
      for (const field of interrupt.payload) {
        const shape = signal.fields[field.id];
        const accepted =
          field.type === 'number'
            ? ['integer', 'number']
            : [field.type === 'interactable-instance' ? 'string' : field.type];
        if (!shape?.required || shape.nullable || !accepted.includes(shape.type))
          report(
            `${sourcePath}/signalId`,
            `Layout Signal '${source.signalId}' does not supply required payload field '${field.id}' with a compatible type.`,
          );
      }
    });
    validateRoutes(interrupt.routes, `${path}/routes`, interrupt.payload);
  });

  const validateOverrides = (
    overrides: Extract<DialogueData['blocks'][number], { type: 'sequence' }>['interrupts'],
    path: string,
  ) => {
    if (!overrides) return;
    unique(
      overrides.map((override) => override.interruptId),
      path,
      'interruptId',
      'Line Interrupt override',
    );
    overrides.forEach((override, index) => {
      const overridePath = `${path}/${index}`;
      const declaration = interrupts.find((interrupt) => interrupt.id === override.interruptId);
      if (!declaration)
        report(
          `${overridePath}/interruptId`,
          `Line Interrupt '${override.interruptId}' is not declared by this Dialogue.`,
        );
      if (override.disabled && override.routes?.length)
        report(`${overridePath}/routes`, 'A disabled Line Interrupt cannot declare routes.');
      validateRoutes(override.routes ?? [], `${overridePath}/routes`, declaration?.payload ?? []);
    });
  };

  data.blocks.forEach((block, blockIndex) => {
    if (block.type !== 'sequence') return;
    const path = `blocks/${blockIndex}`;
    validateOverrides(block.interrupts, `${path}/interrupts`);
    block.segments.forEach((segment, segmentIndex) => {
      const segmentPath = `${path}/segments/${segmentIndex}`;
      if (segment.type === 'line') {
        validateOverrides(segment.interrupts, `${segmentPath}/interrupts`);
        validateCommands(segment.effects, `${segmentPath}/effects`);
        if (block.statementNavigation && segment.showOnce)
          report(
            `${segmentPath}/showOnce`,
            'Statement Navigation cannot return to a show-once Line after it was seen.',
            'warning',
          );
      } else if (block.statementNavigation && segment.type !== 'comment')
        report(
          segmentPath,
          'A Sequence with Statement Navigation may contain only Lines and comments.',
        );
    });
  });
  data.edges.forEach((edge, index) => {
    if (edge.kind === 'choice') validateCommands(edge.effects, `edges/${index}/effects`);
  });
  return issues;
}

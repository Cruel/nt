import type { ModelInspectionMetadata } from './model-asset-inspection';
import type {
  Model3dVisemeBinding,
  Model3dVisemeBindings,
} from './project-schema/authoring-characters';
import { visemeNames, type Viseme } from './project-schema/authoring-speech';

export interface VisemeMorphOption {
  readonly key: string;
  readonly targets: readonly { readonly node: number; readonly target: number }[];
}

export type VisemeRigSource = 'vrchat' | 'oculus' | 'arkit' | 'mixed' | 'none';

export interface DetectedVisemeRig {
  readonly source: VisemeRigSource;
  readonly bindings: Model3dVisemeBindings;
  readonly detectedCount: number;
}

export type ExpressionOverdriveWarning =
  | {
      readonly kind: 'expression-sum';
      readonly total: number;
      readonly presets: readonly string[];
    }
  | {
      readonly kind: 'shared-morph';
      readonly morphName: string;
      readonly total: number;
      readonly sources: readonly string[];
    };

const vrmVowelExpressions = new Set(['aa', 'ih', 'ou', 'ee', 'oh']);

const blinkHints = ['blink', 'eye_close', 'eyeclose', 'eyesclosed', 'eyes_closed'] as const;

const mouthPrefixes = ['fcl_mth_', 'mouth', 'jaw', 'tongue', 'lip', 'viseme'] as const;

const vrchatVisemeAliases: Readonly<Record<string, Viseme>> = {
  v_sil: 'sil',
  v_pp: 'PP',
  v_ff: 'FF',
  v_th: 'TH',
  v_dd: 'DD',
  v_kk: 'kk',
  v_ch: 'CH',
  v_ss: 'SS',
  v_nn: 'nn',
  v_rr: 'RR',
  v_aa: 'aa',
  v_e: 'E',
  v_ih: 'ih',
  v_oh: 'oh',
  v_ou: 'ou',
};

const oculusVisemeAliases: Readonly<Record<string, Viseme>> = {
  viseme_sil: 'sil',
  viseme_pp: 'PP',
  viseme_ff: 'FF',
  viseme_th: 'TH',
  viseme_dd: 'DD',
  viseme_kk: 'kk',
  viseme_ch: 'CH',
  viseme_ss: 'SS',
  viseme_nn: 'nn',
  viseme_rr: 'RR',
  viseme_aa: 'aa',
  viseme_e: 'E',
  viseme_i: 'ih',
  viseme_ih: 'ih',
  viseme_o: 'oh',
  viseme_oh: 'oh',
  viseme_u: 'ou',
  viseme_ou: 'ou',
};

const arkitMouthRecipes: Readonly<Partial<Record<Viseme, Readonly<Record<string, number>>>>> = {
  PP: { mouthClose: 0.75, mouthPressLeft: 0.5, mouthPressRight: 0.5 },
  FF: { mouthRollLower: 0.7, mouthClose: 0.2, mouthLowerDownLeft: 0.2, mouthLowerDownRight: 0.2 },
  TH: { jawOpen: 0.2, mouthStretchLeft: 0.25, mouthStretchRight: 0.25, tongueOut: 0.35 },
  DD: { jawOpen: 0.3, mouthUpperUpLeft: 0.25, mouthUpperUpRight: 0.25 },
  kk: { jawOpen: 0.35, mouthStretchLeft: 0.2, mouthStretchRight: 0.2 },
  CH: { jawOpen: 0.25, mouthFunnel: 0.55, mouthPucker: 0.2 },
  SS: {
    jawOpen: 0.15,
    mouthSmileLeft: 0.25,
    mouthSmileRight: 0.25,
    mouthStretchLeft: 0.25,
    mouthStretchRight: 0.25,
  },
  nn: { jawOpen: 0.25, mouthClose: 0.2, mouthPressLeft: 0.15, mouthPressRight: 0.15 },
  RR: { jawOpen: 0.2, mouthFunnel: 0.45, mouthPucker: 0.35 },
  aa: { jawOpen: 0.85, mouthLowerDownLeft: 0.3, mouthLowerDownRight: 0.3 },
  E: {
    jawOpen: 0.45,
    mouthSmileLeft: 0.35,
    mouthSmileRight: 0.35,
    mouthStretchLeft: 0.2,
    mouthStretchRight: 0.2,
  },
  ih: {
    jawOpen: 0.25,
    mouthSmileLeft: 0.25,
    mouthSmileRight: 0.25,
    mouthUpperUpLeft: 0.2,
    mouthUpperUpRight: 0.2,
  },
  oh: { jawOpen: 0.55, mouthFunnel: 0.65 },
  ou: { jawOpen: 0.25, mouthPucker: 0.8, mouthFunnel: 0.3 },
};

function normalizedLeafName(source: string): string {
  // Exporters may qualify targets with blendshape groups ("Face.vrc.v_aa" or "Group.Target").
  const vrcIndex = source.toLowerCase().lastIndexOf('vrc.v_');
  if (vrcIndex >= 0) return source.slice(vrcIndex + 4).toLowerCase();
  const dot = source.lastIndexOf('.');
  return (dot >= 0 ? source.slice(dot + 1) : source).toLowerCase();
}

export function isMouthMorphHint(name: string): boolean {
  const leaf = normalizedLeafName(name);
  if (blinkHints.some((hint) => leaf.includes(hint))) return false;
  if (mouthPrefixes.some((prefix) => leaf.startsWith(prefix))) return true;
  return leaf in vrchatVisemeAliases;
}

export function detectVisemeRig(
  model: ModelInspectionMetadata | undefined,
  morphOptions: readonly VisemeMorphOption[],
): DetectedVisemeRig {
  const bindings: Partial<Record<Viseme, Model3dVisemeBinding>> = {};
  const matchedSources = new Set<Exclude<VisemeRigSource, 'mixed' | 'none'>>();

  const assign = (
    viseme: Viseme,
    binding: Model3dVisemeBinding,
    source: Exclude<VisemeRigSource, 'mixed' | 'none'>,
  ) => {
    if (bindings[viseme]) return;
    bindings[viseme] = binding;
    matchedSources.add(source);
  };

  // Tier 1: Custom VRM expressions using standard VRChat/Oculus viseme names.
  for (const expr of model?.expressions ?? []) {
    const leaf = normalizedLeafName(expr.name);
    const vrchat = vrchatVisemeAliases[leaf];
    if (vrchat) {
      assign(vrchat, { expressionWeights: { [expr.name]: 1 } }, 'vrchat');
      continue;
    }
    const oculus = oculusVisemeAliases[leaf];
    if (oculus) assign(oculus, { expressionWeights: { [expr.name]: 1 } }, 'oculus');
  }

  // Tier 2: Raw morph targets matching VRChat/Oculus 15-viseme names.
  for (const option of morphOptions) {
    const leaf = normalizedLeafName(option.key);
    const vrchat = vrchatVisemeAliases[leaf];
    if (vrchat) {
      assign(vrchat, { morphWeights: { [option.key]: 1 } }, 'vrchat');
      continue;
    }
    const oculus = oculusVisemeAliases[leaf];
    if (oculus) assign(oculus, { morphWeights: { [option.key]: 1 } }, 'oculus');
  }

  // Tier 3: Standard ARKit mouth blendshape recipes (requires jawOpen to avoid false positives).
  const lowerMorphKeys = new Map<string, string>();
  for (const option of morphOptions) {
    const leaf = normalizedLeafName(option.key);
    if (!lowerMorphKeys.has(leaf)) lowerMorphKeys.set(leaf, option.key);
  }
  if (lowerMorphKeys.has('jawopen')) {
    for (const viseme of visemeNames) {
      if (bindings[viseme]) continue;
      const recipe = arkitMouthRecipes[viseme];
      if (!recipe) continue;
      const morphWeights: Record<string, number> = {};
      for (const [shapeName, weight] of Object.entries(recipe)) {
        const key = lowerMorphKeys.get(shapeName.toLowerCase());
        if (key) morphWeights[key] = weight;
      }
      if (Object.keys(morphWeights).length > 0) assign(viseme, { morphWeights }, 'arkit');
    }
  }

  const ordered: Model3dVisemeBindings = {};
  let detectedCount = 0;
  for (const viseme of visemeNames) {
    const binding = bindings[viseme];
    if (binding) {
      ordered[viseme] = binding;
      detectedCount++;
    }
  }

  const source: VisemeRigSource =
    matchedSources.size === 0
      ? 'none'
      : matchedSources.size === 1
        ? [...matchedSources][0]!
        : 'mixed';

  return { source, bindings: ordered, detectedCount };
}

export function seedMouthMorphs(
  model: ModelInspectionMetadata | undefined,
  morphOptions: readonly VisemeMorphOption[],
  visemes?: Model3dVisemeBindings,
): string[] {
  const validKeys = new Set(morphOptions.map((option) => option.key));
  const result = new Set<string>();

  const addIfValid = (key: string) => {
    if (validKeys.has(key)) result.add(key);
  };

  // Map (node, target) -> morph selector key(s) so VRM expression morphBinds resolve cleanly.
  const targetToKeys = new Map<string, string[]>();
  for (const option of morphOptions) {
    for (const ref of option.targets) {
      const id = `${ref.node}:${ref.target}`;
      const list = targetToKeys.get(id);
      if (list) list.push(option.key);
      else targetToKeys.set(id, [option.key]);
    }
  }

  const addExpressionBinds = (expressionName: string) => {
    const expr = model?.expressions?.find((item) => item.name === expressionName);
    if (!expr?.morphBinds) return;
    for (const bind of expr.morphBinds) {
      if (bind.weight === 0) continue;
      for (const key of targetToKeys.get(`${bind.node}:${bind.target}`) ?? []) addIfValid(key);
    }
  };

  // 1. Bound visemes (both direct morphWeights and VRM expressionWeights).
  if (visemes) {
    for (const binding of Object.values(visemes)) {
      if (!binding) continue;
      for (const [key, weight] of Object.entries(binding.morphWeights ?? {}))
        if (weight > 0) addIfValid(key);
      for (const [exprName, weight] of Object.entries(binding.expressionWeights ?? {}))
        if (weight > 0) addExpressionBinds(exprName);
    }
  }

  // 2. VRM five-vowel expression binds.
  for (const expr of model?.expressions ?? []) {
    if (vrmVowelExpressions.has(expr.name)) addExpressionBinds(expr.name);
  }

  // 3. Standard VRoid/ARKit/viseme mouth naming hints.
  for (const option of morphOptions) {
    if (isMouthMorphHint(option.key)) addIfValid(option.key);
  }

  return [...result];
}

export function detectExpressionOverdriveWarnings(
  model: ModelInspectionMetadata | undefined,
  morphOptions: readonly VisemeMorphOption[],
  expression: {
    readonly morphWeights?: Readonly<Record<string, number>>;
    readonly expressionWeights?: Readonly<Record<string, number>>;
  },
): ExpressionOverdriveWarning[] {
  const warnings: ExpressionOverdriveWarning[] = [];
  const activePresets = Object.entries(expression.expressionWeights ?? {}).filter(
    ([, weight]) => Number.isFinite(weight) && weight > 0,
  );
  if (activePresets.length >= 2) {
    const total = activePresets.reduce((sum, [, weight]) => sum + weight, 0);
    if (total > 1 + 1e-6) {
      warnings.push({
        kind: 'expression-sum',
        total,
        presets: activePresets.map(([name]) => name),
      });
    }
  }

  // Check shared underlying morph targets driven by multiple presets/overrides past 1.0.
  const targetToName = new Map<string, string>();
  const keyToTargets = new Map<
    string,
    readonly { readonly node: number; readonly target: number }[]
  >();
  for (const option of morphOptions) {
    keyToTargets.set(option.key, option.targets);
    for (const ref of option.targets) {
      const id = `${ref.node}:${ref.target}`;
      if (!targetToName.has(id)) targetToName.set(id, option.key);
    }
  }

  const targetTotals = new Map<string, { total: number; sources: string[] }>();
  const accumulate = (targetId: string, weight: number, source: string) => {
    if (weight <= 0) return;
    const entry = targetTotals.get(targetId);
    if (entry) {
      entry.total += weight;
      entry.sources.push(source);
    } else {
      targetTotals.set(targetId, { total: weight, sources: [source] });
    }
  };

  for (const [presetName, presetWeight] of activePresets) {
    const expr = model?.expressions?.find((item) => item.name === presetName);
    if (!expr?.morphBinds) continue;
    for (const bind of expr.morphBinds) {
      const contribution = presetWeight * Math.abs(bind.weight);
      accumulate(`${bind.node}:${bind.target}`, contribution, presetName);
    }
  }
  for (const [key, weight] of Object.entries(expression.morphWeights ?? {})) {
    if (!Number.isFinite(weight) || weight <= 0) continue;
    for (const ref of keyToTargets.get(key) ?? []) {
      accumulate(`${ref.node}:${ref.target}`, Math.abs(weight), key);
    }
  }

  const reportedMorphs = new Set<string>();
  for (const [targetId, info] of targetTotals) {
    if (info.sources.length >= 2 && info.total > 1 + 1e-6) {
      const morphName = targetToName.get(targetId) ?? targetId;
      if (reportedMorphs.has(morphName)) continue;
      reportedMorphs.add(morphName);
      warnings.push({
        kind: 'shared-morph',
        morphName,
        total: info.total,
        sources: info.sources,
      });
    }
  }

  return warnings;
}

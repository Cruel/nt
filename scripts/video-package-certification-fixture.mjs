// Disposable YAML Feature Lab fixture shared by the video package certifications.
import { spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { constants as fsConstants } from 'node:fs';
import fs from 'node:fs/promises';
import { createRequire } from 'node:module';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const repo = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
// The editor owns the authoring YAML dependency; certification runs with its installed toolchain.
const { parse, stringify } = createRequire(path.join(repo, 'editor/package.json'))('yaml');

const VALID_PHASES = new Set(['setup', 'encoder', 'package', 'player']);

export class CertificationPhaseError extends Error {
  constructor(phase, message, options = {}) {
    if (!VALID_PHASES.has(phase)) {
      throw new RangeError(`Unknown certification phase: ${String(phase)}`);
    }
    const prefix = options.scenario ? `[${phase}] (${options.scenario})` : `[${phase}]`;
    super(`${prefix} ${message}`, options.cause ? { cause: options.cause } : undefined);
    this.name = 'CertificationPhaseError';
    this.phase = phase;
    this.scenario = options.scenario ?? null;
    this.detail = options.detail ?? null;
  }
}

export function phaseError(phase, message, options = {}) {
  return new CertificationPhaseError(phase, message, options);
}

export function formatCertificationError(error) {
  if (error instanceof CertificationPhaseError) {
    return `CERTIFICATION_FAILURE phase=${error.phase}` +
      (error.scenario ? ` scenario=${error.scenario}` : '') +
      `: ${error.message}`;
  }
  return `CERTIFICATION_FAILURE phase=unknown: ${error instanceof Error ? error.message : String(error)}`;
}

export function resolveCertificationTools(root = repo) {
  const cli = path.resolve(root, process.env.NOVELTEA_CLI || 'build/cli/linux/noveltea');
  const ffmpeg = process.env.NOVELTEA_FFMPEG
    ? path.resolve(root, process.env.NOVELTEA_FFMPEG)
    : path.join(path.dirname(cli), 'tools/ffmpeg/bin/ffmpeg');
  const player = path.resolve(root, process.env.NOVELTEA_PLAYER || 'build/linux-debug/apps/player/noveltea-player');
  const webBuildDir = path.resolve(root, process.env.NOVELTEA_WEB_BUILD_DIR || 'build/web-release');
  return { cli, ffmpeg, player, webBuildDir };
}

export function runCliPackageExport({ cli, ffmpeg, cwd = repo, projectDir, archivePath, scenario, timeout = 180_000 }) {
  const env = ffmpeg ? { ...process.env, NOVELTEA_FFMPEG: ffmpeg } : process.env;
  const result = spawnSync(cli, [
    '--no-daemon', '--json', '--project', projectDir, 'package', 'export',
    '--output', archivePath, '--allow-localization-warnings',
  ], {
    cwd,
    env,
    encoding: 'utf8',
    maxBuffer: 128 * 1024 * 1024,
    timeout,
  });
  if (result.error) {
    throw phaseError('setup', `failed launching CLI ${cli}: ${result.error.message}`, {
      scenario,
      cause: result.error,
    });
  }
  let response = null;
  if (result.stdout && result.stdout.trim().length > 0) {
    try {
      response = JSON.parse(result.stdout);
    } catch {
      response = null;
    }
  }
  if (result.status !== 0 || !response || !response.success) {
    throw classifyCliExportError(
      response,
      result.stderr || result.stdout || `exit status ${String(result.status)}`,
      { scenario },
    );
  }
  return response;
}

export async function assertToolExecutable(filePath, label, options = {}) {
  try {
    await fs.access(filePath, fsConstants.X_OK);
  } catch (cause) {
    throw phaseError('setup', `${label} is missing or not executable: ${filePath}`, {
      ...options,
      cause,
    });
  }
}

export function classifyCliExportError(response, fallbackText = '', options = {}) {
  const diagnostics = Array.isArray(response?.diagnostics) ? response.diagnostics : [];
  const isEncoderFailure = diagnostics.some((diagnostic) => {
    const code = typeof diagnostic?.code === 'string' ? diagnostic.code : '';
    const message = typeof diagnostic?.message === 'string' ? diagnostic.message : '';
    return code === 'runtime-artifact.physical-preparation.failed' ||
      /ffmpeg|video preparation|alpha-encode|media preparation/i.test(message);
  });
  const detail = diagnostics.length > 0
    ? JSON.stringify(diagnostics)
    : (fallbackText || 'CLI package export failed without diagnostics').slice(-6000);
  if (isEncoderFailure) {
    return phaseError('encoder', `media preparation failed during package export: ${detail}`, {
      ...options,
      detail: diagnostics,
    });
  }
  return phaseError('setup', `disposable Project export rejected before media preparation: ${detail}`, {
    ...options,
    detail: diagnostics,
  });
}

export function findStageNodeByPath(nodes, terminalPath) {
  if (!Array.isArray(nodes) || !Array.isArray(terminalPath) || terminalPath.length === 0) {
    return null;
  }
  let currentList = nodes;
  let currentNode = null;
  for (const segment of terminalPath) {
    if (!Array.isArray(currentList)) return null;
    currentNode = currentList.find((node) => node && node.id === segment) ?? null;
    if (!currentNode) return null;
    currentList = currentNode.children;
  }
  return currentNode;
}

export function configureNeutralInlineStageCamera(room, options = {}) {
  const stages = room?.data?.stages;
  if (!Array.isArray(stages) || stages.length === 0) {
    throw phaseError(
      'setup',
      'Room fixture is missing data.stages inline Stage declarations (stale presentationSpace layout is unsupported).',
      options,
    );
  }

  let matchedStageIndex = -1;
  let matchedStage = null;
  let viewportOutput = null;
  for (let index = 0; index < stages.length; ++index) {
    const inlineStage = stages[index]?.inline;
    if (!inlineStage || !Array.isArray(inlineStage.outputs)) continue;
    const output = inlineStage.outputs.find((entry) => entry?.target?.kind === 'viewport');
    if (output) {
      matchedStageIndex = index;
      matchedStage = inlineStage;
      viewportOutput = output;
      break;
    }
  }

  if (!matchedStage || !viewportOutput) {
    throw phaseError('setup', 'Room fixture inline Stage has no viewport output.', options);
  }
  if (Array.isArray(viewportOutput.camera?.compositionInstances) &&
      viewportOutput.camera.compositionInstances.length > 0) {
    throw phaseError(
      'setup',
      'Active viewport camera resolves through a Composition instance rather than an inline Stage node.',
      options,
    );
  }

  const cameraPath = viewportOutput.camera?.terminal;
  if (!Array.isArray(cameraPath) || cameraPath.length === 0) {
    throw phaseError('setup', 'Active viewport output is missing camera.terminal node path.', options);
  }

  const cameraNode = findStageNodeByPath(matchedStage.nodes, cameraPath);
  if (!cameraNode || !cameraNode.camera) {
    throw phaseError(
      'setup',
      `Active viewport camera node '${cameraPath.join('/')}' was not found on the inline Stage.`,
      options,
    );
  }
  if (cameraNode.camera.projection !== 'canvas-2d') {
    throw phaseError(
      'setup',
      `Active viewport camera '${cameraNode.id}' must use canvas-2d projection (found '${String(cameraNode.camera.projection)}').`,
      options,
    );
  }

  const position = options.position ?? [0, 0, 0];
  const rotationDeg = options.rotationDeg ?? [0, 0, 0];
  const zoom = options.zoom ?? 1;
  cameraNode.transform = {
    ...(cameraNode.transform && typeof cameraNode.transform === 'object' ? cameraNode.transform : {}),
    position: [...position],
    rotationDeg: [...rotationDeg],
  };
  cameraNode.camera = {
    ...cameraNode.camera,
    zoom,
  };

  return {
    stageIndex: matchedStageIndex,
    cameraPath: [...cameraPath],
    nodeId: cameraNode.id,
    position: [...position],
    rotationDeg: [...rotationDeg],
    zoom,
    referenceSize: Array.isArray(cameraNode.camera.referenceSize)
      ? [...cameraNode.camera.referenceSize]
      : null,
    containment: cameraNode.camera.containment ?? null,
  };
}

export function computeSampledFramingRegions(room) {
  const inlineStage = room?.data?.stages?.find((entry) =>
    entry?.inline?.outputs?.some((output) => output?.target?.kind === 'viewport'))?.inline;
  if (!inlineStage) {
    throw phaseError('setup', 'Cannot compute framing regions: Room has no inline Stage viewport output.');
  }
  const viewportOutput = inlineStage.outputs.find((output) => output?.target?.kind === 'viewport');
  const cameraNode = findStageNodeByPath(inlineStage.nodes, viewportOutput?.camera?.terminal);
  const videoNode = findStageNodeByPath(inlineStage.nodes, ['video-gameplay']);
  if (!cameraNode?.camera || !videoNode?.bounds) {
    throw phaseError('setup', 'Cannot compute framing regions: missing active camera or video-gameplay node.');
  }
  const [refWidth, refHeight] = cameraNode.camera.referenceSize;
  const zoom = cameraNode.camera.zoom ?? 1;
  const [camX = 0, camY = 0] = cameraNode.transform?.position ?? [0, 0, 0];
  const centerX = refWidth / 2 + camX;
  const centerY = refHeight / 2 + camY;
  const viewWidth = refWidth / zoom;
  const viewHeight = refHeight / zoom;
  const viewLeft = centerX - viewWidth / 2;
  const viewTop = centerY - viewHeight / 2;

  const { x, y, width, height } = videoNode.bounds;
  const videoGameplay = {
    x0: (x - viewLeft) / viewWidth,
    y0: (y - viewTop) / viewHeight,
    x1: (x + width - viewLeft) / viewWidth,
    y1: (y + height - viewTop) / viewHeight,
  };
  const contains = (px, py) =>
    px >= videoGameplay.x0 && px <= videoGameplay.x1 &&
    py >= videoGameplay.y0 && py <= videoGameplay.y1;

  return {
    videoGameplay,
    probesInsidePanel: {
      opaque: contains(0.685, 0.415),
      alphaClear: contains(0.65, 0.415),
      alphaHalf: contains(0.67, 0.415),
      alphaFull: contains(0.72, 0.415),
    },
  };
}

export async function editYaml(file, update, options = {}) {
  try {
    const document = parse(await fs.readFile(file, 'utf8'));
    update(document);
    // C++ source admission also accepts YAML 1.1: keys such as 'y' must not
    // accidentally become boolean keys when the fixture is rewritten.
    await fs.writeFile(file, stringify(document, { defaultKeyType: 'QUOTE_DOUBLE' }));
  } catch (error) {
    if (error instanceof CertificationPhaseError) throw error;
    throw phaseError('setup', `failed updating YAML fixture ${file}: ${error instanceof Error ? error.message : String(error)}`, {
      ...options,
      cause: error,
    });
  }
}

export async function createVideoCertificationProject(work, label, options = {}) {
  const dir = path.join(work, label, 'project');
  const sourceProjectDir = options.sourceProjectDir || path.join(repo, 'tests/projects/feature-lab');
  try {
    await fs.mkdir(path.dirname(dir), { recursive: true });
    await fs.cp(sourceProjectDir, dir, { recursive: true });
  } catch (cause) {
    throw phaseError('setup', `failed creating disposable Feature Lab copy at ${dir}`, {
      scenario: label,
      cause,
    });
  }

  const projectFile = path.join(dir, 'project.yaml');
  const roomFile = path.join(dir, 'records/rooms/world-composition.yaml');
  const animationFile = path.join(dir, 'records/animations/opaque-color-loop.yaml');
  await editYaml(projectFile, (project) => {
    project.entrypoint = { kind: 'room', id: 'world-composition' };
    project.settings.ui.systemLayouts = {};
  }, { scenario: label });

  let camera = null;
  await editYaml(roomFile, (room) => {
    camera = configureNeutralInlineStageCamera(room, { scenario: label });
  }, { scenario: label });

  return { dir, projectFile, roomFile, animationFile, camera };
}

// Feature Lab packages several videos. These suites certify only this one.
export function certifiedVideo(manifest) {
  return manifest.videos.find((video) => video.assetId === 'opaque-colors');
}

export async function changeVideoSource(dir, filename, mimeType, extension, options = {}) {
  const file = path.join(dir, 'records/assets/opaque-colors.yaml');
  const relative = 'assets/video/' + filename;
  let bytes;
  try {
    bytes = await fs.readFile(path.join(dir, relative));
  } catch (cause) {
    throw phaseError('setup', `failed reading synthetic video source ${relative}`, {
      ...options,
      cause,
    });
  }
  await editYaml(file, (asset) => {
    Object.assign(asset.data, {
      source: { type: 'project-file', path: relative },
      mimeType,
      extension,
      byteSize: bytes.length,
      contentHash: 'sha256:' + createHash('sha256').update(bytes).digest('hex'),
    });
  }, options);
}

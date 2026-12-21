import { createHash } from 'node:crypto';
import { existsSync, readdirSync, readFileSync, statSync } from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const CODE_POINT_COMPARE = (left, right) => (left < right ? -1 : left > right ? 1 : 0);

const DISALLOWED_SOURCE_EXTENSIONS = new Set(['.cpp', '.cc', '.cxx', '.c', '.h', '.hpp']);

const EXACT_ELIGIBLE_FILES = new Set([
  'tools/editor_tool/native_cli_help.txt',
  'cmake/NovelTeaLua.cmake',
  'cmake/NovelTeaRmlUi.cmake',
]);

const ELIGIBLE_DIR_PREFIXES = [
  'editor/src/shared/project-schema/',
  'editor/src/shared/project-workspace/',
  'engine/assets/system/ui/',
  'docs/adr/',
];

const ELIGIBLE_DIR_ROOTS = new Set(ELIGIBLE_DIR_PREFIXES.map((prefix) => prefix.slice(0, -1)));

const SHA256_HEX_RE = /^[0-9a-f]{64}$/;

export function parseWatchInput(rawInput) {
  if (typeof rawInput !== 'string' || rawInput.length === 0) {
    throw new Error(`Invalid watched input: expected non-empty string, got ${JSON.stringify(rawInput)}`);
  }
  const hashIndex = rawInput.indexOf('#');
  if (hashIndex !== -1 && rawInput.indexOf('#', hashIndex + 1) !== -1) {
    throw new Error(`Invalid watched input '${rawInput}': multiple '#' fragments are not allowed.`);
  }
  const filePath = hashIndex === -1 ? rawInput : rawInput.slice(0, hashIndex);
  const pointer = hashIndex === -1 ? null : rawInput.slice(hashIndex + 1);
  if (pointer !== null && pointer.length === 0) {
    throw new Error(`Invalid watched input '${rawInput}': empty JSON pointer after '#'.`);
  }
  return { filePath, pointer };
}

export function isDisallowedCppPath(value) {
  if (typeof value !== 'string') return false;
  const withoutFragment = value.split('#', 1)[0].split(' ', 1)[0];
  const ext = path.posix.extname(withoutFragment).toLowerCase();
  return DISALLOWED_SOURCE_EXTENSIONS.has(ext);
}

export function validateWatchInputEligibility(rawInput) {
  const { filePath, pointer } = parseWatchInput(rawInput);

  if (filePath.includes('\\') || path.posix.isAbsolute(filePath) || path.win32.isAbsolute(filePath)) {
    throw new Error(`Invalid watched path '${rawInput}': must be a POSIX repository-relative path.`);
  }
  const segments = filePath.split('/');
  if (segments.some((segment) => segment === '' || segment === '.' || segment === '..')) {
    if (!(filePath.endsWith('/') && segments.length > 1 && segments.at(-1) === '' && !segments.slice(0, -1).some((s) => s === '' || s === '.' || s === '..'))) {
      throw new Error(`Invalid watched path '${rawInput}': traversal or non-canonical segments are not allowed.`);
    }
  }
  if (isDisallowedCppPath(filePath)) {
    throw new Error(`Disallowed C/C++ watched path '${rawInput}': implementation files must never be watched for docs drift.`);
  }

  const normalized = filePath.endsWith('/') ? filePath.slice(0, -1) : filePath;
  const isContractJson =
    /^engine\/contracts\/[^/]+\.json$/.test(normalized);
  const isRmlUiPatch =
    /^cmake\/patches\/rmlui-[^/]+$/.test(normalized);
  const isExactFile = EXACT_ELIGIBLE_FILES.has(normalized);
  const isEligibleDir =
    ELIGIBLE_DIR_ROOTS.has(normalized) ||
    ELIGIBLE_DIR_PREFIXES.some((prefix) => normalized.startsWith(prefix));

  if (!isContractJson && !isRmlUiPatch && !isExactFile && !isEligibleDir) {
    throw new Error(`Ineligible watched path '${rawInput}': not in the approved non-C++ contract input allowlist.`);
  }

  if (pointer !== null && !isContractJson) {
    throw new Error(`Invalid watched input '${rawInput}': '#pointer' selectors are only allowed on engine/contracts/*.json.`);
  }

  return { filePath: normalized, pointer };
}

function canonicalizeJson(value) {
  if (Array.isArray(value)) return value.map(canonicalizeJson);
  if (!value || typeof value !== 'object') return value;
  return Object.fromEntries(
    Object.entries(value)
      .sort(([left], [right]) => CODE_POINT_COMPARE(left, right))
      .map(([key, nested]) => [key, canonicalizeJson(nested)]),
  );
}

function sha256Hex(text) {
  return createHash('sha256').update(text, 'utf8').digest('hex');
}

function normalizeText(text) {
  return text.replaceAll('\r\n', '\n');
}

// Resolves dotted property paths plus `[field=value]` selectors on arrays of objects
// (e.g. `namespaces.audio`, `roles[id=engine-3d]`, `components[tag=nt-active-text]`).
export function resolveContractPointer(document, pointer, contextLabel) {
  const segments = pointer.split('.');
  let current = document;
  for (const segment of segments) {
    if (!segment) {
      throw new Error(`Invalid pointer '${pointer}' for '${contextLabel}': empty segment.`);
    }
    const selectorMatch = /^([^[\]]+)\[([^[\]=]+)=([^[\]]+)\]$/.exec(segment);
    if (selectorMatch) {
      const [, propName, matchKey, matchValue] = selectorMatch;
      if (!current || typeof current !== 'object' || !Object.hasOwn(current, propName)) {
        throw new Error(`Pointer '${pointer}' not found in '${contextLabel}': missing property '${propName}'.`);
      }
      const list = current[propName];
      if (!Array.isArray(list)) {
        throw new Error(`Pointer '${pointer}' invalid in '${contextLabel}': '${propName}' is not an array.`);
      }
      const matches = list.filter(
        (item) => item && typeof item === 'object' && String(item[matchKey]) === matchValue,
      );
      if (matches.length !== 1) {
        throw new Error(
          `Pointer '${pointer}' in '${contextLabel}' matched ${matches.length} items for ${propName}[${matchKey}=${matchValue}] (expected exactly 1).`,
        );
      }
      current = matches[0];
      continue;
    }

    if (current === null || typeof current !== 'object' || Array.isArray(current)) {
      throw new Error(`Pointer '${pointer}' not found in '${contextLabel}': cannot traverse '${segment}'.`);
    }
    if (!Object.hasOwn(current, segment)) {
      throw new Error(`Pointer '${pointer}' not found in '${contextLabel}': missing key '${segment}'.`);
    }
    current = current[segment];
  }
  return current;
}

function collectFilesRecursive(baseDir, currentDir, out) {
  const entries = readdirSync(currentDir, { withFileTypes: true }).sort((left, right) =>
    CODE_POINT_COMPARE(left.name, right.name),
  );
  for (const entry of entries) {
    const abs = path.join(currentDir, entry.name);
    if (entry.isDirectory()) {
      collectFilesRecursive(baseDir, abs, out);
      continue;
    }
    if (!entry.isFile()) continue;
    const rel = path.relative(baseDir, abs).split(path.sep).join('/');
    out.push({ rel, abs });
  }
}

// A projection includes the nested object and array item types reachable from it.
function withProjectionTypes(target, types) {
  const referenced = Object.create(null);
  function visit(value) {
    if (!value || typeof value !== 'object') return;
    const { ref } = value;
    if (typeof ref === 'string' && !Object.hasOwn(referenced, ref)) {
      if (!types || !Object.hasOwn(types, ref)) {
        throw new Error(`Unknown RmlUi projection type '${ref}'.`);
      }
      referenced[ref] = types[ref];
      visit(types[ref]);
    }
    for (const child of Object.values(value)) visit(child);
  }
  visit(target);
  return Object.keys(referenced).length ? { target, referenced } : target;
}

export function computeWatchFingerprint(rootDir, rawInput) {
  const { filePath, pointer } = validateWatchInputEligibility(rawInput);
  const absPath = path.join(rootDir, ...filePath.split('/'));
  if (!existsSync(absPath)) {
    throw new Error(`Watched input does not exist: '${rawInput}' (resolved: ${absPath}).`);
  }
  const stat = statSync(absPath);

  if (stat.isDirectory()) {
    if (pointer !== null) {
      throw new Error(`Invalid watched input '${rawInput}': pointer cannot be applied to a directory.`);
    }
    const files = [];
    collectFilesRecursive(absPath, absPath, files);
    if (files.length === 0) {
      throw new Error(`Watched directory is empty: '${rawInput}'.`);
    }
    const lines = files.map(({ rel, abs }) => {
      const content = readFileSync(abs, 'utf8');
      const digest = rel.endsWith('.json')
        ? sha256Hex(JSON.stringify(canonicalizeJson(JSON.parse(content))))
        : sha256Hex(normalizeText(content));
      return `${rel}:${digest}`;
    });
    return sha256Hex(lines.join('\n') + '\n');
  }

  if (!stat.isFile()) {
    throw new Error(`Watched input must be a regular file or directory: '${rawInput}'.`);
  }

  const content = readFileSync(absPath, 'utf8');
  if (filePath.endsWith('.json')) {
    let parsed;
    try {
      parsed = JSON.parse(content);
    } catch (error) {
      throw new Error(`Failed to parse JSON for '${rawInput}': ${error.message}`);
    }
    const target = pointer === null ? parsed : resolveContractPointer(parsed, pointer, filePath);
    const watched = pointer !== null && filePath === 'engine/contracts/rmlui-data-model.json'
      ? withProjectionTypes(target, parsed.types)
      : target;
    return sha256Hex(JSON.stringify(canonicalizeJson(watched)));
  }

  return sha256Hex(normalizeText(content));
}

function listDocFiles(docsDir) {
  if (!existsSync(docsDir) || !statSync(docsDir).isDirectory()) {
    throw new Error(`Documentation directory does not exist: ${docsDir}`);
  }
  const files = [];
  collectFilesRecursive(docsDir, docsDir, files);
  return files.map((entry) => entry.rel).sort(CODE_POINT_COMPARE);
}

const TARGET_CONFIGS = {
  'agent-kit': {
    provenanceFile: 'editor/agent-kit-provenance.json',
    docsDir: 'editor/agent-kit',
    requireExactInventory: true,
  },
  site: {
    provenanceFile: 'site/docs-provenance.json',
    docsDir: 'site/src/content/docs/docs/dev/guides',
    requireExactInventory: false,
  },
};

export function checkProvenanceTarget(rootDir, targetName) {
  const config = TARGET_CONFIGS[targetName];
  if (!config) {
    throw new Error(`Unknown drift-check target '${targetName}'. Expected 'agent-kit', 'site', or 'all'.`);
  }

  const provenanceAbs = path.join(rootDir, ...config.provenanceFile.split('/'));
  if (!existsSync(provenanceAbs) || !statSync(provenanceAbs).isFile()) {
    return {
      target: targetName,
      ok: false,
      errors: [`Missing provenance manifest: ${config.provenanceFile}`],
      drifted: [],
      checkedWatches: 0,
      checkedDocuments: 0,
    };
  }

  let provenance;
  try {
    provenance = JSON.parse(readFileSync(provenanceAbs, 'utf8'));
  } catch (error) {
    return {
      target: targetName,
      ok: false,
      errors: [`Invalid JSON in ${config.provenanceFile}: ${error.message}`],
      drifted: [],
      checkedWatches: 0,
      checkedDocuments: 0,
    };
  }

  const errors = [];
  const drifted = [];
  let checkedWatches = 0;

  if (!provenance || typeof provenance !== 'object' || !provenance.documents || typeof provenance.documents !== 'object') {
    errors.push(`${config.provenanceFile} must contain a 'documents' object.`);
    return { target: targetName, ok: false, errors, drifted, checkedWatches, checkedDocuments: 0 };
  }

  const sources = provenance.sources && typeof provenance.sources === 'object' ? provenance.sources : null;
  const docPaths = Object.keys(provenance.documents).sort(CODE_POINT_COMPARE);

  const docsAbs = path.join(rootDir, ...config.docsDir.split('/'));
  try {
    const actualDocs = listDocFiles(docsAbs);
    const actualSet = new Set(actualDocs);
    const provSet = new Set(docPaths);
    if (config.requireExactInventory) {
      for (const rel of actualDocs) {
        if (!provSet.has(rel)) {
          errors.push(`Missing provenance entry for '${config.docsDir}/${rel}'.`);
        }
      }
    }
    for (const rel of docPaths) {
      if (!actualSet.has(rel)) {
        errors.push(`Orphan provenance entry '${rel}' has no matching file under '${config.docsDir}/'.`);
      }
    }
  } catch (error) {
    errors.push(error.message);
  }

  for (const docPath of docPaths) {
    const entry = provenance.documents[docPath];
    if (!entry || typeof entry !== 'object') {
      errors.push(`Provenance entry for '${docPath}' must be an object.`);
      continue;
    }

    if (Array.isArray(entry.sources)) {
      for (const ref of entry.sources) {
        if (sources && (!ref?.source || !Object.hasOwn(sources, ref.source))) {
          errors.push(`Document '${docPath}' references unknown source identity '${ref?.source}'.`);
        }
        if (Array.isArray(ref?.areas)) {
          for (const area of ref.areas) {
            if (isDisallowedCppPath(area)) {
              errors.push(`Document '${docPath}' lists disallowed C/C++ path in sources.areas: '${area}'.`);
            }
          }
        }
      }
    }

    if (!Array.isArray(entry.watches) || entry.watches.length === 0) {
      errors.push(`Document '${docPath}' must declare at least one entry in 'watches'.`);
      continue;
    }

    const seenInputs = new Set();
    for (const watch of entry.watches) {
      if (!watch || typeof watch !== 'object') {
        errors.push(`Document '${docPath}' has a non-object watch entry.`);
        continue;
      }
      const { input, sha256 } = watch;
      if (typeof input !== 'string' || input.length === 0) {
        errors.push(`Document '${docPath}' has a watch entry with missing 'input'.`);
        continue;
      }
      if (seenInputs.has(input)) {
        errors.push(`Document '${docPath}' has duplicate watch entry '${input}'.`);
        continue;
      }
      seenInputs.add(input);
      if (typeof sha256 !== 'string' || !SHA256_HEX_RE.test(sha256)) {
        errors.push(`Document '${docPath}' watch '${input}' must declare a 64-char lowercase hex 'sha256'.`);
        continue;
      }

      let actualHash;
      try {
        actualHash = computeWatchFingerprint(rootDir, input);
      } catch (error) {
        errors.push(`Document '${docPath}': ${error.message}`);
        continue;
      }

      checkedWatches += 1;
      if (actualHash !== sha256) {
        drifted.push({
          document: docPath,
          input,
          expected: sha256,
          actual: actualHash,
        });
      }
    }
  }

  return {
    target: targetName,
    ok: errors.length === 0 && drifted.length === 0,
    errors,
    drifted,
    checkedWatches,
    checkedDocuments: docPaths.length,
  };
}

function parseCliArgs(argv) {
  let target = null;
  let rootDir = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..', '..');

  for (let i = 0; i < argv.length; i += 1) {
    const arg = argv[i];
    if (arg === '--target') {
      target = argv[i + 1] ?? null;
      i += 1;
      continue;
    }
    if (arg.startsWith('--target=')) {
      target = arg.slice('--target='.length);
      continue;
    }
    if (arg === '--root') {
      const value = argv[i + 1];
      if (!value) throw new Error('--root requires a directory path.');
      rootDir = path.resolve(value);
      i += 1;
      continue;
    }
    if (arg.startsWith('--root=')) {
      const value = arg.slice('--root='.length);
      if (!value) throw new Error('--root requires a directory path.');
      rootDir = path.resolve(value);
      continue;
    }
    throw new Error(`Unknown argument '${arg}'. Usage: check-docs-drift.mjs --target agent-kit|site|all [--root <dir>]`);
  }

  if (!target || !['agent-kit', 'site', 'all'].includes(target)) {
    throw new Error("Missing or invalid --target. Expected 'agent-kit', 'site', or 'all'.");
  }

  return { target, rootDir };
}

function runCli() {
  let parsed;
  try {
    parsed = parseCliArgs(process.argv.slice(2));
  } catch (error) {
    console.error(error.message);
    process.exitCode = 2;
    return;
  }

  const targets = parsed.target === 'all' ? ['agent-kit', 'site'] : [parsed.target];
  let failed = false;

  for (const target of targets) {
    const result = checkProvenanceTarget(parsed.rootDir, target);
    if (result.ok) {
      console.log(
        `[docs-drift] ${target}: OK (${result.checkedDocuments} documents, ${result.checkedWatches} watches verified)`,
      );
      continue;
    }
    failed = true;
    console.error(`[docs-drift] ${target}: FAILED`);
    for (const error of result.errors) {
      console.error(`  error: ${error}`);
    }
    for (const drift of result.drifted) {
      console.error(
        `  drift: ${drift.document} <- ${drift.input} (expected ${drift.expected.slice(0, 12)}, got ${drift.actual.slice(0, 12)})`,
      );
    }
  }

  if (failed) {
    process.exitCode = 1;
  }
}

const isDirectExecution =
  process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url);
if (isDirectExecution) {
  runCli();
}

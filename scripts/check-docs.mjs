import { execFileSync } from 'node:child_process';
import { existsSync, readFileSync } from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const CONFIG_FILE = 'docs/guides.json';
const MAP_FILE = 'docs/OVERVIEW.md';
const ARCHIVE_DIR = 'docs/archive';
const GUIDE_WORD_LIMIT = 1000;
const REQUIRED_HEADINGS = [
  'Owns / does not own',
  'How it works',
  'Main files',
  'Common changes',
  'Rules',
  'Testing',
  'Read more',
];

// These never hold tracked files, but documents name them often enough to require the marker.
const UNTRACKED_ROOTS = ['build', 'refs'];
const SOURCE_EXTENSION_RE = /\.(?:c|cc|cpp|cxx|h|hpp|cmake|mjs|tsx?|md)$/;
const NOT_IN_REPO_RE = /<!--\s*not-in-repo:([\s\S]*?)-->/g;

const isWithin = (file, folder) => file === folder || file.startsWith(`${folder}/`);

function readRepository(rootDir) {
  // Untracked files count, so that a new folder fails before it is committed.
  const output = execFileSync(
    'git',
    ['-C', rootDir, 'ls-files', '-z', '--cached', '--others', '--exclude-standard'],
    { encoding: 'utf8', maxBuffer: 64 * 1024 * 1024 },
  );
  const files = new Set(
    output.split('\0').filter((file) => file && existsSync(path.join(rootDir, file))),
  );
  const folders = new Set(['.']);
  const suffixes = new Set();
  for (const file of files) {
    const segments = file.split('/');
    for (let i = 1; i < segments.length; i += 1) folders.add(segments.slice(0, i).join('/'));
    for (let i = 0; i < segments.length; i += 1) suffixes.add(segments.slice(i).join('/'));
  }
  const roots = new Set([...UNTRACKED_ROOTS, ...[...folders].filter((f) => !f.includes('/') && f !== '.')]);
  return { files, folders, suffixes, roots, has: (p) => files.has(p) || folders.has(p) };
}

function readConfig(rootDir) {
  const config = JSON.parse(readFileSync(path.join(rootDir, CONFIG_FILE), 'utf8'));
  const isList = (value) => Array.isArray(value) && value.every((item) => typeof item === 'string' && item);
  if (!isList(config.sourceRoots) || !isList(config.excludedFolders) || !Array.isArray(config.guides)) {
    throw new Error(`${CONFIG_FILE} must contain 'sourceRoots', 'excludedFolders' and 'guides' lists.`);
  }
  for (const entry of config.guides) {
    if (
      typeof entry?.name !== 'string' ||
      typeof entry.guide !== 'string' ||
      typeof entry.converted !== 'boolean' ||
      !isList(entry.folders) ||
      !isList(entry.documents)
    ) {
      throw new Error(
        `${CONFIG_FILE}: each guide needs 'name', 'guide', 'converted' (true or false), 'folders' and 'documents'. Got ${JSON.stringify(entry)}.`,
      );
    }
  }
  return config;
}

function checkFolders(config, repo, errors) {
  const owners = new Map();
  for (const { name, folders } of config.guides) {
    for (const folder of folders) {
      if (owners.has(folder)) {
        errors.push(`${CONFIG_FILE}: folder '${folder}' is listed under both '${owners.get(folder)}' and '${name}'. Keep one.`);
      }
      owners.set(folder, name);
    }
  }
  for (const folder of [...config.sourceRoots, ...config.excludedFolders, ...owners.keys()]) {
    if (!repo.folders.has(folder)) {
      errors.push(`${CONFIG_FILE}: folder '${folder}' does not exist. Remove or correct the entry.`);
    }
  }
  const known = new Set([...config.sourceRoots, ...config.excludedFolders, ...owners.keys()]);
  for (const folder of [...repo.folders].sort()) {
    if (folder === '.' || !config.sourceRoots.includes(path.posix.dirname(folder)) || known.has(folder)) continue;
    errors.push(
      `Source folder '${folder}' is not listed under any guide. Add it to 'folders' of the guide that covers it in ${CONFIG_FILE}, and describe it in that guide.`,
    );
  }
}

// A document belongs to the guide with the longest matching entry, like source folders.
function assignDocuments(config, repo, errors) {
  const entries = [];
  const seen = new Set();
  for (const area of config.guides) {
    for (const entry of new Set([area.guide, ...area.documents])) {
      if (seen.has(entry)) errors.push(`${CONFIG_FILE}: document '${entry}' is listed under more than one guide. Keep one.`);
      seen.add(entry);
      if (entry !== area.guide && !repo.has(entry)) {
        errors.push(`${CONFIG_FILE}: document '${entry}' does not exist. Remove or correct the entry.`);
      }
      entries.push({ entry, area });
    }
  }
  entries.sort((left, right) => right.entry.length - left.entry.length);

  const areas = new Map();
  for (const file of [...repo.files].sort()) {
    if (!isWithin(file, 'docs') || !file.endsWith('.md') || isWithin(file, ARCHIVE_DIR)) continue;
    const match = entries.find(({ entry }) => isWithin(file, entry));
    if (match) areas.set(file, match.area);
    else errors.push(`Document '${file}' belongs to no guide. Add it to 'documents' of a guide in ${CONFIG_FILE}.`);
  }
  return areas;
}

// Blanks keep their newlines so reported line numbers stay correct.
const blank = (text) => text.replace(/[^\n]/g, ' ');

function expandBraces(token) {
  const match = /^(.*?)\{([^{}]*,[^{}]*)\}(.*)$/.exec(token);
  if (!match) return [token];
  return match[2].split(',').flatMap((option) => expandBraces(match[1] + option.trim() + match[3]));
}

function extractReferences(markdown) {
  const references = [];
  const lineAt = (index) => markdown.slice(0, index).split('\n').length;
  const addCode = (code, index) => {
    const joined = code.replace(/\{[^{}]*\}/g, (group) => group.replace(/\s/g, ''));
    for (const { 0: word, index: offset } of joined.matchAll(/[^\s"'`=()[\]|;]+/g)) {
      for (const token of expandBraces(word)) {
        const cleaned = token
          .replace(/^\.\/(?=.)/, '')
          .replace(/(?:#|::).*$/, '')
          .replace(/(?::\d+(?:-\d+)?)+$/, '')
          .replace(/[.,:]+$/, '');
        references.push({ target: cleaned, line: lineAt(index + offset), link: false });
      }
    }
  };

  let text = markdown.replace(/<!--[\s\S]*?-->/g, blank);
  text = text.replace(/^([ \t>]*)(`{3,}|~{3,})[^\n]*\n([\s\S]*?)^[ \t>]*\2[`~]*[ \t]*$/gm, (block, indent, fence, body, index) => {
    addCode(body, index + block.indexOf('\n') + 1);
    return blank(block);
  });
  text = text.replace(/(?<!`)(`+)(?!`)([\s\S]*?[^`])\1(?!`)/g, (span, ticks, code, index) => {
    addCode(code, index + ticks.length);
    return blank(span);
  });
  const addLink = (raw, index) => {
    if (/^(?:[a-z][a-z0-9+.-]*:|\/\/|#)/i.test(raw)) return;
    let target = raw.replace(/[?#].*$/, '');
    try {
      target = decodeURIComponent(target);
    } catch {
      // Keep the raw target; it is then reported as missing.
    }
    references.push({ target, line: lineAt(index), link: true });
  };
  for (const match of text.matchAll(/\]\(\s*<?([^\s)>]+)>?[^)]*\)/g)) addLink(match[1], match.index);
  for (const match of text.matchAll(/^ {0,3}\[[^\]]+\]:\s*<?([^\s>]+)>?/gm)) addLink(match[1], match.index);
  return references;
}

function globMatches(pattern, repo) {
  const source = pattern
    .replace(/[.+^${}()|[\]\\]/g, '\\$&')
    .replace(/\*+/g, (stars) => (stars.length > 1 ? '.*' : '[^/]*'))
    .replace(/\?/g, '[^/]');
  const re = new RegExp(`^${source}$`);
  return [...repo.files, ...repo.folders].some((file) => re.test(file));
}

// Returns null for text that does not name a repository path.
function resolveReference({ target, link }, document, repo) {
  const trimmed = target.replace(/\/+$/, '');
  const relative = path.posix.normalize(path.posix.join(path.posix.dirname(document), trimmed || '.'));
  if (link) return { path: relative, exists: repo.has(relative) };

  if (!/^[\w@.+*?-]+(?:\/[\w@.+*?-]+)*$/.test(trimmed) || trimmed.includes('...')) return null;
  if (trimmed.startsWith('../')) return { path: relative, exists: repo.has(relative) };
  if (repo.has(relative)) return { path: relative, exists: true };
  const isRooted = trimmed.includes('/') && repo.roots.has(trimmed.split('/', 1)[0]);
  const isGlob = /[*?]/.test(trimmed);
  if (isRooted) return { path: trimmed, exists: isGlob ? globMatches(trimmed, repo) : repo.has(trimmed) };
  if (isGlob || !SOURCE_EXTENSION_RE.test(trimmed) || /^\.[\w.]+$/.test(trimmed)) return null;
  return { path: trimmed, exists: repo.suffixes.has(trimmed) };
}

function readDocument(rootDir, file, repo) {
  const text = readFileSync(path.join(rootDir, file), 'utf8').replaceAll('\r\n', '\n');
  const external = [...text.matchAll(NOT_IN_REPO_RE)].flatMap((match) => match[1].trim().split(/\s+/));
  const isExternal = (target) =>
    external.some((entry) =>
      entry.endsWith('/') ? isWithin(target, entry.slice(0, -1)) : target === entry,
    );
  const references = [];
  for (const reference of extractReferences(text)) {
    const resolved = resolveReference(reference, file, repo);
    if (resolved) references.push({ ...resolved, line: reference.line, external: isExternal(resolved.path) });
  }
  return { text, references };
}

function checkGuide(area, documents, errors) {
  const document = documents.get(area.guide);
  if (!document) {
    errors.push(`${area.guide}: guide '${area.name}' is marked converted but the file does not exist.`);
    return;
  }
  const text = document.text.replace(/<!--[\s\S]*?-->/g, '');
  const prose = text.replace(/^(`{3,}|~{3,})[\s\S]*?^\1/gm, '');
  const headings = [...prose.matchAll(/^## +(.+?) *#*$/gm)].map((match) => match[1].toLowerCase());
  const positions = REQUIRED_HEADINGS.map((heading) => headings.indexOf(heading.toLowerCase()));
  const missing = REQUIRED_HEADINGS.filter((_, i) => positions[i] === -1);
  for (const heading of missing) errors.push(`${area.guide}: required heading '## ${heading}' is missing.`);
  if (!missing.length && positions.some((position, i) => i > 0 && position < positions[i - 1])) {
    errors.push(`${area.guide}: required headings are out of order. Use: ${REQUIRED_HEADINGS.join(', ')}.`);
  }
  const words = text.split(/\s+/).filter(Boolean).length;
  if (words > GUIDE_WORD_LIMIT) {
    errors.push(`${area.guide}: ${words} words is over the ${GUIDE_WORD_LIMIT}-word guide limit. Shorten it or move detail to a linked reference.`);
  }
}

export function checkDocs(rootDir) {
  const errors = [];
  const config = readConfig(rootDir);
  const repo = readRepository(rootDir);
  checkFolders(config, repo, errors);
  const areas = assignDocuments(config, repo, errors);

  const documents = new Map();
  for (const file of new Set([MAP_FILE, ...areas.keys()])) {
    if (repo.files.has(file)) documents.set(file, readDocument(rootDir, file, repo));
  }
  if (!documents.has(MAP_FILE)) errors.push(`Documentation map '${MAP_FILE}' does not exist.`);

  const reachable = new Set([MAP_FILE]);
  for (const file of reachable) {
    for (const reference of documents.get(file)?.references ?? []) {
      if (documents.has(reference.path)) reachable.add(reference.path);
    }
  }

  for (const [file, area] of areas) {
    if (!area.converted) continue;
    for (const reference of documents.get(file).references) {
      if (reference.exists || reference.external) continue;
      errors.push(
        `${file}:${reference.line}: '${reference.path}' does not exist. Correct it, or add '<!-- not-in-repo: ${reference.path} -->' to this document if the file is generated or external.`,
      );
    }
    if (!reachable.has(file)) {
      errors.push(`${file}: cannot be reached from ${MAP_FILE}. Link it from its guide, or move it to ${ARCHIVE_DIR}/ if it is history.`);
    }
  }

  const converted = config.guides.filter((area) => area.converted);
  for (const area of converted) checkGuide(area, documents, errors);
  return { errors, documents: areas.size, guides: config.guides.length, converted: converted.length };
}

function runCli() {
  const args = process.argv.slice(2);
  if (args.length !== 0 && !(args.length === 2 && args[0] === '--root')) {
    console.error('Usage: check-docs.mjs [--root <dir>]');
    process.exitCode = 2;
    return;
  }
  const rootDir = args[1] ?? path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
  let result;
  try {
    result = checkDocs(path.resolve(rootDir));
  } catch (error) {
    console.error(`[docs] ${error.message}`);
    process.exitCode = 2;
    return;
  }
  if (result.errors.length === 0) {
    console.log(`[docs] OK (${result.documents} documents, ${result.converted} of ${result.guides} guides converted)`);
    return;
  }
  console.error(`[docs] FAILED (${result.errors.length})`);
  for (const error of result.errors) console.error(`  error: ${error}`);
  process.exitCode = 1;
}

if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) runCli();

import type { DialogueLineCue } from './authoring-dialogues';

export interface DialogueCueMarkupDiagnostic {
  offset: number;
  message: string;
}

export interface ParsedDialogueCueMarkup {
  text: string;
  cues: DialogueLineCue[];
  diagnostics: DialogueCueMarkupDiagnostic[];
}

const semanticPrefix = '[nt-cue ';

type SemanticDialogueCue = Exclude<DialogueLineCue, { kind: 'active-text' | 'invalid-markup' }>;

function encodePayload(cue: SemanticDialogueCue): string {
  const { id: _id, kind: _kind, position: _position, ...payload } = cue;
  return encodeURIComponent(JSON.stringify(payload));
}

function semanticToken(cue: SemanticDialogueCue): string {
  return `${semanticPrefix}id=${encodeURIComponent(cue.id)} kind=${cue.kind} data=${encodePayload(cue)}]`;
}

export function serializeDialogueCueMarkup(text: string, cues: readonly DialogueLineCue[]): string {
  const codePoints = Array.from(text);
  const byPosition = new Map<number, DialogueLineCue[]>();
  for (const cue of cues) {
    const list = byPosition.get(cue.position.offset) ?? [];
    list.push(cue);
    byPosition.set(cue.position.offset, list);
  }
  for (const list of byPosition.values())
    list.sort(
      (left, right) =>
        left.position.order - right.position.order || left.id.localeCompare(right.id),
    );

  let result = '';
  for (let offset = 0; offset <= codePoints.length; ++offset) {
    for (const cue of byPosition.get(offset) ?? []) {
      if (cue.kind === 'active-text' || cue.kind === 'invalid-markup') result += cue.token;
      else result += semanticToken(cue);
    }
    if (offset < codePoints.length) {
      const char = codePoints[offset];
      result += char === '[' || char === ']' ? char + char : char;
    }
  }
  return result;
}

function parseSemanticToken(
  token: string,
  position: DialogueLineCue['position'],
): { cue?: DialogueLineCue; message?: string } {
  const body = token.slice(semanticPrefix.length, -1).trim();
  const fields = new Map<string, string>();
  for (const part of body.split(/\s+/u)) {
    const equals = part.indexOf('=');
    if (equals <= 0) return { message: `Malformed semantic cue field '${part}'.` };
    fields.set(part.slice(0, equals), part.slice(equals + 1));
  }
  const encodedId = fields.get('id');
  const kind = fields.get('kind');
  const encodedData = fields.get('data');
  if (!encodedId || !kind || encodedData === undefined)
    return { message: 'Semantic cue requires id, kind, and data fields.' };

  let id: string;
  let payload: unknown;
  try {
    id = decodeURIComponent(encodedId);
    payload = JSON.parse(decodeURIComponent(encodedData));
  } catch {
    return { message: 'Semantic cue contains invalid percent-encoding or JSON data.' };
  }
  if (!payload || typeof payload !== 'object' || Array.isArray(payload))
    return { message: 'Semantic cue data must decode to an object.' };

  const candidate = { id, kind, position, ...payload };
  if (
    kind !== 'speaker-expression' &&
    kind !== 'stage' &&
    kind !== 'media' &&
    kind !== 'gesture' &&
    kind !== 'voice' &&
    kind !== 'sound-effect' &&
    kind !== 'audio-filter' &&
    kind !== 'model-playback' &&
    kind !== 'camera'
  )
    return { message: `Unknown semantic cue kind '${kind}'.` };
  return { cue: candidate as DialogueLineCue };
}

const pairedFormattingTags = new Set([
  'b',
  'i',
  'u',
  's',
  'font',
  'style',
  'obj',
  'size',
  'color',
  'speed',
  'fx',
]);

function scanSayTag(
  source: string,
  openBracket: number,
): { endIndex: number; operand?: string; error?: string } {
  let pos = openBracket + 5; // right after "[say="
  if (pos >= source.length || source[pos] !== '"') {
    return { endIndex: source.indexOf(']', pos), error: '[say] operand must be double-quoted.' };
  }
  ++pos;
  let operand = '';
  let error: string | undefined;
  while (pos < source.length) {
    const ch = source[pos];
    if (ch === '\\') {
      if (pos + 1 >= source.length) {
        return { endIndex: -1, error: 'Unclosed quote in [say] tag.' };
      }
      const next = source[pos + 1];
      if (next === '"' || next === '\\') {
        operand += next;
      } else {
        error ??= 'Unknown escape in [say] operand.';
      }
      pos += 2;
      continue;
    }
    if (ch === '"') {
      ++pos;
      if (pos >= source.length) {
        return { endIndex: -1, error: 'Unterminated [say] tag.' };
      }
      if (source[pos] !== ']') {
        return {
          endIndex: source.indexOf(']', pos),
          error: error ?? 'Unexpected characters after [say] operand.',
        };
      }
      if (error) return { endIndex: pos, error };
      if (operand.length === 0) {
        return { endIndex: pos, error: '[say] operand must not be empty.' };
      }
      return { endIndex: pos, operand };
    }
    operand += ch;
    ++pos;
  }
  return { endIndex: -1, error: 'Unclosed quote in [say] tag.' };
}

export interface ParseDialogueCueMarkupOptions {
  staticText?: boolean;
}

export function parseDialogueCueMarkup(
  source: string,
  options: ParseDialogueCueMarkupOptions = {},
): ParsedDialogueCueMarkup {
  let text = '';
  const cues: DialogueLineCue[] = [];
  const diagnostics: DialogueCueMarkupDiagnostic[] = [];
  const openTags: string[] = [];
  let plainOffset = 0;
  let order = 0;

  const pushInvalid = (token: string, position: DialogueLineCue['position'], message: string) => {
    diagnostics.push({ offset: position.offset, message });
    cues.push({
      id: `invalid-${position.offset}-${position.order}`,
      kind: 'invalid-markup',
      position,
      token,
      message,
    });
  };

  for (let index = 0; index < source.length;) {
    const char = source[index];
    if ((char === '[' || char === ']') && source[index + 1] === char) {
      text += char;
      index += 2;
      ++plainOffset;
      order = 0;
      continue;
    }
    const codePoint = source.codePointAt(index);
    if (codePoint === undefined) break;
    if (source[index] !== '[') {
      const value = String.fromCodePoint(codePoint);
      text += value;
      index += value.length;
      ++plainOffset;
      order = 0;
      continue;
    }

    if (source.startsWith('say=', index + 1)) {
      const scanned = scanSayTag(source, index);
      const token =
        scanned.endIndex < 0 ? source.slice(index) : source.slice(index, scanned.endIndex + 1);
      const position = { offset: plainOffset, order: order++ };
      if (options.staticText) {
        pushInvalid(token, position, 'Pronunciation tags are not permitted in static text.');
      } else if (openTags.includes('say')) {
        pushInvalid(token, position, 'Nested [say] span.');
      } else if (scanned.error) {
        pushInvalid(token, position, scanned.error);
      } else {
        openTags.push('say');
        cues.push({
          id: `text-${plainOffset}-${position.order}`,
          kind: 'active-text',
          position,
          token,
        });
      }
      if (scanned.endIndex < 0) break;
      index = scanned.endIndex + 1;
      continue;
    }

    const close = source.indexOf(']', index + 1);
    if (close < 0) {
      const message = 'Unclosed Dialogue/ActiveText markup token.';
      pushInvalid(source.slice(index), { offset: plainOffset, order }, message);
      break;
    }
    const token = source.slice(index, close + 1);
    const body = token.slice(1, -1);
    const position = { offset: plainOffset, order: order++ };
    if (token.startsWith(semanticPrefix)) {
      const parsed = parseSemanticToken(token, position);
      if (parsed.cue) cues.push(parsed.cue);
      else pushInvalid(token, position, parsed.message ?? 'Malformed semantic cue.');
    } else if (body === 'say' || body.startsWith('say ') || body.startsWith('say\t')) {
      pushInvalid(
        token,
        position,
        options.staticText
          ? 'Pronunciation tags are not permitted in static text.'
          : `Unknown tag or invalid operand: ${body}`,
      );
    } else if (body.startsWith('/')) {
      const closing = body.slice(1);
      if (closing === 'say') {
        if (openTags[openTags.length - 1] !== 'say') {
          pushInvalid(token, position, 'Unmatched or misnested closing [/say] tag.');
        } else {
          openTags.pop();
          cues.push({
            id: `text-${plainOffset}-${position.order}`,
            kind: 'active-text',
            position,
            token,
          });
        }
      } else if (openTags[openTags.length - 1] === 'say') {
        pushInvalid(token, position, 'Unmatched or misnested closing tag.');
      } else {
        if (openTags[openTags.length - 1] === closing) openTags.pop();
        cues.push({
          id: `text-${plainOffset}-${position.order}`,
          kind: 'active-text',
          position,
          token,
        });
      }
    } else {
      const inSay = openTags.includes('say');
      if (inSay && body.startsWith('icon=')) {
        pushInvalid(token, position, '[icon] is not permitted inside [say].');
      } else if (inSay && (body === 'wait' || body === 'fast' || body === 'nw')) {
        pushInvalid(token, position, 'Pacing tags are not permitted inside [say].');
      } else if (
        inSay &&
        (body === 'page' || body.startsWith('page ') || body.startsWith('pause '))
      ) {
        pushInvalid(
          token,
          position,
          body.startsWith('page')
            ? '[page] breaks are not permitted inside [say].'
            : 'Pacing tags are not permitted inside [say].',
        );
      } else {
        const sep = body.search(/[= ]/u);
        const tagName = sep < 0 ? body : body.slice(0, sep);
        if (inSay && pairedFormattingTags.has(tagName)) {
          openTags.push(tagName);
        }
        cues.push({
          id: `text-${plainOffset}-${position.order}`,
          kind: 'active-text',
          position,
          token,
        });
      }
    }
    index = close + 1;
  }
  if (openTags.includes('say')) {
    diagnostics.push({ offset: plainOffset, message: 'Unclosed [say] span.' });
  }
  return { text, cues, diagnostics };
}

export function renderActiveTextFromDialogueCues(
  text: string,
  cues: readonly DialogueLineCue[],
): string {
  return serializeDialogueCueMarkup(
    text,
    cues.filter(
      (cue): cue is Extract<DialogueLineCue, { kind: 'active-text' }> => cue.kind === 'active-text',
    ),
  );
}

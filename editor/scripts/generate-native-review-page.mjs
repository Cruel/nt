import { readFileSync, writeFileSync } from 'node:fs';
import { deflateSync } from 'node:zlib';

if (process.argv.length !== 4) {
  throw new Error('Expected <input.html> <output.hpp> arguments.');
}
const contents = readFileSync(process.argv[2]);
const packed = deflateSync(contents, { level: 9 });
const rows = [];
for (let offset = 0; offset < packed.length; offset += 16) {
  rows.push(
    '    ' +
      [...packed.subarray(offset, offset + 16)]
        .map((value) => '0x' + value.toString(16).padStart(2, '0'))
        .join(', ') +
      ',',
  );
}
const result = [
  '// Generated from tools/editor_tool/native_cli_review_page.html. Do not edit.',
  '#pragma once',
  '#include <array>',
  '#include <cstddef>',
  `inline constexpr std::size_t native_review_page_uncompressed_size = ${contents.length};`,
  `inline constexpr std::array<unsigned char, ${packed.length}> native_review_page_deflated = {`,
  ...rows,
  '};',
  '',
].join('\n');
writeFileSync(process.argv[3], result);

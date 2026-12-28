import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { mkdtemp, mkdir, readFile, rm, stat, writeFile } from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { test } from 'node:test';

const patch = fileURLToPath(new URL('../../cmake/patch-bgfx-emscripten.cmake', import.meta.url));

async function writeFixtureTree(root) {
  const files = {
    'bimg/src/image_decode.cpp': '#include <miniz/miniz.c>\n#include <tinyexr/tinyexr.h>\n',
    'bimg/3rdparty/tinyexr/tinyexr.h': '#include <miniz/miniz.h>\n',
    'cmake/bimg/CMakeLists.txt': [
      'include(3rdparty/etc2.cmake)',
      'include(3rdparty/nvtt.cmake)',
      'include(bimg_encode.cmake)',
      '',
    ].join('\n'),
    'bgfx/src/glcontext_html5.cpp': [
      'extern "C" void* emscripten_webgl2_get_proc_address(const char *name_);',
      '',
      'namespace bgfx',
      '{',
      '#\tinclude "glimports.h"',
      '',
      '#\tundef GL_EXTENSION',
      '}',
      '',
    ].join('\n'),
    'bgfx/src/renderer_gl.cpp': [
      '\t\t\tcase TextureFormat::RGB8:',
      '\t\t\tcase TextureFormat::RGBA8:',
      '\t\t\t\treturn !_srgb;',
      '',
      '\t\t\t// EXT_color_buffer_float renderbuffer formats',
      '\t\t\tcase TextureFormat::R16F:',
      '\t\t\tcase TextureFormat::RG16F:',
      '\t\t\tcase TextureFormat::R32F:',
      '\t\t\tcase TextureFormat::RG32F:',
      '\t\t\tcase TextureFormat::RG11B10F:',
      '\t\t\t\tif (_writeOnly)',
      '\t\t\t\t{',
      '\t\t\t\t\treturn emscripten_webgl_enable_extension(ctx, "EXT_color_buffer_float");',
      '\t\t\t\t}',
      '',
      '\t\t\t\treturn !_srgb;',
      '',
      '\t\t\tcase TextureFormat::RGBA16F:',
      '\t\t\t\tif (_writeOnly && emscripten_webgl_enable_extension(ctx, "EXT_color_buffer_half_float") )',
      '\t\t\t\t{',
      '\t\t\t\t\treturn true;',
      '\t\t\t\t}',
      '\t\t\t\t[[fallthrough]];',
      '',
      '\t\t\tcase TextureFormat::RGBA32F:',
      '\t\t\t\tif (_writeOnly)',
      '\t\t\t\t{',
      '\t\t\t\t\treturn emscripten_webgl_enable_extension(ctx, "EXT_color_buffer_float") || emscripten_webgl_enable_extension(ctx, "WEBGL_color_buffer_float");',
      '\t\t\t\t}',
      '',
      '\t\t\t\treturn !_srgb;',
      '',
      '\t\t\tcase TextureFormat::D24:',
      '',
      '\tstatic void frameBufferValidate()',
      '\t{',
      '\t\tGLenum complete = glCheckFramebufferStatus(GL_FRAMEBUFFER);',
      '\t}',
      '',
    ].join('\n'),
  };

  for (const [relative, content] of Object.entries(files)) {
    const full = path.join(root, relative);
    await mkdir(path.dirname(full), { recursive: true });
    await writeFile(full, content);
  }
}

test('pinned Emscripten bgfx patch enforces float framebuffer extension checks, skips release framebuffer validation, stays idempotent, and rejects drift', async () => {
  const root = await mkdtemp(path.join(os.tmpdir(), 'nt-bgfx-emscripten-'));
  try {
    await writeFixtureTree(root);
    const rendererGl = path.join(root, 'bgfx/src/renderer_gl.cpp');
    const run = () => spawnSync('cmake', ['-P', patch], { cwd: root, encoding: 'utf8' });

    const first = run();
    assert.equal(first.status, 0, first.stderr);
    const once = await readFile(rendererGl, 'utf8');
    assert.doesNotMatch(once, /if \(_writeOnly/);
    assert.match(
      once,
      /case TextureFormat::RG11B10F:\n\t\t\t\treturn !_srgb\n\t\t\t\t\t&& emscripten_webgl_enable_extension\(ctx, "EXT_color_buffer_float"\);/
    );
    assert.match(
      once,
      /case TextureFormat::RGBA16F:\n\t\t\t\treturn !_srgb\n\t\t\t\t\t&& \(emscripten_webgl_enable_extension\(ctx, "EXT_color_buffer_float"\)\n\t\t\t\t\t \|\| emscripten_webgl_enable_extension\(ctx, "EXT_color_buffer_half_float"\) \);/
    );
    assert.match(
      once,
      /case TextureFormat::RGBA32F:\n\t\t\t\treturn !_srgb\n\t\t\t\t\t&& \(emscripten_webgl_enable_extension\(ctx, "EXT_color_buffer_float"\)\n\t\t\t\t\t \|\| emscripten_webgl_enable_extension\(ctx, "WEBGL_color_buffer_float"\) \);/
    );
    assert.match(
      once,
      /static void frameBufferValidate\(\)\n\t\{\n#if BX_PLATFORM_EMSCRIPTEN && !BX_CONFIG_DEBUG\n\t\treturn;\n#endif\n\t\tGLenum complete/
    );

    const mtimeBeforeSecond = (await stat(rendererGl)).mtimeMs;
    const second = run();
    assert.equal(second.status, 0, second.stderr);
    assert.equal(await readFile(rendererGl, 'utf8'), once);
    assert.equal((await stat(rendererGl)).mtimeMs, mtimeBeforeSecond);

    await writeFile(rendererGl, once.replace(/\tstatic void frameBufferValidate[^]*/, ''));
    const validationDrift = run();
    assert.notEqual(validationDrift.status, 0);
    assert.match(
      validationDrift.stderr,
      /Unable to patch bgfx release framebuffer validation for Emscripten/
    );

    await writeFile(rendererGl, 'case TextureFormat::RGBA16F: return true;\n');
    const drift = run();
    assert.notEqual(drift.status, 0);
    assert.match(drift.stderr, /Unable to patch bgfx WebGL 2 float framebuffer capability checks/);
  } finally {
    await rm(root, { recursive: true, force: true });
  }
});

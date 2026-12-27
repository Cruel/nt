# Patch bgfx.cmake for Emscripten compatibility.

include("${CMAKE_CURRENT_LIST_DIR}/patch-bgfx-miniz.cmake")

# bimg's encoder-only third parties are not needed by the runtime Web build and some of them are
# not Emscripten-clean. Keep bimg_decode available, including WebP, while excluding encode tooling.
set(patch_file "cmake/bimg/CMakeLists.txt")
file(READ "${patch_file}" content)
set(original_content "${content}")

set(encoder_third_parties_before
    "include(3rdparty/etc2.cmake)\ninclude(3rdparty/nvtt.cmake)")
set(encoder_third_parties_after
    "if(NOT EMSCRIPTEN)\ninclude(3rdparty/etc2.cmake)\ninclude(3rdparty/nvtt.cmake)\nendif()")
string(FIND "${content}" "${encoder_third_parties_before}" encoder_third_parties_index)
if(NOT encoder_third_parties_index EQUAL -1)
    string(REPLACE "${encoder_third_parties_before}" "${encoder_third_parties_after}" content
                   "${content}")
else()
    string(FIND "${content}" "${encoder_third_parties_after}" patched_encoder_third_parties_index)
    if(patched_encoder_third_parties_index EQUAL -1)
        message(FATAL_ERROR "Unable to patch bgfx bimg encoder third parties for Emscripten")
    endif()
endif()

set(bimg_encode_before "include(bimg_encode.cmake)")
set(bimg_encode_after "if(NOT EMSCRIPTEN)\ninclude(bimg_encode.cmake)\nendif()")
string(FIND "${content}" "${bimg_encode_before}" bimg_encode_index)
if(NOT bimg_encode_index EQUAL -1)
    string(REPLACE "${bimg_encode_before}" "${bimg_encode_after}" content "${content}")
else()
    string(FIND "${content}" "${bimg_encode_after}" patched_bimg_encode_index)
    if(patched_bimg_encode_index EQUAL -1)
        message(FATAL_ERROR "Unable to disable bimg_encode for Emscripten")
    endif()
endif()

if(NOT content STREQUAL original_content)
    file(WRITE "${patch_file}" "${content}")
endif()

# Emscripten pthread builds do not return function pointers for these WebGL 2 core entry points
# through emscripten_webgl2_get_proc_address(), although the statically linked wrappers exist.
# Supply those wrappers after bgfx's normal import pass when necessary.
set(html5_context_file "bgfx/src/glcontext_html5.cpp")
file(READ "${html5_context_file}" html5_context_content)
set(html5_context_original "${html5_context_content}")

set(webgl2_static_declarations_before
    "extern \"C\" void* emscripten_webgl2_get_proc_address(const char *name_);\n\nnamespace bgfx")
set(webgl2_static_declarations_after
    "extern \"C\" void* emscripten_webgl2_get_proc_address(const char *name_);\nextern \"C\" void emscripten_glRenderbufferStorageMultisample(\n\tGLenum target, GLsizei samples, GLenum internalformat, GLsizei width, GLsizei height);\nextern \"C\" void emscripten_glBlitFramebuffer(\n\tGLint srcX0, GLint srcY0, GLint srcX1, GLint srcY1,\n\tGLint dstX0, GLint dstY0, GLint dstX1, GLint dstY1,\n\tGLbitfield mask, GLenum filter);\n\nnamespace bgfx")

string(FIND "${html5_context_content}" "${webgl2_static_declarations_before}"
       webgl2_static_declarations_index)
if(NOT webgl2_static_declarations_index EQUAL -1)
    string(REPLACE "${webgl2_static_declarations_before}" "${webgl2_static_declarations_after}"
                   html5_context_content "${html5_context_content}")
else()
    string(FIND "${html5_context_content}" "${webgl2_static_declarations_after}"
           patched_webgl2_static_declarations_index)
    if(patched_webgl2_static_declarations_index EQUAL -1)
        message(FATAL_ERROR "Unable to patch bgfx WebGL 2 static function declarations")
    endif()
endif()

set(webgl2_static_fallback_before
    "#\tinclude \"glimports.h\"\n\n#\tundef GL_EXTENSION")
set(webgl2_static_fallback_after
    "#\tinclude \"glimports.h\"\n\n\t\tif (s_attrs.majorVersion >= 2)\n\t\t{\n\t\t\tif (NULL == glRenderbufferStorageMultisample)\n\t\t\t{\n\t\t\t\tglRenderbufferStorageMultisample = &emscripten_glRenderbufferStorageMultisample;\n\t\t\t}\n\t\t\tif (NULL == glBlitFramebuffer)\n\t\t\t{\n\t\t\t\tglBlitFramebuffer = &emscripten_glBlitFramebuffer;\n\t\t\t}\n\t\t}\n\n#\tundef GL_EXTENSION")

# Normalize an already-patched checkout from the older bgfx API before checking the current form.
string(REPLACE "if (_webGLVersion >= 2)" "if (s_attrs.majorVersion >= 2)"
       html5_context_content "${html5_context_content}")
string(FIND "${html5_context_content}" "${webgl2_static_fallback_before}"
       webgl2_static_fallback_index)
if(NOT webgl2_static_fallback_index EQUAL -1)
    string(REPLACE "${webgl2_static_fallback_before}" "${webgl2_static_fallback_after}"
                   html5_context_content "${html5_context_content}")
else()
    string(FIND "${html5_context_content}" "${webgl2_static_fallback_after}"
           patched_webgl2_static_fallback_index)
    if(patched_webgl2_static_fallback_index EQUAL -1)
        message(FATAL_ERROR "Unable to patch bgfx WebGL 2 static function fallback")
    endif()
endif()

if(NOT html5_context_content STREQUAL html5_context_original)
    file(WRITE "${html5_context_file}" "${html5_context_content}")
endif()

# WebGL 2 forbids rendering to floating-point textures and renderbuffers alike unless
# EXT_color_buffer_float (or EXT_color_buffer_half_float for RGBA16F) is enabled.
# Upstream bgfx's isFramebufferFormatValidPerSpec only checks those extensions when
# _writeOnly is true, causing texture-backed framebuffer queries to unconditionally
# report BGFX_CAPS_FORMAT_TEXTURE_FRAMEBUFFER on unsupported WebGL 2 devices.
set(renderer_gl_file "bgfx/src/renderer_gl.cpp")
if(NOT EXISTS "${renderer_gl_file}")
    message(FATAL_ERROR "bgfx GL renderer source not found: ${renderer_gl_file}")
endif()
file(READ "${renderer_gl_file}" renderer_gl_content)

set(webgl_float_fb_before
    "\t\t\t// EXT_color_buffer_float renderbuffer formats\n\t\t\tcase TextureFormat::R16F:\n\t\t\tcase TextureFormat::RG16F:\n\t\t\tcase TextureFormat::R32F:\n\t\t\tcase TextureFormat::RG32F:\n\t\t\tcase TextureFormat::RG11B10F:\n\t\t\t\tif (_writeOnly)\n\t\t\t\t{\n\t\t\t\t\treturn emscripten_webgl_enable_extension(ctx, \"EXT_color_buffer_float\");\n\t\t\t\t}\n\n\t\t\t\treturn !_srgb;\n\n\t\t\tcase TextureFormat::RGBA16F:\n\t\t\t\tif (_writeOnly && emscripten_webgl_enable_extension(ctx, \"EXT_color_buffer_half_float\") )\n\t\t\t\t{\n\t\t\t\t\treturn true;\n\t\t\t\t}\n\t\t\t\t[[fallthrough]];\n\n\t\t\tcase TextureFormat::RGBA32F:\n\t\t\t\tif (_writeOnly)\n\t\t\t\t{\n\t\t\t\t\treturn emscripten_webgl_enable_extension(ctx, \"EXT_color_buffer_float\") || emscripten_webgl_enable_extension(ctx, \"WEBGL_color_buffer_float\");\n\t\t\t\t}\n\n\t\t\t\treturn !_srgb;")
set(webgl_float_fb_after
    "\t\t\t// EXT_color_buffer_float / EXT_color_buffer_half_float framebuffer formats\n\t\t\tcase TextureFormat::R16F:\n\t\t\tcase TextureFormat::RG16F:\n\t\t\tcase TextureFormat::R32F:\n\t\t\tcase TextureFormat::RG32F:\n\t\t\tcase TextureFormat::RG11B10F:\n\t\t\t\treturn !_srgb\n\t\t\t\t\t&& emscripten_webgl_enable_extension(ctx, \"EXT_color_buffer_float\");\n\n\t\t\tcase TextureFormat::RGBA16F:\n\t\t\t\treturn !_srgb\n\t\t\t\t\t&& (emscripten_webgl_enable_extension(ctx, \"EXT_color_buffer_float\")\n\t\t\t\t\t || emscripten_webgl_enable_extension(ctx, \"EXT_color_buffer_half_float\") );\n\n\t\t\tcase TextureFormat::RGBA32F:\n\t\t\t\treturn !_srgb\n\t\t\t\t\t&& (emscripten_webgl_enable_extension(ctx, \"EXT_color_buffer_float\")\n\t\t\t\t\t || emscripten_webgl_enable_extension(ctx, \"WEBGL_color_buffer_float\") );")

string(FIND "${renderer_gl_content}" "${webgl_float_fb_before}" webgl_float_fb_index)
if(NOT webgl_float_fb_index EQUAL -1)
    string(REPLACE "${webgl_float_fb_before}" "${webgl_float_fb_after}"
                   renderer_gl_content "${renderer_gl_content}")
    file(WRITE "${renderer_gl_file}" "${renderer_gl_content}")
else()
    string(FIND "${renderer_gl_content}" "${webgl_float_fb_after}" patched_webgl_float_fb_index)
    if(patched_webgl_float_fb_index EQUAL -1)
        message(FATAL_ERROR "Unable to patch bgfx WebGL 2 float framebuffer capability checks")
    endif()
endif()

# bgfx validates the framebuffer on every framebuffer switch. In release builds the assertion that
# reads the result is compiled out, but the query remains. In a browser it is a blocking round trip
# to the GPU process that costs several milliseconds per frame. Debug
# builds keep the check, and isFrameBufferValid still rejects unsupported attachments up front.
file(READ "${renderer_gl_file}" renderer_gl_content)
set(framebuffer_validate_before
    "\tstatic void frameBufferValidate()\n\t{\n\t\tGLenum complete")
set(framebuffer_validate_after
    "\tstatic void frameBufferValidate()\n\t{\n#if BX_PLATFORM_EMSCRIPTEN && !BX_CONFIG_DEBUG\n\t\treturn;\n#endif\n\t\tGLenum complete")
string(FIND "${renderer_gl_content}" "${framebuffer_validate_after}" patched_validate_index)
if(patched_validate_index EQUAL -1)
    string(FIND "${renderer_gl_content}" "${framebuffer_validate_before}" validate_index)
    if(validate_index EQUAL -1)
        message(FATAL_ERROR "Unable to patch bgfx release framebuffer validation for Emscripten")
    endif()
    string(REPLACE "${framebuffer_validate_before}" "${framebuffer_validate_after}"
                   renderer_gl_content "${renderer_gl_content}")
    file(WRITE "${renderer_gl_file}" "${renderer_gl_content}")
endif()

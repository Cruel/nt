// Disposable feasibility probe: no Engine, SDL, shaders or project loading.
#include <bgfx/bgfx.h>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#elif defined(__APPLE__)
#include <objc/message.h>
#include <objc/runtime.h>
#endif

namespace {
bool device_identity(bool require_software)
{
#if defined(_WIN32)
    auto gl = GetModuleHandleW(L"opengl32.dll");
    if (!gl)
        return false;
    char library[4096]{};
    GetModuleFileNameA(gl, library, sizeof(library));
    using GetString = const unsigned char* (WINAPI*)(unsigned);
    auto get_string = reinterpret_cast<GetString>(GetProcAddress(gl, "glGetString"));
    if (!get_string)
        return false;
    auto vendor = reinterpret_cast<const char*>(get_string(0x1f00));
    auto device = reinterpret_cast<const char*>(get_string(0x1f01));
    auto version = reinterpret_cast<const char*>(get_string(0x1f02));
    std::printf("GL library: %s\nGL vendor: %s\nGL renderer: %s\nGL version: %s\n",
                library, vendor ? vendor : "(null)", device ? device : "(null)",
                version ? version : "(null)");
    return vendor && device && version &&
           (!require_software || std::strstr(device, "llvmpipe"));
#elif defined(__APPLE__)
    (void)require_software;
    auto device = reinterpret_cast<id>(bgfx::getInternalData()->context);
    if (!device)
        return false;
    auto name = reinterpret_cast<id (*)(id, SEL)>(objc_msgSend)(
        device, sel_registerName("name"));
    auto utf8 = reinterpret_cast<const char* (*)(id, SEL)>(objc_msgSend)(
        name, sel_registerName("UTF8String"));
    std::printf("Metal device: %s\n", utf8 ? utf8 : "(null)");
    return utf8 && *utf8;
#else
    (void)require_software;
    return true;
#endif
}

bool pixels()
{
    constexpr uint16_t width = 32, height = 16;
    const auto texture = bgfx::createTexture2D(width, height, false, 1,
                                               bgfx::TextureFormat::RGBA8, BGFX_TEXTURE_RT);
    const auto readback = bgfx::createTexture2D(
        width, height, false, 1, bgfx::TextureFormat::RGBA8,
        BGFX_TEXTURE_BLIT_DST | BGFX_TEXTURE_READ_BACK);
    if (!bgfx::isValid(texture) || !bgfx::isValid(readback))
        return false;
    const auto fb = bgfx::createFrameBuffer(1, &texture);
    if (!bgfx::isValid(fb))
        return false;
    bgfx::TextureRegion src, dst;
    src.init(texture, 0, 0, width, height);
    dst.init(readback, 0, 0, width, height);
    std::array<uint8_t, width * height * 4> output{};
    bool ok = true;
    // Two actual GPU clears and readbacks; the second must not be stale.
    for (const uint32_t color : {0xe02040ffu, 0x2864b4ffu}) {
        output.fill(0);
        bgfx::setViewFrameBuffer(0, fb);
        bgfx::setViewRect(0, 0, 0, width, height);
        bgfx::setViewClear(0, BGFX_CLEAR_COLOR, color);
        bgfx::touch(0);
        bgfx::blit(1, dst, src);
        const uint32_t ready = bgfx::read(dst, output.data());
        bool complete = false;
        if (ready != UINT32_MAX) {
            for (int i = 0; i < 120; ++i) {
                if (bgfx::frame() >= ready) {
                    complete = true;
                    break;
                }
            }
        }
        const std::array<uint8_t, 4> expected{
            uint8_t(color >> 24), uint8_t(color >> 16), uint8_t(color >> 8), uint8_t(color)};
        bool match = complete;
        for (size_t i = 0; i < output.size(); ++i)
            match &= output[i] == expected[i % 4];
        std::printf("readback expected=%08x actual=%02x%02x%02x%02x ready=%u match=%d\n",
                    color, output[0], output[1], output[2], output[3], ready, int(match));
        if (!match) {
            ok = false;
            break;
        }
    }
    bgfx::setViewFrameBuffer(0, BGFX_INVALID_HANDLE);
    bgfx::destroy(fb);
    bgfx::destroy(readback);
    bgfx::destroy(texture);
    bgfx::frame();
    return ok;
}
} // namespace

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const bool software = argc == 2 && std::strcmp(argv[1], "--require-llvmpipe") == 0;
    bgfx::Init init;
#if defined(__APPLE__)
    init.type = bgfx::RendererType::Metal;
#else
    init.type = bgfx::RendererType::OpenGL;
#endif
    init.swapChain.nwh = nullptr;
    init.swapChain.ndt = nullptr;
    init.swapChain.width = 0;
    init.swapChain.height = 0;
    init.reset = 0;
    std::printf("init requested=%s window=null size=0x0\n", bgfx::getRendererName(init.type));
    if (!bgfx::init(init)) {
        std::puts("FAIL: bgfx init");
        return 1;
    }
    const auto actual = bgfx::getRendererType();
    std::printf("actual=%s vendor=%04x device=%04x\n", bgfx::getRendererName(actual),
                bgfx::getCaps()->vendorId, bgfx::getCaps()->deviceId);
    const bool ok = actual == init.type && device_identity(software) && pixels();
    bgfx::shutdown();
    std::puts(ok ? "PASS: offscreen pixel readback and shutdown" : "FAIL: identity or pixels");
    return ok ? 0 : 1;
}

// rend-rewrite M6.14: the device side of RendDX9/RendDX9Draw.cpp for the Vulkan renderer. The
// frame is begun, cleared and presented on the screen (Screen/Screen.h) instead of a D3D9 device;
// the statistics and the screenshot request are RendDX9DrawShared.inc, as in the D3D9 build.
//
// What differs from the D3D9 side: a present never meets a lost or busy device, so its retry loop
// and the asynchronous-present flag have nothing to do; the frame clear is the screen's (the back
// buffer and its depth target, which is the D3D9 automatic depth surface the 2D halves bind); and
// the screenshot reads the swapchain image back through the graphics layer and writes a PNG only.
// Design: docs/rend-rewrite/progress/m6/14-device.md.

#include "../../BF2/RendDX9/RendDX9DrawShared.inc"

#include "../D3D9Off/Bridge.h"
#include "../Screen/Screen.h"

#include <png.h>

#include <vector>

// The input script's phase (Platform/InputScript.h), in the client binary only.
extern "C" __attribute__((weak)) bool openbf2InputScriptPhase(char* label, unsigned long size);

namespace dice {
namespace hfe {
namespace dx9rend {

namespace {

bool readScreen(std::vector<unsigned char>& rgb, unsigned& width, unsigned& height)
{
    uint32_t w = 0, h = 0;
    if (!::rendvk::screen::readBack(rgb, w, h))
        return false;
    width = w;
    height = h;
    return true;
}

// Writes the frame as an 8-bit RGB PNG at `path`; false if it cannot be read or written.
bool writeScreenPng(const std::string& path)
{
    std::vector<unsigned char> rgb;
    unsigned width = 0, height = 0;
    if (!readScreen(rgb, width, height))
        return false;
    FILE* file = std::fopen(path.c_str(), "wb");
    if (!file)
        return false;
    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    png_infop info = png ? png_create_info_struct(png) : nullptr;
    bool ok = png && info;
    if (ok && setjmp(png_jmpbuf(png)) == 0)
    {
        png_init_io(png, file);
        png_set_IHDR(png, info, width, height, 8, PNG_COLOR_TYPE_RGB, PNG_INTERLACE_NONE,
                     PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
        png_write_info(png, info);
        for (unsigned y = 0; y < height; ++y)
            png_write_row(png, rgb.data() + std::size_t(y) * width * 3);
        png_write_end(png, nullptr);
    }
    else
    {
        ok = false;
    }
    png_destroy_write_struct(png ? &png : nullptr, info ? &info : nullptr);
    return std::fclose(file) == 0 && ok;
}

// renderer.dumpScreen's capture: the swapchain image as <screenDumpPath>/<requested name>.png, or
// the next free screenNNN.png, under the home directory. Retail also writes a .jpg through D3DX;
// this build writes the PNG only.
void rendererCaptureScreen(RendDX9Base* b)
{
    std::string pngName;
    if (b->screenDumpName.size() != 0)
        pngName = b->screenDumpPath + "/" + b->screenDumpName;
    else
        pngName = screenDumpNextName(b->screenDumpPath);
    pngName += ".png";
    // The file manager's open creates the directory, as in the D3D9 capture.
    if (::renddx9abi::HostStream* const stream = ::dice::hfe::fileManager->open(
            pngName, static_cast<::renddx9abi::HostFileMode>(3),
            static_cast<::renddx9abi::HostFileAccess>(2), 0))
        stream->release();
    static const std::string home("@HOME@");
    if (pngName.find(home.c_str(), 0, home.size()) == 0)
        pngName.erase(0, home.size());
    std::string path = ::dice::hfe::fileManager->getHomeSubstitution() + pngName;
    for (char& c : path)
        if (c == '\\')
            c = '/';
    const bool written = writeScreenPng(path);
    ::renddx9abi::logf("renderer.dumpScreen: %s %s", path.c_str(), written ? "written" : "failed");
}

} // anonymous namespace

// Presents the frame. Mode 3 only marks it presented, as in the D3D9 build; every other mode ends
// the stand-in's part of the frame (bridge::endFrame), takes a pending input-script capture and
// presents the screen, labelled with the input script's phase for frame timing.
bool rendererPresent(unsigned int mode)
{
    RendDX9Base* b = base();
    if (b->framePresented)
        return false;
    if (mode == 3)
    {
        b->framePresented = 1;
        return true;
    }

    ::rendvk::bridge::endFrame();
#if defined(BF2_LINUX_CLIENT)
    bf2LinuxCaptureFrame(&readScreen);
#endif
    char phase[128];
    const bool labelled = openbf2InputScriptPhase && openbf2InputScriptPhase(phase, sizeof(phase));
    if (!::rendvk::screen::present(labelled ? phase : nullptr))
    {
        static bool logged = false;
        if (!logged)
            ::renddx9abi::logf("rendererPresent: the screen could not present (device error, logged above)");
        logged = true;
    }
    b->framePresented = 1;
    return true;
}

// Begins a frame as the D3D9 build does: presents a frame left unpresented, rolls the statistics,
// starts the screen's frame and, with doClear, clears the back buffer and its depth and stencil.
bool rendererBeginScene(const unsigned int* clearRgb, bool doClear)
{
    RendDX9Base* b = base();
    if (!b->framePresented)
    {
        if (!static_cast<IRenderer*>(g_rendererBase)->present(2))
            return false;
        b->framePresented = 1;
    }

    statsBeginFrame();

    if (!::rendvk::screen::begin())
    {
        ::renddx9abi::Debug(DebugTypeError, kDrawFile, 86, "") << "Failed to begin scene";
        return false;
    }
    ++b->frameOrdinal;

    if (doClear)
    {
        unsigned int red, green, blue;
        if (clearRgb)
        {
            red = clearRgb[0] & 0xFF;
            green = clearRgb[1] & 0xFF;
            blue = clearRgb[2] & 0xFF;
        }
        else
        {
            red = *statsByte(b, 912);
            green = *statsByte(b, 916);
            blue = *reinterpret_cast<unsigned int*>(statsByte(b, 920)) & 0xFF;
        }
        ::rendvk::bridge::endPass();
        ::rendvk::screen::clear(true, ::rendvk::gfx::Colour{red / 255.0f, green / 255.0f, blue / 255.0f, 0.0f}, true, true);
    }

    b->inScene = 1;
    return true;
}

// Ends the scene as the D3D9 build does: the debug text writers draw, the open pass ends, and a
// requested screenshot is taken.
bool rendererEndScene()
{
    RendDX9Base* b = base();
    if (!b->inScene)
        return false;

    if (geom::g_DebugTextWriterManager)
        geom::debugTextWriterManagerDraw(geom::g_DebugTextWriterManager);

    ::rendvk::bridge::endPass();

    const bool capture = b->screenDumpRequest != 0;
    b->framePresented = 0;
    b->inScene = 0;
    if (capture)
    {
        rendererCaptureScreen(b);
        b->screenDumpRequest = 0;
    }
    return true;
}

} // namespace dx9rend
} // namespace hfe
} // namespace dice

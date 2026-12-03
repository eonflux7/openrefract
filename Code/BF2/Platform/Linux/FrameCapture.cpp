// [TEMP] [CHOSEN, not recovered] Native client capture instrumentation, issue #36.
#if defined(__linux__) && defined(BF2_LINUX_CLIENT) && defined(BF2_IMAGE_RENDDX9)
#include "FrameCapture.h"
#include "../Gfx/D3DX9Subset.h"
#include "../InputScript.h"
#include "../macOS/HitchTrace.h"
#include <png.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

// Writes an 8-bit RGB PNG in one pass, with fast compression (zlib level 1, the Sub filter).
// D3DXSaveSurfaceToFileA's PNG path encodes twice at the default level, about a second for a
// 1920x1080 frame, all of it inside the captured frame. `fillRow(y, row)` writes row y's
// width * 3 bytes (red, green, blue).
template <class FillRow>
bool writePng(const char* path, unsigned width, unsigned height, FillRow fillRow)
{
    FILE* file = std::fopen(path, "wb");
    if (!file) return false;
    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    png_infop info = png ? png_create_info_struct(png) : nullptr;
    std::vector<png_byte> row(static_cast<std::size_t>(width) * 3);
    bool ok = png && info;
    if (ok && setjmp(png_jmpbuf(png)) == 0) {
        png_init_io(png, file);
        png_set_IHDR(png, info, width, height, 8, PNG_COLOR_TYPE_RGB, PNG_INTERLACE_NONE,
                     PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
        png_set_compression_level(png, 1);
        png_set_filter(png, PNG_FILTER_TYPE_BASE, PNG_FILTER_SUB);
        png_write_info(png, info);
        for (unsigned y = 0; y < height; ++y) {
            fillRow(y, row.data());
            png_write_row(png, row.data());
        }
        png_write_end(png, nullptr);
    } else {
        ok = false;
    }
    png_destroy_write_struct(png ? &png : nullptr, info ? &info : nullptr);
    return std::fclose(file) == 0 && ok;
}

} // namespace

namespace {

// Takes a pending input-script capture, if BF2_CAPTURE_DIR is set and one is requested, and saves
// what `save(path)` writes there; `save` returns 0 on success or an error code for the record.
template <class Save>
void capturePending(Save save)
{
    const char* directory = std::getenv("BF2_CAPTURE_DIR");
    if (!directory || directory[0] != '/') return;
    static unsigned long long present = 0;
    ++present;
    char requested[256] = {};
    if (!openbf2InputScriptTakeCapture(requested, sizeof(requested))) return;
    std::string label;
    for (const unsigned char c : std::string(requested))
        label += (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                 (c >= '0' && c <= '9') || c == '-' || c == '_' ? static_cast<char>(c) : '_';
    if (label.empty()) label = "capture";
    char prefix[64];
    std::snprintf(prefix, sizeof(prefix), "present-%08llu-", present);
    const std::string filename = prefix + label + ".png";
    const std::string path = std::string(directory) + "/" + filename;
    const auto start = std::chrono::steady_clock::now();
    const int result = save(path);
    const double milliseconds = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - start).count();
    char note[512];
    std::snprintf(note, sizeof(note), "linux-capture present=%llu label=%s success=%d ms=%.3f hr=%d",
                  present, label.c_str(), result == 0 ? 1 : 0, milliseconds, result);
    bf2hitch::note(note);
    std::fprintf(stderr, "[CAPTURE] %s: %s\n", note, path.c_str());
    std::fflush(stderr);
    const std::string records = std::string(directory) + "/captures.jsonl";
    if (FILE* file = std::fopen(records.c_str(), "a")) {
        std::fprintf(file, "{\"present\":%llu,\"file\":\"%s\",\"success\":%s,\"duration_ms\":%.3f,\"hresult\":%d}\n",
                     present, filename.c_str(), result == 0 ? "true" : "false", milliseconds, result);
        std::fclose(file);
    } else {
        std::fprintf(stderr, "[CAPTURE] failed to append capture record: %s\n", records.c_str());
        std::fflush(stderr);
    }
}

} // namespace

// rend-rewrite M6.18: the Vulkan renderer captures with bf2LinuxCaptureFrame (no D3D9 swap chain).
#if !defined(BF2_REND_VK)
void bf2LinuxCaptureBeforePresent(IDirect3DSwapChain9* chain)
{
    capturePending([chain](const std::string& path) -> int {
        IDirect3DSurface9* surface = nullptr;
        IDirect3DSurface9* opaque = nullptr;
        IDirect3DDevice9* device = nullptr;
        D3DSURFACE_DESC description = {};
        HRESULT result = chain->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &surface);
        if (SUCCEEDED(result))
            result = surface->GetDesc(&description);
        if (SUCCEEDED(result))
            result = surface->GetDevice(&device);
        // [CHOSEN, not recovered] Issue #36: the displayed window is opaque, while
        // its backbuffer alpha may hold render-pass data. Preserve resolved RGB in
        // display captures without changing general D3DX image-export semantics.
        if (SUCCEEDED(result))
            result = device->CreateOffscreenPlainSurface(description.Width, description.Height,
                D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &opaque, nullptr);
        if (SUCCEEDED(result))
            result = D3DXLoadSurfaceFromSurface(opaque, nullptr, nullptr, surface, nullptr, nullptr,
                                              D3DX_FILTER_NONE, 0);
        if (SUCCEEDED(result)) {
            D3DLOCKED_RECT locked = {};
            result = opaque->LockRect(&locked, nullptr, D3DLOCK_READONLY);
            if (SUCCEEDED(result)) {
                const unsigned char* bits = static_cast<const unsigned char*>(locked.pBits);
                const unsigned width = description.Width;
                if (!writePng(path.c_str(), width, description.Height,
                              [bits, &locked, width](unsigned y, unsigned char* row) {
                                  const unsigned char* bgrx = bits + static_cast<std::size_t>(y) * locked.Pitch;
                                  for (unsigned x = 0; x < width; ++x) {
                                      row[x * 3 + 0] = bgrx[x * 4 + 2];
                                      row[x * 3 + 1] = bgrx[x * 4 + 1];
                                      row[x * 3 + 2] = bgrx[x * 4 + 0];
                                  }
                              }))
                    result = E_FAIL;
                opaque->UnlockRect();
            }
        }
        if (opaque) opaque->Release();
        if (device) device->Release();
        if (surface) surface->Release();
        return SUCCEEDED(result) ? 0 : static_cast<int>(result);
    });
}
#endif

void bf2LinuxCaptureFrame(bool (*readRgb)(std::vector<unsigned char>& rgb, unsigned& width, unsigned& height))
{
    capturePending([readRgb](const std::string& path) -> int {
        std::vector<unsigned char> rgb;
        unsigned width = 0, height = 0;
        if (!readRgb(rgb, width, height))
            return -1;
        const unsigned char* pixels = rgb.data();
        return writePng(path.c_str(), width, height, [pixels, width](unsigned y, unsigned char* row) {
                   std::memcpy(row, pixels + static_cast<std::size_t>(y) * width * 3, std::size_t(width) * 3);
               }) ? 0 : -2;
    });
}
#endif

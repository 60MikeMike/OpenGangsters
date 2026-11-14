// Minimal dependency-free PNG writer (8-bit RGBA, uncompressed DEFLATE blocks).
// Used for headless render verification and offline asset cooks.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace goc::util {

// rgba: row-major w*h, 4 bytes/pixel. Returns false on IO failure.
bool write_png_rgba(const std::string& path, int w, int h,
                    const std::vector<std::uint8_t>& rgba);
// Pointer form (UX8-02): the app presents its Framebuffer pixels directly
// (no per-frame byte repack), so frame captures hand over the same raw
// pixel span. `rgba` must hold w*h*4 bytes.
bool write_png_rgba(const std::string& path, int w, int h,
                    const std::uint8_t* rgba);

}  // namespace goc::util

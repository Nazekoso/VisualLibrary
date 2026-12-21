#pragma once
// Image decoding: Windows Imaging Component first, libjxl for JPEG XL, Direct2D for SVG.
#include "../../Shared/WindowsIntegration/Files.h"

struct PicFrame { std::vector<uint8_t> px; int delayMs = 0; };

struct Picture {
    std::wstring path, format;
    UINT srcW = 0, srcH = 0;          // full size, EXIF orientation applied
    UINT w = 0, h = 0;                // size of the decoded frames (smaller than src for huge images)
    int orientation = 1;              // EXIF value found (already applied)
    bool svg = false, alpha = false, colorManaged = false;
    bool truncated = false;           // animation cut to the memory budget
    std::string svgText;
    std::vector<PicFrame> frames;
    int pages = 1, page = 0;          // multi-page TIFF / ICO sizes
    size_t Bytes() const { size_t n = svgText.size(); for (auto& f : frames) n += f.px.size(); return n; }
    bool Huge() const { return !svg && (w != srcW || h != srcH); }
};

enum class PicError { None, NotFound, NoCodec, NoHeif, NoWebp, NoRaw, Damaged, TooBig, Access };

// Decodes on the calling thread (COM initialized). `monitorIcc`: colour profile file of the display, or empty.
std::shared_ptr<Picture> LoadPicture(const std::wstring& path, int page, const std::wstring& monitorIcc, PicError& err);
// Part of a huge image at `scale` output pixels per source pixel. Slow; call from a worker.
Pixels LoadRegion(const Picture& p, const D2D1_RECT_U& src, double scale, const std::wstring& monitorIcc);

bool IsPictureExt(const std::wstring& ext);
const std::vector<std::wstring>& PictureExts();

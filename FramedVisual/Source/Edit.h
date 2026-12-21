#pragma once
// Photo editing: colour, geometry and saving. No interface here; everything runs on the calling thread (and helpers it waits for).
#include "Picture.h"

enum class Adj { Exposure, Brilliance, Highlights, Shadows, Contrast, Brightness, Black, Saturation, Vibrance, Warmth, Tint, Sharpness, Definition, Noise, Vignette, Count };
constexpr int kAdj = (int)Adj::Count;
inline bool OneSided(Adj a) { return a == Adj::Sharpness || a == Adj::Definition || a == Adj::Noise; }   // 0..1 instead of -1..1

enum class Look { None, Vivid, Warm, Cool, Golden, Cinema, Soft, Faded, Mono, Silver, Noir, Count };

struct Edits {
    float v[kAdj]{};
    Look look = Look::None; float amount = 1;
    int quarter = 0;                               // clockwise quarter turns, 0..3, applied after the mirror
    bool flip = false;
    float angle = 0, vertical = 0, horizontal = 0; // degrees -45..45; perspective -1..1
    RectF crop{ 0, 0, 1, 1 };                      // part kept of the straightened picture
    bool operator==(const Edits& o) const { return memcmp(v, o.v, sizeof(v)) == 0 && look == o.look && amount == o.amount && SameShape(o); }
    bool SameColour(const Edits& o) const { return memcmp(v, o.v, (kAdj - 1) * sizeof(float)) == 0 && look == o.look && amount == o.amount; }   // the vignette belongs to the shape
    bool SameShape(const Edits& o) const { return quarter == o.quarter && flip == o.flip && angle == o.angle && vertical == o.vertical && horizontal == o.horizontal && crop.x == o.crop.x && crop.y == o.crop.y && crop.w == o.crop.w && crop.h == o.crop.h; }
};

// ---- Colour ----

// Edited colours of a premultiplied BGRA picture, same size. Works the same on a reduced copy as on the original.
Pixels Develop(const Pixels& src, const Edits& e);
Pixels Reduce(const Pixels& src, UINT maxSide);    // averaged copy, or the same size if it is already smaller
void AutoLevels(const Pixels& src, Edits& e);      // sets the light and colour adjustments from the picture itself
// Opacity of the vignette at a distance from the centre (0..1 at the corners); black when positive, white when negative.
float VignetteAt(float amount, float dist);

// ---- Geometry ----

struct Mat3 {                                      // row vectors: [x y 1] * M
    double m[3][3]{ { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
    Mat3 operator*(const Mat3& b) const;
    Mat3 Inverse() const;
    void Map(double x, double y, double& X, double& Y) const;
};
// The straightened picture has the size of the turned one (W and H swap on odd turns) and is enlarged just enough to leave no empty corners.
void FrameSize(const Edits& e, double w, double h, double& W, double& H);
Mat3 SourceToFrame(const Edits& e, double w, double h, double* zoom = nullptr);
Pixels Reshape(const Pixels& src, const Edits& e);  // geometry, crop and vignette

// ---- Files ----

bool CanEdit(const Picture& p);
// Formats that keep their type when saved; everything else becomes JPEG, or PNG if it has transparency.
std::wstring SaveExt(const std::wstring& path, bool alpha);
// Writes `px` to `to`, with the date, camera and place of `from`. Goes through a temporary file, so a failure never leaves half a picture.
bool SavePicture(const Pixels& px, const std::wstring& to, const std::wstring& from, bool alpha);

// The first version of every picture saved over itself is kept, so it can always come back.
namespace Originals {
    bool Keep(const std::wstring& path);           // before replacing it; false if it could not be kept
    void Replaced(const std::wstring& path);       // after replacing it: remembers what the edited file looks like
    bool Has(const std::wstring& path);            // false as well when another program changed the file since
    bool Restore(const std::wstring& path);
}

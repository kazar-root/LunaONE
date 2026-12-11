// SPDX-License-Identifier: GPL-3.0-only
// LunaONE for KNULLI handhelds: the library's paints (ui/library_scene.hpp)
// drawn in software into an ARGB picture, which SDL then shows. Nothing here
// depends on the handheld's graphics driver.
#pragma once

#include "ui/library_scene.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

struct SDL_Renderer;
struct SDL_Texture;

namespace lunaone::knulli
{
// A decoded picture: 0xAARRGGBB pixels, row after row, alpha not premultiplied.
struct Bitmap
{
    int width = 0, height = 0;
    std::vector<std::uint32_t> pixels;
};

// PNG or JPEG bytes, or an empty bitmap.
Bitmap DecodeImage(const std::string& bytes);
Bitmap LoadImageFile(const std::string& path);
// The picture at another size: averaged when smaller, repeated when larger.
Bitmap Resize(const Bitmap& image, int width, int height);

class Canvas
{
  public:
    Canvas(int width, int height);

    int Width() const { return width_; }
    int Height() const { return height_; }
    const std::uint32_t* Pixels() const { return pixels_.data(); }
    void Clear(std::uint32_t argb);

    void FillRoundRect(lunanx::ui::Box box, float radius, std::uint32_t argb, float opacity = 1);
    // The edge inside the box, `width` wide.
    void StrokeRoundRect(lunanx::ui::Box box, float radius, float width, std::uint32_t argb, float opacity = 1);
    // Round caps.
    void Line(float x1, float y1, float x2, float y2, float width, std::uint32_t argb, float opacity = 1);
    // Corners as x, y pairs; small shapes (icons), sampled 4 × 4 per pixel.
    void FillPolygon(const std::vector<float>& points, std::uint32_t argb, float opacity = 1);
    // The picture fills the box (or fits inside it), clipped to its rounded corners.
    void Image(const Bitmap& image, lunanx::ui::Box box, float radius, float opacity, bool fit);
    // Colour stops from the top to the bottom of the box, evenly spaced.
    void VerticalGradient(lunanx::ui::Box box, const std::vector<std::uint32_t>& stops);
    // The sign-in screen's violet backdrop with its two glows.
    void Backdrop(lunanx::ui::Box box);
    // An 8-bit coverage mask at (x, y), tinted.
    void Mask(int x, int y, int width, int height, const std::uint8_t* alpha, int stride, std::uint32_t argb,
              float opacity);

    // Drawing stays inside this rectangle.
    void SetClip(lunanx::ui::Box box);
    void ResetClip();

  private:
    void Blend(std::uint32_t& pixel, std::uint32_t argb, float coverage);

    int width_, height_;
    std::vector<std::uint32_t> pixels_;
    int clip_left_ = 0, clip_top_ = 0, clip_right_ = 0, clip_bottom_ = 0;
};

// The bundled DejaVu fonts, and a system font for the scripts they lack.
class Fonts
{
  public:
    explicit Fonts(const std::string& folder);
    ~Fonts();
    Fonts(const Fonts&) = delete;
    Fonts& operator=(const Fonts&) = delete;

    bool Ready() const;
    float Width(const std::string& text, float size, lunanx::ui::Font font);
    float LineHeight(float size, lunanx::ui::Font font);
    // Lines of at most `width`: broken between words, or inside a word too long.
    std::vector<std::string> Wrap(const std::string& text, float size, lunanx::ui::Font font, float width);
    // The line itself, or its start followed by "…" so that it fits.
    std::string Ellipsize(const std::string& text, float size, lunanx::ui::Font font, float width);
    // One line, its top at `top`.
    void Draw(Canvas& canvas, const std::string& line, float x, float top, float size, lunanx::ui::Font font,
              std::uint32_t argb, float opacity);

    // One glyph of a laid-out line, for the GPU renderer: its coverage bitmap
    // and where its top-left goes, in canvas pixels. `key` identifies the glyph
    // (size and face included) so a renderer can cache one texture per glyph.
    struct PlacedGlyph
    {
        std::uint64_t key = 0;
        const std::uint8_t* alpha = nullptr;
        int width = 0, height = 0, x = 0, y = 0;
    };
    std::vector<PlacedGlyph> LayOut(const std::string& line, float x, float top, float size,
                                    lunanx::ui::Font font);

  private:
    struct Face;
    struct Glyph
    {
        std::uint64_t key = 0;
        int width = 0, height = 0, left = 0, top = 0;
        float advance = 0;
        std::vector<std::uint8_t> alpha;
    };
    Face* FaceFor(char32_t character, lunanx::ui::Font font, int& glyph);
    const Glyph& GlyphOf(char32_t character, float size, lunanx::ui::Font font);
    float Scale(Face& face, float size) const;

    std::vector<std::unique_ptr<Face>> faces_;
    std::unordered_map<std::uint64_t, Glyph> glyphs_;
};

// Draws the scene's paints in order. `image` gives a decoded picture by its
// address, ideally at the size it is drawn, or none yet.
void Render(Canvas& canvas, Fonts& fonts, const std::vector<lunanx::ui::Paint>& paints,
            const std::function<const Bitmap*(const std::string& address, int width, int height)>& image);

// Draws the same paints on the GPU through SDL's renderer (OpenGL ES on the
// handhelds), instead of rasterising them into a Canvas. Returns false when the
// renderer cannot take it (no SDL_RenderGeometry), so the caller falls back to
// the software Render above.
bool RenderGpu(SDL_Renderer* renderer, Fonts& fonts, const std::vector<lunanx::ui::Paint>& paints,
               const std::function<const Bitmap*(const std::string& address, int width, int height)>& image,
               int width, int height);

// Whether a texture for this address is cached, so the host can consider the
// picture ready even after it has released the decoded one.
bool HasTexture(const std::string& address);
// The largest cached texture for the address (its size in *width, *height), or
// null. The caller draws it scaled when it no longer has the decoded picture.
SDL_Texture* AddressTexture(const std::string& address, int* width, int* height);

} // namespace lunaone::knulli

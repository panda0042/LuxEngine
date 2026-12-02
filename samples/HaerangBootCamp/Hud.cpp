#include "Hud.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>
#include <stb_truetype.h>
#include <stdexcept>

namespace BootCamp {
namespace le = LuxEngine;

struct Hud::FontInfo {
    stbtt_fontinfo info{};
};

namespace {
constexpr std::array<int, 4> Buckets{20, 36, 64, 112};
constexpr int Pad = 2;

uint32_t NextCodepoint(std::string_view text, size_t& i) {
    const auto c = static_cast<unsigned char>(text[i]);
    uint32_t cp = c;
    size_t n = 1;
    if (c >= 0xF0)
        cp = c & 0x07, n = 4;
    else if (c >= 0xE0)
        cp = c & 0x0F, n = 3;
    else if (c >= 0xC0)
        cp = c & 0x1F, n = 2;
    for (size_t k = 1; k < n && i + k < text.size(); ++k)
        cp = (cp << 6) | (static_cast<unsigned char>(text[i + k]) & 0x3F);
    i += n;
    return cp;
}
} // namespace

Hud::Hud(le::GpuDevice& device, const std::filesystem::path& font) : device_(device) {
    std::ifstream in(font, std::ios::binary);
    font_ = {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    if (font_.empty())
        throw std::runtime_error("HUD 글꼴을 읽지 못했습니다.");
    info_ = std::make_unique<FontInfo>();
    if (!stbtt_InitFont(&info_->info, font_.data(), stbtt_GetFontOffsetForIndex(font_.data(), 0)))
        throw std::runtime_error("HUD 글꼴 형식이 올바르지 않습니다.");
    for (const int size : Buckets) {
        auto page = std::make_unique<Page>();
        page->size = size;
        page->width = size <= 20 ? 512 : size <= 36 ? 1024 : size <= 64 ? 2048 : 4096;
        page->height = size <= 20 ? 512 : size <= 36 ? 1024 : 2048;
        page->pixels.assign(size_t(page->width) * page->height * 4, 0);
        for (size_t i = 0; i < page->pixels.size(); i += 4)
            page->pixels[i] = page->pixels[i + 1] = page->pixels[i + 2] = 255;
        // 판을 그릴 흰 칸(4x4)
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 4; ++x)
                page->pixels[(size_t(y) * page->width + x) * 4 + 3] = 255;
        page->white = {2.f / page->width, 2.f / page->height};
        page->penX = 4 + Pad;
        page->penY = Pad;
        page->scale = stbtt_ScaleForPixelHeight(&info_->info, float(size));
        int ascent = 0, descent = 0, gap = 0;
        stbtt_GetFontVMetrics(&info_->info, &ascent, &descent, &gap);
        page->ascent = float(ascent) * page->scale;
        pages_.push_back(std::move(page));
    }
    // 작은 세 크기는 쓰는 글자를 미리 다 굽는다(게임 중 아틀라스를 다시 올리지 않게)
    const auto chars = font.parent_path() / "HudChars.txt";
    std::ifstream list(chars, std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(list), std::istreambuf_iterator<char>()};
    for (size_t p = 0; p + 1 < pages_.size(); ++p)
        for (size_t i = 0; i < text.size();)
            GetGlyph(*pages_[p], NextCodepoint(text, i));
}

Hud::~Hud() = default;

void Hud::Begin(uint32_t width, uint32_t height) {
    width_ = std::max(1u, width);
    height_ = std::max(1u, height);
    edge_ = 6. * width_ / height_;
}

float Hud::PixelX(double x) const {
    return float((x + edge_) / (2 * edge_) * width_);
}

float Hud::PixelY(double y) const {
    return float((6 - y) / 12 * height_);
}

Hud::Page& Hud::PageFor(double pixelHeight) {
    for (auto& page : pages_)
        if (page->size >= pixelHeight * .92)
            return *page;
    return *pages_.back();
}

const Hud::Glyph& Hud::GetGlyph(Page& page, uint32_t cp) {
    if (const auto found = page.glyphs.find(cp); found != page.glyphs.end())
        return found->second;
    Glyph g;
    int advance = 0, bearing = 0;
    int glyph = stbtt_FindGlyphIndex(&info_->info, int(cp));
    if (!glyph)
        glyph = stbtt_FindGlyphIndex(&info_->info, '?');
    stbtt_GetGlyphHMetrics(&info_->info, glyph, &advance, &bearing);
    g.advance = float(advance) * page.scale;
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    stbtt_GetGlyphBitmapBox(&info_->info, glyph, page.scale, page.scale, &x0, &y0, &x1, &y1);
    const int w = x1 - x0, h = y1 - y0;
    if (w > 0 && h > 0) {
        if (page.penX + w + Pad > int(page.width)) {
            page.penX = Pad;
            page.penY += page.rowHeight + Pad;
            page.rowHeight = 0;
        }
        if (page.penY + h + Pad > int(page.height)) {
            // 꽉 찼다: 한 단계 작은 크기의 글자를 늘려 쓴다
            for (size_t i = pages_.size(); i-- > 1;)
                if (pages_[i].get() == &page)
                    return GetGlyph(*pages_[i - 1], cp);
            return page.glyphs.emplace(cp, g).first->second;
        }
        std::vector<unsigned char> bitmap(size_t(w) * h);
        stbtt_MakeGlyphBitmap(&info_->info, bitmap.data(), w, h, w, page.scale, page.scale, glyph);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                page.pixels[(size_t(page.penY + y) * page.width + page.penX + x) * 4 + 3] =
                    bitmap[size_t(y) * w + x];
        g.u0 = float(page.penX) / page.width;
        g.v0 = float(page.penY) / page.height;
        g.u1 = float(page.penX + w) / page.width;
        g.v1 = float(page.penY + h) / page.height;
        g.width = float(w), g.height = float(h), g.left = float(x0), g.top = float(y0);
        page.penX += w + Pad;
        page.rowHeight = std::max(page.rowHeight, h);
        page.dirty = true;
        ++glyphCount_;
    }
    return page.glyphs.emplace(cp, g).first->second;
}

void Hud::Push(Page& page, float x0, float y0, float x1, float y1, float u0, float v0, float u1,
               float v1, le::Vec4 color) {
    if (batches_.empty() || batches_.back().page != &page)
        batches_.push_back({&page, {}});
    auto& v = batches_.back().vertices;
    const le::RenderVertex a{{x0, y0, 0.f}, color, le::Vec2{u0, v0}},
        b{{x1, y0, 0.f}, color, le::Vec2{u1, v0}}, c{{x1, y1, 0.f}, color, le::Vec2{u1, v1}},
        d{{x0, y1, 0.f}, color, le::Vec2{u0, v1}};
    v.insert(v.end(), {a, b, c, a, c, d});
}

void Hud::Quad(le::Vec2 center, le::Vec2 size, le::Vec4 color, float angle) {
    Page& page = batches_.empty() ? *pages_[0] : *batches_.back().page;
    const float cx = PixelX(center.x), cy = PixelY(center.y);
    const float hw = float(size.x / (2 * edge_) * width_) / 2,
                hh = float(size.y / 12 * height_) / 2;
    const float u = page.white[0], vv = page.white[1];
    if (angle == 0) {
        // 판 가장자리를 픽셀에 맞춘다
        Push(page, std::round(cx - hw), std::round(cy - hh), std::round(cx + hw),
             std::round(cy + hh), u, vv, u, vv, color);
        return;
    }
    const float c = std::cos(-angle), s = std::sin(-angle);
    const auto corner = [&](float x, float y) {
        return le::RenderVertex{
            {cx + x * c - y * s, cy + x * s + y * c, 0.f}, color, le::Vec2{u, vv}};
    };
    if (batches_.empty() || batches_.back().page != &page)
        batches_.push_back({&page, {}});
    auto& v = batches_.back().vertices;
    const auto a = corner(-hw, -hh), b = corner(hw, -hh), d = corner(hw, hh), e = corner(-hw, hh);
    v.insert(v.end(), {a, b, d, a, d, e});
}

double Hud::Measure(std::string_view text, double height) {
    const double px = height / 12 * height_;
    Page& page = PageFor(px);
    const double k = px / page.size;
    double width = 0;
    for (size_t i = 0; i < text.size();)
        width += GetGlyph(page, NextCodepoint(text, i)).advance * k;
    return width / width_ * 2 * edge_;
}

void Hud::Text(std::string_view text, double x, double y, double height, le::Vec4 color,
               double align, bool shadow) {
    const double px = height / 12 * height_;
    if (px < 4 || text.empty())
        return;
    Page& page = PageFor(px);
    const float k = float(px / page.size);
    float pen = std::round(PixelX(x - Measure(text, height) * align));
    const float baseline = std::round(PixelY(y) + page.ascent * k);
    const float drop = std::max(1.f, std::round(float(px) / 16));

    struct Placed {
        const Glyph* g;
        float x;
    };

    std::vector<Placed> placed;
    for (size_t i = 0; i < text.size();) {
        const auto& g = GetGlyph(page, NextCodepoint(text, i));
        placed.push_back({&g, pen});
        pen += g.advance * k;
    }
    const auto emit = [&](float dx, float dy, le::Vec4 c) {
        for (const auto& p : placed) {
            if (p.g->width <= 0)
                continue;
            const float x0 = std::round(p.x + p.g->left * k) + dx;
            const float y0 = std::round(baseline + p.g->top * k) + dy;
            Push(page, x0, y0, x0 + p.g->width * k, y0 + p.g->height * k, p.g->u0, p.g->v0, p.g->u1,
                 p.g->v1, c);
        }
    };
    if (shadow)
        emit(drop, drop, {0, 0, 0, color.w * .7f});
    emit(0, 0, color);
}

void Hud::Upload(Page& page) {
    if (!page.dirty)
        return;
    auto texture = std::make_unique<le::GpuTexture>();
    le::TextureSampling sampling;
    sampling.mipmaps = true;
    if (!texture->Initialize(&device_, page.width, page.height, page.pixels.data(),
                             le::TextureFilter::Linear, le::TextureColorSpace::Linear, sampling))
        throw std::runtime_error("HUD 글자 아틀라스를 만들지 못했습니다.");
    page.texture = std::move(texture);
    page.dirty = false;
}

void Hud::Flush() {
    const auto projection = le::Mat4::Orthographic(0, float(width_), float(height_), 0, -1, 1);
    lastDraws_ = 0;
    for (auto& batch : batches_) {
        if (batch.vertices.empty())
            continue;
        Upload(*batch.page);
        if (!device_.DrawTriangles(batch.vertices, projection, batch.page->texture.get(), false))
            throw std::runtime_error("HUD를 그리지 못했습니다.");
        ++lastDraws_;
    }
    batches_.clear();
}
} // namespace BootCamp

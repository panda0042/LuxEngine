#pragma once

#include <LuxEngine/LuxEngine.hpp>
#include <array>
#include <filesystem>
#include <map>
#include <memory>
#include <string_view>
#include <vector>

// 훈련소 HUD: 한글 고딕(Noto Sans KR) 글자를 크기별 아틀라스 한 장에 모아
// 화면 픽셀에 맞춰 그린다. 판(사각형)과 글자를 같은 묶음으로 한 번에 그린다.
//
// 좌표는 기존 HUD와 같다: 가로 -edge..edge, 세로 -6..6 (edge = 6 * 가로/세로 비)
namespace BootCamp {

class Hud {
public:
    Hud(LuxEngine::GpuDevice& device, const std::filesystem::path& font);
    ~Hud();
    Hud(const Hud&) = delete;
    Hud& operator=(const Hud&) = delete;

    void Begin(uint32_t width, uint32_t height);

    double Edge() const {
        return edge_;
    }

    void Quad(LuxEngine::Vec2 center, LuxEngine::Vec2 size, LuxEngine::Vec4 color, float angle = 0);
    // height: 글줄 높이(HUD 단위). y는 글줄 윗선. align 0 왼쪽, .5 가운데, 1 오른쪽
    void Text(std::string_view text, double x, double y, double height, LuxEngine::Vec4 color,
              double align = 0, bool shadow = true);
    double Measure(std::string_view text, double height);
    void Flush();

    size_t DrawCalls() const {
        return lastDraws_;
    }

    size_t Glyphs() const {
        return glyphCount_;
    }

private:
    struct Glyph {
        float u0 = 0, v0 = 0, u1 = 0, v1 = 0;                        // 아틀라스 UV
        float width = 0, height = 0, left = 0, top = 0, advance = 0; // 래스터 픽셀
    };

    struct Page {
        int size = 0; // 래스터 글줄 높이(px)
        uint32_t width = 0, height = 0;
        std::vector<uint8_t> pixels; // RGBA
        int penX = 0, penY = 0, rowHeight = 0;
        std::map<uint32_t, Glyph> glyphs;
        std::unique_ptr<LuxEngine::GpuTexture> texture;
        bool dirty = true;
        float ascent = 0, scale = 0;
        std::array<float, 2> white{}; // 흰 칸 가운데 UV
    };

    Page& PageFor(double pixelHeight);
    const Glyph& GetGlyph(Page& page, uint32_t codepoint);
    void Upload(Page& page);
    void Push(Page& page, float x0, float y0, float x1, float y1, float u0, float v0, float u1,
              float v1, LuxEngine::Vec4 color);
    float PixelX(double x) const;
    float PixelY(double y) const;

    LuxEngine::GpuDevice& device_;
    std::vector<unsigned char> font_;
    struct FontInfo;
    std::unique_ptr<FontInfo> info_;
    std::vector<std::unique_ptr<Page>> pages_;

    struct Batch {
        Page* page;
        std::vector<LuxEngine::RenderVertex> vertices;
    };

    std::vector<Batch> batches_;
    uint32_t width_ = 1, height_ = 1;
    double edge_ = 6;
    size_t lastDraws_ = 0, glyphCount_ = 0;
};
} // namespace BootCamp

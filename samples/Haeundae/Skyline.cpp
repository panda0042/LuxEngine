#include "Geometry.hpp"
#include <algorithm>
#include <array>
#include <stdexcept>

namespace Haeundae {
namespace {
constexpr Vec4 Glass{.52f, .8f, .94f, 1};
constexpr Vec4 Silver{.62f, .69f, .7f, 1};
constexpr Vec4 Ivory{.87f, .83f, .74f, 1};
constexpr Vec4 Stone{.28f, .29f, .27f, 1};

double Hills(double x, double z);

double Noise(double x, double z) {
    const int ix = int(std::floor(x)), iz = int(std::floor(z));
    const auto s = [](double x) { return x * x * (3. - 2. * x); };
    const auto h = [](int i, int j) { return Hash(uint32(i) * 16381u + uint32(j) * 99991u); };
    const double u = s(x - ix), v = s(z - iz);
    return std::lerp(std::lerp(h(ix, iz), h(ix + 1, iz), u),
                     std::lerp(h(ix, iz + 1), h(ix + 1, iz + 1), u), v) -
           .5;
}

void Facades(GpuDevice& gpu, GpuTexture& glazing, GpuTexture& emission, GpuTexture& relief,
             GpuTexture& roughness) {
    constexpr int n = 1024;
    using Rgba = std::array<uint8, 4>;
    std::vector<Rgba> color(n * n), light(n * n), normal(n * n), rough(n * n);
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) {
            const uint32 pane = x / 32 + 32 * (y / 64);
            const int sx = x % 32, sy = y % 64;
            const bool post = sx <= 1 || sx == 31;
            const bool slab = sy <= 8 || sy >= 61;
            const bool seam = sy == 9 || sy == 10 || sy == 60 || sx == 2;
            const bool frame = post || slab;
            const bool blind = sy >= 56 - int(38 * std::pow(Hash(pane + 111), 3));
            const double value = .83 + .29 * Hash(pane + 32) + .036 * std::sin(x * .79);
            const double warm = Hash(pane + 963);
            const auto byte = [](double a) { return uint8(std::clamp(a, 0., 255.)); };
            const int id = n * y + x;
            Rgba rgb{byte((83 + 22 * warm) * value), byte((128 + 14 * warm) * value),
                     byte((160 + 11 * warm) * value), 255};
            if (blind)
                rgb = {byte(155 * value), byte(167 * value), byte(174 * value), 255};
            if (frame)
                rgb = {188, 201, 213, 255};
            if (seam)
                rgb = {54, 71, 85, 255};
            color[id] = rgb;
            const bool lit = !frame && !seam && Hash(pane + 704) < .24;
            light[id] = lit ? Rgba{245, byte(159 + 80 * warm), byte(95 + 100 * warm), 255}
                            : Rgba{0, 0, 0, 255};
            normal[id] = {byte(128 + (sx == 2    ? 43
                                      : sx == 30 ? -43
                                                 : 2 * std::sin(x * .183))),
                          byte(128 + (sy == 9    ? 41
                                      : sy == 60 ? -41
                                                 : 2 * std::cos(y * .1))),
                          255, 255};
            const uint8 r = frame ? 175 : byte(66 + 45 * Hash(pane + 9));
            rough[id] = {r, r, r, 255};
        }
    const auto put = [&](GpuTexture& map, const auto& pixels, TextureColorSpace space,
                         TextureMipSemantic mip) {
        if (!map.Initialize(&gpu, n, n, pixels.data(), TextureFilter::Linear, space,
                            {true, TextureAddressMode::Repeat, true,
                             mip == TextureMipSemantic::NormalVariance, mip}))
            throw std::runtime_error("Could not create facade textures");
    };
    put(glazing, color, TextureColorSpace::Srgb, TextureMipSemantic::OpaqueColor);
    put(emission, light, TextureColorSpace::Srgb, TextureMipSemantic::OpaqueColor);
    put(relief, normal, TextureColorSpace::Linear, TextureMipSemantic::NormalVariance);
    put(roughness, rough, TextureColorSpace::Linear, TextureMipSemantic::PerceptualRoughness);
}

void Landmark(Draft& walls, Draft& frame, Vec3 p, double height, double rx, double rz,
              double rotation, bool principal, bool marine) {
    constexpr int sides = 40;
    const double floors = principal ? 101. : marine ? std::round(height / 3.7) : 85.;
    const auto corner = [&](int j, double v, double outset = 0.) {
        const double a = Tau * j / sides;
        const auto signedPow = [marine](double t) {
            return std::copysign(std::pow(std::abs(t), marine ? .88 : .68), t);
        };
        const double x = signedPow(std::cos(a)), z = signedPow(std::sin(a));
        const double wave = 1. + .045 * std::sin(3 * a + .6) - v * (principal ? .26 : .105);
        const double dx = x * (rx * wave + outset) + (principal ? -4. * v : 0.);
        const double dz = z * (rz * wave + outset);
        const double y = height * v - std::pow(v, 8) * (marine ? 29. : 9.) * (.5 + .5 * x);
        return p + Vec3{dx * std::cos(rotation) + dz * std::sin(rotation), y,
                        dz * std::cos(rotation) - dx * std::sin(rotation)};
    };
    const auto glass = marine ? Vec4{.49f, .67f, .76f, 1} : Vec4{.73f, .94f, 1.f, 1};
    const double repeats = std::round(Tau * (.5 * rx + .5 * rz) / 47.);
    for (int j = 0; j < sides; ++j) {
        for (int i = 0; i < 10; ++i) {
            const double t = i / 10., u = (i + 1) / 10.;
            const double w = repeats / sides;
            const int band = j % 10;
            const auto c = Tint(glass, .76 + .24 * std::pow(std::sin(j * .26 + .6), 2));
            walls.Quad(corner(j + 1, t), corner(j, t), corner(j, u), corner(j + 1, u), c,
                       {w, floors / 160.}, {-j * w, t * floors / 16.});
            if (band == 0 || (!marine && band == 5)) {
                frame.Rod(corner(j, t, .24), corner(j, u, .24), band == 0 ? 1.08 : .59, Porcelain,
                          7);
            }
        }
        for (double h : {.265, .486, .708, .889, .96, .994})
            frame.Quad(corner(j + 1, h, .44), corner(j, h, .44), corner(j, h + .005, .45),
                       corner(j + 1, h + .005, .45), h == .994 ? Ivory : Silver);
        const auto top = p + Vec3{0, height - (marine ? 17. : 4.), 0};
        frame.Quad(corner(j, 1.), corner(j + 1, 1.), top + Vec3{0, 0, .01}, top, Stone);
    }
    frame.Box(p + Vec3{0, height - (marine ? 26. : 13.), 0}, {rx, 12, rz}, Silver);
}

void Hotel(Draft& walls, Draft& frame, Vec3 p, Vec3 size, int style, uint32 seed) {
    const auto c = std::array{Glass, Silver, Ivory, Porcelain, Tint(Glass, .62)}[style % 5];
    const auto middle = p + Vec3{0, size.y * .5, 0};
    const double floors = std::max(1., std::round(size.y / 3.65));
    walls.Box(middle, size, c, {std::round(size.z / 2.) / 32., floors / 16.});
    frame.Box(p + Vec3{0, size.y - .45, 0}, {size.x + .9, 1.45, size.z + .9}, Tint(c, .79));
    frame.Box(p + Vec3{.45, size.y + 1., 0}, {size.x * .63, 3., size.z * .59}, Stone);
    const auto side = MixColor(c, Porcelain, .6);
    const auto trim = Tint(side, .58 + .43 * Hash(seed + 1801));
    for (double s : {-1., 1.}) {
        const auto edge = middle + Vec3{0, 0, s * (size.z * .5 + .12)};
        for (double t : {-.48, .48})
            frame.Box(edge + Vec3{size.x * t, 0, 0}, {size.x * .067, size.y + .45, .78}, trim);
        if (style == 2 || style == 4)
            frame.Box(edge + Vec3{-.23 * size.x, 0, 0}, {size.x * .19, size.y + .8, 1.13}, trim);
        if (style > 0) {
            const auto rail = style == 1 ? 1 : style == 2 ? 2 : 5;
            for (int i = 1; i < int(floors); i += rail)
                frame.Box(edge + Vec3{0, size.y * (i / floors - .5), 0}, {size.x + .28, .31, 1.81},
                          trim);
        }
    }
    for (uint32 j = 0; j < 4; ++j) {
        const double x = -.27 + .18 * j;
        const auto q = p + Vec3{x * size.x, size.y + 3.09, .17 * size.z};
        frame.Box(q, {3.2, 2.1, 3.2}, j % 2 ? Silver : Tint(Silver, .44));
        frame.Rod(q, q + Vec3{0, 1.29, 0}, 1.14, Stone, 8);
    }
    if (style != 0) {
        const int wings = std::max(2, int(size.z / 10.));
        for (int j = 1; j < wings; ++j)
            frame.Box(middle + Vec3{size.x * .5, 0, size.z * (double(j) / wings - .5)},
                      {1.72, size.y, .75}, trim);
        for (int i = 1; i < int(floors); i += style == 1 ? 1 : 4)
            frame.Box(p + Vec3{size.x * .5, size.y * i / floors, 0}, {2.48, .55, size.z + .79},
                      side);
    }
    if (Hash(seed) < .45)
        frame.Rod(p + Vec3{0, size.y + 1, 0}, p + Vec3{0, size.y + 8, 0}, .19, Chrome, 5);
}

void Beacon(Draft& d, Vec3 p, Vec4 paint) {
    d.Rod(p, p + Vec3{0, 10, 0}, 2.9, paint, 20, 1.66);
    d.Rod(p + Vec3{0, 10, 0}, p + Vec3{0, 10.55, 0}, 2.86, paint, 20);
    d.Rod(p + Vec3{0, 10.55, 0}, p + Vec3{0, 12.35, 0}, 1.31, Navy, 20);
    d.Rod(p + Vec3{0, 12.35, 0}, p + Vec3{0, 13.64, 0}, 1.69, paint, 20, .08);
    d.Rod(p + Vec3{0, 13., 0}, p + Vec3{0, 15.76, 0}, .12, Chrome);
    for (int i = 0; i < 16; ++i) {
        const auto pt = [&](int j) {
            return p + Vec3{2.68 * std::cos(j * Tau / 16.), 11.5, 2.68 * std::sin(j * Tau / 16.)};
        };
        d.Rod(pt(i), pt(i + 1), .042, Chrome, 5);
        d.Rod(pt(i), pt(i) - Vec3{0, 1., 0}, .042, Chrome, 5);
    }
}
} // namespace

void District::BuildCity(const std::filesystem::path&) {
    Facades(gpu, glazing_, windowLights_, claddingNormal_, claddingRoughness_);
    Draft walls, frame;
    auto glass = Matte(.85f);
    glass.metallic = .48f;
    glass.surface.emplace().clearCoat = .37f;
    glass.surface->coatRoughness = .12f;
    glass.emissive = {.13, .1, .066};
    const auto flush = [&] {
        Add(walls, glass).maps = {.baseColor = &glazing_,
                                  .normal = &claddingNormal_,
                                  .roughness = &claddingRoughness_,
                                  .emissive = &windowLights_};
        Add(frame, Matte(.62f));
    };
    Landmark(walls, frame, {-107, 4, -633}, 411.6, 31, 29, -.21, true, false);
    Landmark(walls, frame, {-166, 4, -549}, 339.1, 24, 23, .34, false, false);
    Landmark(walls, frame, {-34, 4, -477}, 333.1, 24, 22, -.29, false, false);
    Hotel(walls, frame, {-81., 3.9, -556}, {113., 24., 241.}, 2, 21);
    for (int i = 0; i < 5; ++i) {
        const double z = -647. + 46 * i;
        frame.Box({-19., 7. + i % 2 * 2.4, z}, {23., 9.6, 41}, Ivory, {1, 1}, -.14);
    }
    flush();
    for (int i = 0; i < 16; ++i) {
        const double z = -393. + i * 65.;
        const auto size = i == 5 ? 82. : 24. + 43. * Hash(6 + i) + (i % 4 == 1 ? 30. : 0.);
        const double w = 39. + 20. * Hash(158 + i);
        Hotel(walls, frame, {Beach.ShoreX(z) - Width(z) - 49., 3.7, z}, {38., size, w}, 1 + i % 4,
              i);
        if (i == 7)
            flush();
    }
    for (int j = 0; j < 8; ++j) {
        const double z = 639. + j * 15.;
        Hotel(walls, frame, {-41. + j * 1.65, 3.85, z}, {42., 46. + 3.4 * j, 14.85}, 1, j);
    }
    flush();
    for (uint32 row = 0; row < 7; ++row) {
        for (uint32 j = 0; j < 40; ++j) {
            const uint32 seed = 121 + j * 128 + row * 1331;
            const double z = -1050. + j * 53. + 14. * Hash(seed);
            const double x = -190. - row * 57. + 18. * Hash(seed + 1);
            const double h = 18. + std::pow(Hash(seed + 111), 2.) * 107. + 27. * Hash(seed + 23);
            Hotel(walls, frame, {x, 2., z},
                  {25. + 15. * Hash(seed + 2), h, 20. + 25. * Hash(seed + 3)}, j % 3, seed);
        }
        flush();
    }
    for (int j = 0; j < 3; ++j)
        Landmark(walls, frame, {-225. - j * 74., 4., 1354. + j * 85.}, 301. - j * 19., 34., 39.,
                 .42, false, true);
    Landmark(walls, frame, {2., 4., 1411.}, 292., 32., 26., -.76, false, true);
    Landmark(walls, frame, {91., 4., 1528.}, 273., 25., 31., -.25, false, true);
    Landmark(walls, frame, {-41., 4., 1636.}, 210., 32., 33., -.88, false, true);
    for (int j = 0; j < 25; ++j)
        Hotel(walls, frame, {-158. + 165. * std::sin(4.15 * j), 1., 1063. + 42. * j},
              {48., 54. + 104. * Hash(j + 635), 39.}, 3, j);
    flush();
    for (int j = 0; j < 19; ++j) {
        const auto z = -852. - 42. * j;
        const auto x = 30. + 74. * std::sin(1.45 * j);
        const double h = 32. + 79. * Hash(j + 768);
        Hotel(walls, frame, {x, 1., z}, {29., h, 32.}, 2, j + 332);
    }
    flush();

    for (uint32 i = 0; i < 440; ++i) {
        const auto z = -969. + (i % 55) * 36. + 8. * Hash(i + 748);
        const auto x = -151. - (i / 55) * 62. + 15. * Hash(i + 485);
        const double h = 8. + 14. * Hash(i + 812);
        const double w = 15. + 11. * Hash(i + 71);
        walls.Box({x, h * .5 + 2., z}, {23., h, w}, Tint(Ivory, .72 + .48 * Hash(i + 41)),
                  {.35, .25});
        frame.Box({x, h + 2., z}, {23.5, 1., w + .8}, MixColor(Silver, Stone, Hash(i + 515)));
        frame.Box({x + 2., h + 3.4, z + 1.4}, {6.1, 2.4, 4.6}, Chrome);
    }
    for (uint32 i = 0; i < 272; ++i) {
        const double z = -920. - double(i % 34) * 32. + Hash(i + 44) * 9.;
        const double x = -184. + double(i / 34) * 51. + Hash(i + 1867) * 8.;
        const double h = Hills(x, z);
        if (h < 2.)
            continue;
        const double roof = h + 6. + 21. * Hash(i + 755);
        const double w = 13. + 9. * Hash(i + 555);
        const double height = roof - h + 13.;
        walls.Box({x, roof - height * .5, z}, {20., height, w}, Ivory, {.42, .52});
        frame.Box({x, roof + .1, z}, {20.8, .87, w + .82}, i % 4 == 1 ? Timber : Silver);
        if (i % 3)
            frame.Box({x, roof + 1., z}, {5., 2.7, 4.}, Chrome);
    }
    flush();
    frame.Box({-485, -10., 0}, {837., 27., 2310.}, Stone);
    frame.Box({-245., -6., 1461.}, {720., 18., 1119.}, Stone);
    frame.Box({-186., -6., -1216.}, {578., 18., 902.}, Stone);
    for (int i = 0; i < 186; ++i) {
        const double z = -744. + i * 8.;
        const auto curb = [](double z) { return BeachPoint(-Width(z), z); };
        const auto a = curb(z), b = curb(z + 8.);
        const auto u = Vec3{-14., 0, 0};
        frame.Quad(a, a + u, b + u, b, Ivory, {1, 1});
        frame.Quad(a + u, {-170., 3.85, z}, {-170., 3.85, z + 8.}, b + u, Tint(Stone, .39));
        const double yaw = std::atan((b.x - a.x) / 8.);
        const auto center = (a + b) * .5;
        frame.Box(center + Vec3{-19.6, .068, 0}, {.135, .02, 4.5}, Gold, {1, 1}, yaw);
        if (Hash(i + 37) < .6) {
            const bool east = i % 2 == 0;
            const auto car = center + Vec3{east ? -17.2 : -22., .6, 0};
            const auto paint = std::array{Silver, Porcelain, Navy, Signal, Navy}[i % 5];
            frame.Box(car, {1.79, .76, 4.42}, paint, {1, 1}, yaw);
            frame.Box(car + Vec3{0, .48, 0}, {1.68, .56, 2.6}, Navy, {1, 1}, yaw);
            frame.Box(car + Vec3{0, .8, 0}, {1.65, .1, 2.56}, paint, {1, 1}, yaw);
        }
        for (int k = 0; k < 3; ++k) {
            const Vec3 offset{-.28 - k * .54, .11 + k * .17, 0};
            frame.Box((a + b) * .5 + offset, {.55, .28 + k * .34, Distance(a, b) + .08}, Silver,
                      {1, 1}, std::atan((b.x - a.x) / 8.));
        }
        if (i % 4 == 1) {
            const auto p = a + Vec3{-3., 0, 0};
            frame.Rod(p, p + Vec3{0, 6.4, 0}, .095, Chrome, 7);
            frame.Rod(p + Vec3{0, 6.4, 0}, p + Vec3{1.5, 6.55, 0}, .075, Chrome, 7);
            frame.Oval(p + Vec3{1.5, 6.55, 0}, {.54, .12, .16}, Porcelain, 8, 4);
        }
    }
    frame.Box({53., -1.2, -783.}, {245., 9.8, 91.}, Stone);
    for (int j = 0; j <= 90; ++j) {
        const double z = -752. - j * 2.;
        const double x = 129. + .42 * j + 12. * std::sin(j * .24);
        frame.Box({.5 * (x - 91.), -1., z}, {x + 91., 8., 2.25}, Tint(Stone, .68));
    }
    frame.Box({116., -.95, -778.}, {138., 7.2, 63.}, Stone);
    frame.Box({185., .6, -802.}, {126., 3.1, 9.}, Silver, {1, 1}, -.16);
    frame.Box({281., .2, -807.}, {110., 3.5, 11.}, Silver, {1, 1}, .26);
    Beacon(frame, {328., 1.98, -818.}, Signal);
    Beacon(frame, {386., 11.4, 935.}, Porcelain);
    frame.Rod({369., -2., 1012.}, {369., 9.8, 1012.}, 37., Porcelain, 38, 31.);
    frame.Rod({369., 9.8, 1012.}, {369., 19., 1012.}, 31., Glass, 38, 31.);
    frame.Oval({369., 19., 1012.}, {39., 9., 39.}, Silver, 40, 12);
    Add(frame, Matte());
    constexpr double bearing = -1.175;
    for (double z : {-250., 250.}) {
        for (double x : {-12., 12.}) {
            frame.Rod({x, -7., z}, {x, 116.5, z}, 3.34, Silver, 8, 2.39);
            frame.Rod({x, -3., z}, {x, 7., z}, 6., Stone, 10);
        }
        for (double y : {27., 65., 105.})
            frame.Box({0., y, z}, {24., 4., 4.65}, Silver);
    }
    for (int i = -40; i < 40; ++i) {
        const double z = 35. * i;
        const double h = 42. - std::max(0., std::abs(z) - 450.) * .026;
        frame.Box({0, h + 3.85, z}, {24., 2.37, 35.4}, Silver);
        frame.Box({0, h - 3.85, z}, {24., 2.37, 35.4}, Silver);
        for (double x : {-11., 11.}) {
            for (int j = 0; j < 4; ++j) {
                const double v = z + 8.75 * j - 17.5;
                frame.Rod({x, h - 3.85, v}, {x, h + 3.85, v + 4.375}, .44, Silver, 4);
                frame.Rod({x, h + 3.85, v + 4.375}, {x, h - 3.85, v + 8.75}, .44, Silver, 4);
            }
            if (i % 3 == 0 && std::abs(z) > 415)
                frame.Rod({x * .5, -3., z}, {x * .5, h - 2., z}, 2.82, Silver, 8);
        }
    }
    const auto cableY = [](double z) {
        const double k = std::abs(z);
        return k > 250. ? 116.5 - .3375 * (k - 250.) : 51.5 + .00104 * z * z;
    };
    for (int i = -45; i < 45; ++i)
        for (double x : {-12., 12.}) {
            const double z = i * 10.;
            frame.Rod({x, cableY(z), z}, {x, cableY(z + 10.), z + 10.}, .61, Silver, 5);
            frame.Rod({x, cableY(z), z}, {x, 46., z}, .18, Silver, 4);
        }
    auto& bridge = Add(frame, Matte(), false);
    bridge.models.push_back(Place({1430., 0., 1480.}, bearing));
    for (int i = 0; i < 7; ++i) {
        frame.Oval({2713. + i * 174., -9., 918. + 183. * std::sin(i * .6)},
                   {306., 68. + 72. * Hash(i + 841), 326.}, Tint(Stone, .34), 30, 15, .23);
    }
    Add(frame, Matte());
}

namespace {
constexpr Vec4 Pine{.039f, .13f, .067f, 1};
constexpr Vec4 Laurel{.142f, .241f, .073f, 1};

void PineTree(Draft& d, uint32 seed) {
    const auto angle = Hash(seed + 3) * Tau;
    const Vec3 lean{.91 * std::cos(angle), 0, .91 * std::sin(angle)};
    const auto stem = [&](double h) { return lean * std::sin(h * .42) + Vec3{0, h, 0}; };
    const Vec4 bark{.16f, .094f, .049f, 1};
    for (int i = 0; i < 6; ++i)
        d.Rod(stem(i - .65), stem(i + .35), .193 - i * .021, bark, 7, .18 - i * .021);
    for (int i = 0; i < 9; ++i) {
        const double a = 2.4 * i + angle;
        const double r = i == 8 ? .12 : 1.9 - .095 * i;
        const auto root = stem(1.95 + i * .39);
        const auto tip = root + Vec3{r * std::cos(a), .76 + .53 * Hash(seed + i), r * std::sin(a)};
        d.Rod(root, tip, .09, bark, 6, .036);
        for (int j = 0; j < 4; ++j) {
            const auto c = MixColor(Pine, Laurel, Hash(seed + i * 21 + j) * .64);
            const double t = j * 1.62 + i;
            d.Oval(tip + Vec3{.55 * std::cos(t), .44 * Hash(95 * i + j), .67 * std::sin(t)},
                   {.94, .48, .91}, Tint(c, .84 + .24 * Hash(i + 5)), 7, 4, .67);
        }
    }
}

double Hills(double x, double z) {
    const auto hump = [=](double a, double b, double rx, double rz, double height) {
        const double dx = (x - a) / rx, dz = (z - b) / rz;
        return height * std::exp(-1.8 * (dx * dx + dz * dz));
    };
    const double m = hump(-110., -1635., 740., 820., 221.) +
                     hump(-1610., -797., 1421., 1521., 533.) +
                     hump(-1310., 1190., 1220., 1260., 342.) +
                     hump(580., -2793., 986., 1034., 187.) + hump(-593., 3597., 1380., 1238., 415.);
    const double noise = 96. * Noise(x * .0033, z * .0033) + 40. * Noise(.008 * x, .008 * z) +
                         14. * Noise(.021 * x, .021 * z) + 4. * Noise(.058 * x, .058 * z);
    const double edge = std::clamp(m / 150., 0., 1.);
    const double city =
        std::clamp((-x - 350.) / 400., 0., 1.) + std::clamp((std::abs(z) - 884.) / 263., 0., 1.);
    return std::max(-18., (m + noise * edge) * std::min(1., city) - 64.);
}
} // namespace

void District::BuildForest(const std::filesystem::path& assets) {
    Draft land, trees;
    for (int j = 0; j <= 432; ++j)
        for (int i = 0; i <= 268; ++i) {
            const double x = -3200. + i * 17., z = -3500. + j * 17.;
            const auto h = Hills(x, z);
            const auto n = Vec3{Hills(x - 10, z) - Hills(x + 10, z), 20.,
                                Hills(x, z - 10.) - Hills(x, z + 10.)}
                               .Normalized();
            const double light =
                .41 + .29 * Hash(120 + j * 1003 + i) + .19 * Noise(x * .017 + .83, z * .017);
            const auto forest = MixColor(Pine, Laurel, .45 + .74 * Noise(x * .011, z * .011));
            land.vertices.push_back({{x, h, z}, n, {x / 16., z / 16.}, Tint(forest, light)});
        }
    land.Grid(269, 433);
    auto ridge = Matte(.99f);
    ridge.normalTexture = Utf8(assets / "TropicalRock" / "normal.png");
    ridge.normalScale = .63f;
    Add(land, ridge);
    for (int j = 0; j <= 112; ++j)
        for (int i = 0; i <= 116; ++i) {
            const double x = -78. + 5. * i, z = 688. + j * 4.;
            const double y = IslandHeight(x, z);
            const auto n = Vec3{IslandHeight(x - 1., z) - IslandHeight(x + 1., z), 2.,
                                IslandHeight(x, z - 1.) - IslandHeight(x, z + 1.)}
                               .Normalized();
            const auto c = y > 4. ? Tint(Pine, .9) : Stone;
            land.vertices.push_back({{x, y, z}, n, {x / 8., z / 8.}, c});
            if (y > 3.7 && Hash(i + 379 * j) > .14) {
                const double q = Hash(i + 663 * j);
                const double r = 4. + 2.9 * q;
                const Vec3 crown{x + 2. * std::cos(j), y + .63 * r, z + 2. * std::sin(i)};
                trees.Oval(crown, {r, .72 * r, r}, Tint(MixColor(Pine, Laurel, q), .52 + .48 * q),
                           7, 4, .62);
            }
        }
    land.Grid(117, 113);
    Add(land, Matte());
    Add(trees, Matte());
    for (uint32 k = 1; k <= 4; ++k) {
        PineTree(trees, k * 279);
        auto& batch = Add(trees, Matte(), false);
        for (int j = -78; j <= 78; ++j) {
            const double z = j * 9. + 1.71 * k + Hash(j + k * 328) * 2.;
            if ((k > 2 && j % 2 == 0) || std::abs(z) < 26.)
                continue;
            const double s = .64 + .77 * Hash(k * 143 + j);
            const auto p = BeachPoint(-Width(z) - 10. - 3. * std::sin(k + .85 * j), z);
            batch.models.push_back(Place(p, Tau * Hash(j * 18 + k), {s, 1.15 * s, s}));
        }
    }
    auto rock = Matte(.86f);
    const auto path = assets / "TropicalRock";
    rock.baseColorTexture = Utf8(path / "albedo.jpg");
    rock.normalTexture = Utf8(path / "normal.png");
    rock.roughnessTexture = Utf8(path / "roughness.png");
    rock.triplanarScale = .69f;
    for (uint32 i = 0; i < 721; ++i) {
        const double angle = Tau * Hash(851 + i);
        const double q = 1. + .11 * (Hash(i + 99) - .48);
        auto p = Vec3{212. + 235. * std::cos(angle) * q, -.2, 919. + 177. * std::sin(angle) * q};
        if (i > 465)
            p = {76. + 249. * Hash(851 + i), -.48, -761. - 70. * Hash(i + 993)};
        const double size = 1. + 5.4 * Hash(i + 113);
        land.Oval(p, {size, size * .73, size * 1.11}, Tint(Silver, .81 + .36 * Hash(10 + i)), 8, 5,
                  .49);
    }
    Add(land, rock);
}
} // namespace Haeundae

#pragma once
#include <LuxEngine/Renderer/Renderer3D/Renderer3D.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <vector>

namespace Mere {
using namespace LuxEngine;
constexpr double Tau = 2 * std::numbers::pi;
constexpr Vec3 Origin{-109, 43, 119};
constexpr Vec3 Axis{0, 10.9, 0};
constexpr Vec3 Up{0, 1, 0};
constexpr Vec3 White{1, 1, 1};
constexpr Vec3 Gilt{.88, .48, .124};
constexpr Vec3 Night{.027, .058, .095};
constexpr Vec3 Jade{.019, .19, .20};
constexpr Vec3 Marble{.47, .52, .56};

inline Vec3 radial(double angle) {
    return {std::cos(angle), std::sin(angle), 0};
}

inline Vec3 ground(double angle) {
    return {std::cos(angle), 0, std::sin(angle)};
}

inline double noise(int i) {
    const double v = std::sin(i * 173.13 + 5.02) * 17593.551;
    return v - std::floor(v);
}

struct Form {
    std::vector<Vertex3D> verts;
    std::vector<uint32> indices;

    void face(Vec3 a, Vec3 b, Vec3 c, Vec3 color, Vec3 inside) {
        auto n = (b - a).Cross(c - a);
        if (n.Dot(n) < 1e-18)
            return;
        if (n.Dot(a - inside) < 0) {
            std::swap(b, c);
            n = n * (-1);
        }
        n = n.Normalized();
        for (auto p : {a, b, c}) {
            indices.push_back(static_cast<uint32>(verts.size()));
            verts.push_back({p,
                             n,
                             {p.x + p.y * .31, p.z + p.y * .67},
                             {float(color.x), float(color.y), float(color.z), 1}});
        }
    }

    void quad(Vec3 a, Vec3 b, Vec3 c, Vec3 d, Vec3 tint, Vec3 center) {
        face(a, b, c, tint, center);
        face(a, c, d, tint, center);
    }

    void rod(Vec3 a, Vec3 b, double r, double end, Vec3 tint, int sides = 8, double phase = 0) {
        auto w = (b - a).Normalized();
        auto u = w.Cross(std::abs(w.y) < .96 ? Up : Vec3{0, 0, 1}).Normalized();
        auto v = w.Cross(u);
        auto direction = [&](int i) {
            double t = phase + Tau * i / sides;
            return u * std::cos(t) + v * std::sin(t);
        };
        auto center = (a + b) * .5;
        for (int i = 0; i < sides; i++) {
            auto p = direction(i), q = direction(i + 1);
            quad(a + p * r, a + q * r, b + q * end, b + p * end, tint, center);
            face(a, a + p * r, a + q * r, tint, center);
            face(b, b + q * end, b + p * end, tint, center);
        }
    }

    void box(Vec3 p, Vec3 dims, Vec3 tint, double yaw = 0) {
        auto x = ground(yaw) * (dims.x * .5), y = Up * (dims.y * .5),
             z = ground(yaw + Tau / 4) * (dims.z * .5);
        for (double s : {-1., 1.}) {
            const auto side = [&](Vec3 a, Vec3 b, Vec3 c) {
                auto o = p + a * s;
                quad(o - b - c, o + b - c, o + b + c, o - b + c, tint, p);
            };
            side(x, y, z);
            side(y, z, x);
            side(z, x, y);
        }
    }

    void ring(double r, double half, double depth, Vec3 tint, double start = 0, double span = Tau,
              int sides = 120, Vec3 center = {}, bool horizontal = false) {
        auto at = [&](double angle, double dr, double dz) {
            return center + (horizontal ? ground(angle) : radial(angle)) * (r + dr) +
                   (horizontal ? Up : Vec3{0, 0, 1}) * dz;
        };
        for (int i = 0; i < sides; i++) {
            double a = start + i * span / sides, b = start + (i + 1) * span / sides;
            auto mid = (at(a, 0, 0) + at(b, 0, 0)) * .5;
            for (double s : {-1., 1.}) {
                quad(at(a, -half, s * depth), at(a, half, s * depth), at(b, half, s * depth),
                     at(b, -half, s * depth), tint, mid);
                quad(at(a, s * half, -depth), at(a, s * half, depth), at(b, s * half, depth),
                     at(b, s * half, -depth), tint, mid);
            }
            if (span < Tau) {
                if (i == 0)
                    quad(at(a, -half, -depth), at(a, half, -depth), at(a, half, depth),
                         at(a, -half, depth), tint, mid);
                if (i + 1 == sides)
                    quad(at(b, -half, -depth), at(b, half, -depth), at(b, half, depth),
                         at(b, -half, depth), tint, mid);
            }
        }
    }

    void gem(Vec3 p, Vec3 axis, double width, Vec3 tint) {
        rod(p, p + axis, width, 0, tint, 5);
        rod(p, p - axis, width, 0, tint, 5);
    }
};

struct Piece {
    Mesh3D mesh;
    Material3D paint;

    void finish(GpuDevice& device, const Form& f, float metal, float rough, Vec3 glow = {}) {
        if (!mesh.Upload(&device, f.verts, f.indices))
            throw std::runtime_error("장치 메시 업로드 실패");
        paint.alphaMode = MaterialAlphaMode::Opaque;
        paint.metallic = metal;
        paint.roughness = rough;
        paint.emissive = glow;
        paint.specularAntialiasing = true;
    }
};

struct Temple {
    Piece floor, frame, trim, lamps, fabric, disc, marks, inner, band, core, facet, flash, cage,
        shard, stars, wave;

    static void tower(Form& stone, Form& metal, Form& fire, Vec3 base, double h, double w) {
        auto y = [&](double t) { return base + Up * (t * h); };
        stone.rod(y(-.28), y(.13), w * 1.52, w * 1.47, Night);
        stone.rod(y(.13), y(.69), w, w * .69, Marble);
        stone.rod(y(.69), y(.77), w * 1.11, w * .94, Night);
        stone.rod(y(.77), y(1), w * .74, .01, Jade);
        for (double s : {.08, .13, .17, .65, .69, .735, .77, .795}) {
            double r = w * (s < .16 ? 1.55 : s > .68 ? 1.12 : s > .5 ? .84 : 1.04);
            metal.rod(y(s), y(s + .013), r, r, Gilt);
        }
        for (int i = 0; i < 8; i++) {
            const auto u = ground(Tau * i / 8);
            metal.rod(y(.15) + u * w, y(.69) + u * (.69 * w), .047 * w, .03 * w, Gilt, 5);
            metal.rod(y(.73) + u * w, y(.9) + u * (1.2 * w), .13 * w, .01, Gilt, 5);
            metal.rod(y(.74) + u * w, y(1.015), .045 * w, .028 * w, Gilt, 5);
        }
        metal.rod(y(.94), y(1.07), w * .21, .012, Gilt);
        fire.gem(y(1.105), Up * (.083 * h), .23 * w, White);
        fire.gem(y(.45) + Vec3{0, 0, .82 * w}, Up * (.141 * h), .095 * w, White);
    }

    void build(GpuDevice& gpu) {
        Form stone, metal, glow, green, cloth;
        for (int k = 0; k < 7; k++) {
            const double y = .48 * k;
            const double r = 11.4 - k * .93;
            stone.rod({0, y - .94, 0}, {0, y, 0}, r, r, k % 2 ? Night : Marble, 48);
            metal.rod({0, y - .14, 0}, {0, y - .04, 0}, r + .03, r + .03, Gilt, 48);
        }
        stone.rod({0, 2.88, 0}, {0, 3.05, 0}, 5.82, 5.82, Night, 64);
        metal.ring(5.4, .055, .024, Gilt, 0, Tau, 96, Up * 3.06, true);
        for (int i = 0; i < 48; i++) {
            auto p = ground(i * Tau / 48);
            metal.rod(p * 5.32 + Up * 3.07, p * (i % 3 ? 4.97 : 4.5) + Up * 3.07, .026, .022, Gilt,
                      5);
        }
        for (int i = 0; i < 36; i++) {
            const double z = 7.15 + i * 1.42;
            const double y = std::max(.88, 2.74 - i * .245);
            for (int j = -2; j <= 2; j++)
                stone.box({j * 1.33, y - .52, z}, {1.304, 1.04, 1.397},
                          (j == 0 ? Night : Marble) * (.68 + .28 * noise(i * 13 + j)));
            for (double s : {-1., 1.}) {
                stone.box({s * 3.59, y - .56, z}, {.49, 1.31, 1.415}, Night);
                for (double x : {.73, 2.98, 3.6})
                    metal.box({s * x, y + (x > 3.3 ? .1 : .012), z},
                              {x > 3.3 ? .12 : .047, .023, 1.39}, Gilt);
                if (i % 2 == 1) {
                    auto c = Vec3{0, y + .024, z};
                    for (double end : {-1., 1.})
                        metal.rod(c + Vec3{s * .44, 0, 0}, c + Vec3{0, 0, end * .64}, .024, .024,
                                  Gilt, 4);
                }
                if (i % 4 == 2) {
                    auto p = Vec3{s * 3.57, y, z};
                    stone.rod(p - Up * .36, p + Up * .92, .5, .3, Night);
                    metal.rod(p + Up * .84, p + Up * 1.06, .38, .46, Gilt);
                    glow.gem(p + Up * 1.53, Up * .58, .29, White);
                    for (int k = 0; k < 4; k++) {
                        auto u = ground(k * Tau / 4);
                        metal.rod(p + Up + u * .39, p + Up * 2.22 + u * .14, .046, .022, Gilt, 5);
                    }
                    metal.ring(.34, .037, .032, Gilt, 0, Tau, 14, p + Up * 1.68, true);
                }
            }
        }
        for (double s : {-1., 1.}) {
            tower(stone, metal, glow, {s * 10.4, 0, -1.9}, 15.6, 1.32);
            tower(stone, metal, glow, {s * 15.8, 0, -6.3}, 11.0, 1.05);
            tower(stone, metal, glow, {s * 7.7, 0, 6.2}, 7.4, .8);
            for (int j = 0; j < 5; j++)
                tower(stone, metal, glow, {s * (21. + j * 6.), 0, -15. + j * 6.},
                      7 + noise(j + 12) * 10, 1.04);
            for (int j = 0; j < 2; j++) {
                const double h = j ? 11.9 : 14.25;
                auto mast = Vec3{s * (j ? 15.8 : 10.4), h, j ? -6.3 : -1.9};
                metal.rod(mast, mast + Vec3{s * 3.35, 0, 0}, .082, .046, Gilt, 8);
                auto flag = [&](double u, double v) {
                    return mast + Vec3{s * (.54 + 2.4 * u + .72 * v * v),
                                       -v * (7.45 - 1.75 * std::abs(u * 2 - 1)),
                                       .28 * std::sin(u * 8 + v * 4) * (.25 + v) + .6 * v * v};
                };
                for (int a = 0; a < 16; a++)
                    for (int b = 0; b < 32; b++) {
                        const auto p = flag(a / 16., b / 32.), q = flag((a + 1) / 16., b / 32.);
                        const auto r = flag((a + 1) / 16., (b + 1) / 32.),
                                   t = flag(a / 16., (b + 1) / 32.);
                        bool edge = a == 0 || a == 15 || b == 1 || b == 30;
                        cloth.quad(p, q, r, t, edge ? Gilt : Vec3{.37, .013, .041},
                                   p - Vec3{0, 0, 2});
                    }
                auto line = [&](double u, double v, double x, double y, double width) {
                    auto at = [&](double t) {
                        return flag(std::lerp(u, x, t), std::lerp(v, y, t)) + Vec3{0, 0, .035};
                    };
                    for (int k = 0; k < 9; k++)
                        cloth.rod(at(k / 9.), at((k + 1) / 9.), width, width, {1, .69, .21}, 5);
                };
                for (double sign : {-1., 1.}) {
                    line(.5, .13, .5 + sign * .335, .39, .048);
                    line(.5, .68, .5 + sign * .335, .39, .048);
                    line(.5, .27, .5 + sign * .135, .4, .029);
                    line(.5, .53, .5 + sign * .135, .4, .029);
                    line(.5 + sign * .15, .62, .5 + sign * .15, .76, .024);
                }
                line(.5, .48, .5, .84, .033);
                line(.24, .398, .76, .398, .024);
            }
            for (int j = 0; j < 3; j++) {
                double x = s * (5.2 + j * 1.12);
                stone.rod({x, .1, 0}, {x * .84, 5.5 - j * .8, 0}, .59, .14, Jade);
                metal.rod({x * .84, 5.5 - j * .8, 0}, {x * .68, 7.5 - j * .8, 0}, .15, 0, Gilt);
            }
        }
        for (int i = 0; i < 3; i++) {
            auto p = Up * (3.2 + .45 * i);
            stone.rod(p - Up * .18, p + Up * .23, 2.3 - .39 * i, 2.1 - .39 * i, Jade, 16);
            metal.rod(p + Up * .22, p + Up * .29, 2.19 - .39 * i, 2.19 - .39 * i, Gilt, 16);
        }
        green.gem(Up * 4.77, Up * .85, .46, White);
        floor.finish(gpu, stone, .18f, .47f);
        trim.finish(gpu, metal, .82f, .245f);
        trim.paint.emissive = {.11, .044, .007};
        lamps.finish(gpu, glow, .16f, .22f, {14, 4.1, .44});
        frame.finish(gpu, green, .2f, .23f, {.1, 4, 8});
        fabric.finish(gpu, cloth, .12f, .63f);
        buildWheel(gpu);
    }

    void buildWheel(GpuDevice& gpu) {
        Form gold, runes, brass, blue, jewel, shadow, highlight, filigree, crystal, dust, pulse;
        for (double r : {5.56, 5.82, 6.33, 6.51, 6.93})
            gold.ring(r, r == 5.82 ? .13 : .058, r == 6.33 ? .24 : .11, Gilt);
        gold.ring(6.06, .22, .09, Night);
        runes.ring(5.69, .026, .121, White);
        runes.ring(6.47, .022, .128, White);
        for (int i = 0; i < 72; i++) {
            const double a = Tau * i / 72;
            auto u = radial(a), v = radial(a + Tau / 4);
            const auto z = Vec3{0, 0, .19};
            const bool prime = i % 6 == 0;
            gold.rod(u * 5.85 + z, u * 6.3 + z, .032, .027, Gilt, 5);
            if (prime) {
                const double l = i % 18 == 0 ? 2.3 : 1.18;
                auto p = u * 6.45;
                gold.gem(p + u * (l * .53), u * l * .73, .295, Gilt);
                for (double s : {-1., 1.}) {
                    gold.rod(p + v * (s * .61), p + u * l * 1.31, .1, .012, Gilt, 6);
                    gold.rod(p + v * (s * .48), p - u * .98, .064, .019, Gilt, 6);
                }
                runes.gem(p + z * 1.73, u * .48, .154, White);
                gold.ring(.52, .055, .12, Gilt, 0, Tau, 28, p);
            } else {
                gold.rod(u * 6.4, u * (6.96 + .32 * (i % 3 == 0)), .062, .016, Gilt, 5);
                runes.rod(u * 6.51 + z, u * 6.92 + z, .031, .015, White, 4);
            }
        }
        for (int j = 0; j < 6; j++) {
            double a = j * Tau / 6;
            brass.ring(4.77, .128, .15, Gilt, a + .12, .8, 26);
            blue.ring(4.59, .042, .07, White, a + .145, .75, 24);
            brass.ring(3.83, .043, .06, Gilt, a + .04, .96, 26);
            auto p = radial(a);
            brass.gem(p * 4.68, p * .85, .24, Gilt);
            blue.gem(p * 4.68 + Vec3{0, 0, .29}, p * .42, .14, White);
            for (int k = 0; k < 6; k++) {
                Vec3 q = radial(a + .21 + k * .12);
                brass.rod(q * 4.9, q * (k % 2 ? 5.22 : 5.34), .035, .015, Gilt, 4);
            }
        }
        for (double s : {-1., 1.}) {
            const Vec3 tip = Up * (3.72 * s);
            for (int i = 0; i < 6; i++) {
                auto p = ground(Tau * i / 6 + .18);
                auto q = ground(Tau * (i + 1) / 6 + .18);
                auto c = Vec3{.022 + .05 * noise(i + 31), .24 + .41 * noise(i + 13),
                              .58 + .38 * noise(i + 10)};
                auto seam = (p + q) * .735 + Up * (.48 * s);
                auto a = p * 1.18, b = q * 1.18;
                auto apex = tip * .79;
                auto& bright = (i % 2 == 0) ? jewel : highlight;
                auto& shade = (i % 3 == 0) ? jewel : shadow;
                bright.face(apex, a, seam, c, {});
                shade.face(apex, b, seam, c, {});
                shadow.face(a, b, seam, c, {});
                filigree.rod(apex, a, .01, .027, Gilt, 5);
                filigree.rod(tip, p * 1.72, .024, .075, Gilt, 6);
                filigree.gem(p * 1.72, Up * .44, .18, Gilt);
                filigree.rod(tip, tip * .81, .14, .04, Gilt, 6);
            }
        }
        filigree.ring(2, .041, .062, Gilt, 0, Tau, 60, {}, true);
        crystal.gem({}, Up, .42, White);
        for (int i = 0; i < 390; i++) {
            double a = noise(i + 700) * Tau, r = 1.7 + noise(i + 500) * 14,
                   y = 1.2 + noise(i + 2000) * 22;
            double size = .015 + .037 * noise(i + 300);
            dust.gem(ground(a) * r + Up * y, Up * (size * 1.75), size, White);
        }
        pulse.ring(1, .005, .024, White, 0, Tau, 128, {}, true);
        disc.finish(gpu, gold, .81f, .21f, {.29, .107, .01});
        marks.finish(gpu, runes, .1f, .2f, {6.3, 2.58, .61});
        inner.finish(gpu, brass, .87f, .2f, {.24, .12, .032});
        band.finish(gpu, blue, .18f, .25f, {.05, 4.5, 6.1});
        core.finish(gpu, jewel, .52f, .11f);
        facet.finish(gpu, shadow, .58f, .14f);
        flash.finish(gpu, highlight, .26f, .12f);
        cage.finish(gpu, filigree, .85f, .23f, {.29, .139, .02});
        shard.finish(gpu, crystal, .5f, .2f, {.072, 2.4, 3.22});
        stars.finish(gpu, dust, 0, .2f, {7.2, 3.2, .65});
        wave.finish(gpu, pulse, .1f, .27f, {.24, 4.3, 6});
    }

    void draw(Renderer3D::Context& renderer, double t, double power, double phase) {
        uint64 id = 300000;
        auto show = [&](Piece& piece, Mat4 pose = Mat4::Identity()) {
            piece.paint.motionInstance = ++id;
            renderer.DrawMesh(piece.mesh, Mat4::Translate(Origin) * pose, piece.paint);
        };
        show(floor);
        show(trim);
        show(lamps);
        show(frame);
        show(fabric);
        auto center = Mat4::Translate(Axis);
        const double angle = t * .084 + phase;
        auto big = center * Mat4::RotateZ(.12 * std::sin(.3 * t) + phase * .5);
        show(disc, big);
        show(marks, big);
        auto small = center * Mat4::RotateY(.59 * std::sin(.55 * t)) * Mat4::RotateZ(-angle * 2);
        show(inner, small);
        show(band, small);
        const auto move =
            center * Mat4::Translate(Up * (.3 * std::sin(1.4 * t))) * Mat4::RotateY(angle * 3);
        const double intensity = .88 + .19 * std::sin(t * 2.) + power * 2.5;
        core.paint.emissive = Vec3{.009, .68, 1.91} * intensity;
        facet.paint.emissive = Vec3{.003, .073, .42} * intensity;
        flash.paint.emissive = Vec3{.21, 2.28, 3.8} * intensity;
        show(core, move);
        show(facet, move);
        show(flash, move);
        show(cage, move);
        for (int i = 0; i < 8; ++i) {
            double a = i * Tau / 8 + t * .21 + phase;
            const auto pos = ground(a) * (3.04 + .73 * power) +
                             Up * (1.31 * std::sin(a) + .34 * std::sin(t * 1.9 + i));
            show(shard,
                 center * Mat4::Translate(pos) * Mat4::RotateY(a) * Mat4::Scale({.39, .56, .39}));
        }
        show(stars, Mat4::RotateY(t * .08) * Mat4::Translate(Up * (.55 * std::sin(t))));
        wave.paint.emissive = Vec3{.23, 3.7, 6.1} * power;
        if (power > .001) {
            double r = 11.7 + phase * 3.6;
            show(wave, Mat4::Translate(Up * .16) * Mat4::Scale({r, 1, r}));
        }
    }
};
} // namespace Mere

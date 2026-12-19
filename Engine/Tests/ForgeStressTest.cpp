#include "ForgeTestSupport.hpp"

namespace ForgeTests {

void Endurance() {
    std::printf("[endurance] %lld frames per size, capture every %d\n", g_FramesPerSize,
                g_CaptureEvery);
    GpuDeviceConfig config;
    config.vsync = false;
    Session s(320, 240, config);
    if (!s.ok)
        return Check(false, "session for endurance");
    const uint8 checker[16] = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255};
    GpuTexture texture;
    Check(texture.Initialize(&s.gpu, 2, 2, checker, TextureFilter::Nearest), "endurance texture");

    struct Size {
        uint32 w, h;
        bool fullscreen;
    };

    const Size sizes[] = {{64, 64, false},    {320, 240, false},   {640, 480, false},
                          {1280, 720, false}, {1920, 1080, false}, {0, 0, true}};
    const uint64 total = SDL_GetTicks();
    for (const Size& size : sizes) {
        if (size.fullscreen) {
            s.window.SetFullscreen(true);
            for (int i = 0; i < 100 && !s.window.IsFullscreen(); ++i) {
                s.window.PollEvents();
                SDL_Delay(10);
            }
        } else {
            s.window.SetFullscreen(false);
            s.window.SetSize(size.w, size.h);
        }
        for (int i = 0; i < 30; ++i) {
            s.window.PollEvents();
            SDL_Delay(5);
        }
        uint32 fw = 0, fh = 0;
        s.window.GetFramebufferSize(fw, fh);
        const float W = static_cast<float>(fw), H = static_cast<float>(fh);
        const Mat4 pixels = Mat4::Orthographic(0, W, H, 0, -1, 1);
        const char* label = size.fullscreen ? "fullscreen" : "windowed";
        std::printf("  == %s %ux%u ==\n", label, fw, fh);
        long long failed = 0, captures = 0, wrong = 0;
        const uint64 start = SDL_GetTicks();
        for (long long frame = 0; frame < g_FramesPerSize; ++frame) {
            if (frame % 10000 == 0 && StopRequested())
                break;
            if (frame > 0 && frame % 50000 == 0) {
                const double secs = (SDL_GetTicks() - start) / 1000.0;
                std::printf("  %ux%u progress %lld/%lld, %.0f s, %.0f fps: failed %lld, wrong %lld "
                            "/ %lld captures\n",
                            fw, fh, frame, g_FramesPerSize, secs, frame / (secs > 0 ? secs : 1),
                            failed, wrong, captures);
            }
            s.window.PollEvents();
            float r, g, b;
            HueToRgb(static_cast<float>(std::fmod(frame * 0.0037, 1.0)), r, g, b);
            const bool capture = g_CaptureEvery > 0 && frame % g_CaptureEvery == 0;
            if (capture && !s.gpu.RequestFrameCapture()) {
                ++failed;
                continue;
            }
            const auto begun = s.gpu.BeginFrame();
            if (begun == GpuDevice::FrameStart::Skipped)
                continue;
            if (begun != GpuDevice::FrameStart::Ready) {
                if (failed++ < 5)
                    std::printf("  frame %lld: BeginFrame failed: %s\n", frame,
                                s.gpu.GetLastError().c_str());
                continue;
            }
            // Moving solid quad sweeps the top strip; textured quad bottom-left quarter; depth quad
            // centre.
            const float bw = std::max(4.f, W / 8),
                        sweep = static_cast<float>(frame % 64) / 64.f * (W - bw);
            auto moving =
                Quad(sweep, 0, sweep + bw, std::max(2.f, H / 8), 0, Vec4(1 - r, 1 - g, 1 - b, 1));
            auto textured = Quad(0, H / 2, W / 2, H, 0, Vec4(1, 1, 1, 1));
            auto depthQuad =
                Quad(W * .375f, H * .375f, W * .625f, H * .625f, .5f, Vec4(1, 1, 1, 1));
            const bool ok = s.gpu.Clear(r, g, b, 1) && s.gpu.DrawTriangles(moving, pixels) &&
                            s.gpu.DrawTriangles(textured, pixels, &texture) &&
                            s.gpu.DrawTriangles(depthQuad, pixels, nullptr, true) &&
                            s.gpu.EndFrame();
            if (!ok) {
                if (failed++ < 5)
                    std::printf("  frame %lld: frame failed: %s\n", frame,
                                s.gpu.GetLastError().c_str());
                continue;
            }
            if (!capture)
                continue;
            GpuFrameCapture c;
            if (!s.gpu.ReadFrameCapture(c)) {
                ++failed;
                continue;
            }
            ++captures;
            const int er = static_cast<int>(r * 255 + .5f), eg = static_cast<int>(g * 255 + .5f),
                      eb = static_cast<int>(b * 255 + .5f);
            auto near1 = [](int a, int e) { return a - e <= 1 && e - a <= 1; };
            auto at = [&](float x, float y, int R, int G, int B) {
                const uint32 px = std::min(fw - 1, static_cast<uint32>(x)),
                             py = std::min(fh - 1, static_cast<uint32>(y));
                const uint8* p = Pixel(c, px, py);
                return near1(p[0], R) && near1(p[1], G) && near1(p[2], B);
            };
            const bool good =
                c.width == fw && c.height == fh &&
                at(W * .875f, H * .375f, er, eg, eb) && // background
                at(sweep + bw / 2, std::max(1.f, H / 16), 255 - er, 255 - eg, 255 - eb) && // moving
                at(W / 8, H * 5 / 8, 255, 0, 0) &&
                at(W * 3 / 8, H * 7 / 8, 255, 255, 255) && // texture
                at(W / 2, H / 2, 255, 255, 255);           // depth quad
            if (!good && wrong++ < 5) {
                const uint8* bg = Pixel(c, std::min(fw - 1, static_cast<uint32>(W * .875f)),
                                        std::min(fh - 1, static_cast<uint32>(H * .375f)));
                std::printf(
                    "  frame %lld: capture %ux%u wrong (background %u,%u,%u expected %d,%d,%d)\n",
                    frame, c.width, c.height, bg[0], bg[1], bg[2], er, eg, eb);
            }
        }
        const double secs = (SDL_GetTicks() - start) / 1000.0;
        std::printf("  RESULT %s %ux%u: %lld frames in %.0f s (%.0f fps), %lld captures checked, "
                    "%lld wrong, %lld failed\n",
                    label, fw, fh, g_FramesPerSize, secs, g_FramesPerSize / (secs > 0 ? secs : 1),
                    captures, wrong, failed);
        Check(failed == 0, "endurance: no failed frames");
        Check(wrong == 0, "endurance: every checked capture correct");
        Check(s.gpu.GetStatus() == GpuStatus::Ready, "endurance: device ready");
    }
    s.window.SetFullscreen(false);
    std::printf("  endurance total %.1f min\n", (SDL_GetTicks() - total) / 60000.0);
}

// ---------------------------------------------------------------------------------------
// Stress scenes: realistic loads with geometric checks (positions / occlusion), not just colours.

// "HH:MM" (local time, today or tomorrow) -> seconds from now.
int g_ParticleCount = 50000;
bool g_QuietScenes = false;

struct Rng {
    uint32 state;

    explicit Rng(uint32 seed) : state(seed ? seed : 1) {}

    uint32 Next() {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return state;
    }

    float Unit() {
        return (Next() & 0xFFFFFF) / float(0x1000000);
    }
};

struct SceneStats {
    long long frames = 0, failed = 0, checks = 0, wrong = 0;
    double seconds = 0;
};

std::map<std::string, SceneStats> g_SceneTotals;

void Report(const char* name, const SceneStats& st) {
    if (g_QuietScenes) {
        auto& total = g_SceneTotals[name];
        total.frames += st.frames, total.failed += st.failed, total.checks += st.checks,
            total.wrong += st.wrong;
        total.seconds += st.seconds;
        if (st.failed || st.wrong)
            std::printf("  %s segment: %lld wrong, %lld failed\n", name, st.wrong, st.failed);
        Check(st.failed == 0 && st.wrong == 0, "stress scene segment");
        return;
    }
    std::printf("  RESULT %-10s %lld frames, %.1f s (%.0f fps), %lld pixel checks, %lld wrong, "
                "%lld failed frames\n",
                name, st.frames, st.seconds, st.frames / (st.seconds > 0 ? st.seconds : 1),
                st.checks, st.wrong, st.failed);
    Check(st.failed == 0, "stress scene: no failed frames");
    Check(st.wrong == 0, "stress scene: geometry checks correct");
}

template <class Draw, class Verify>
SceneStats RunScene(Session& s, const char* name, Draw&& draw, Verify&& verify) {
    SceneStats st;
    const uint64 start = SDL_GetTicks();
    for (long long frame = 0; frame < g_SceneFrames; ++frame) {
        s.window.PollEvents();
        const bool capture = frame % 50 == 0;
        if (capture)
            s.gpu.RequestFrameCapture();
        const auto begun = s.gpu.BeginFrame();
        if (begun == GpuDevice::FrameStart::Skipped)
            continue;
        if (begun != GpuDevice::FrameStart::Ready || !draw(frame) || !s.gpu.EndFrame()) {
            if (st.failed++ < 5)
                std::printf("  %s frame %lld failed: %s\n", name, frame,
                            s.gpu.GetLastError().c_str());
            continue;
        }
        ++st.frames;
        if (capture) {
            GpuFrameCapture c;
            if (!s.gpu.ReadFrameCapture(c)) {
                ++st.failed;
                continue;
            }
            verify(frame, c, st);
        }
        if (!g_QuietScenes && frame > 0 && frame % 1000 == 0)
            std::printf("  %s progress %lld/%lld, wrong %lld, failed %lld\n", name, frame,
                        g_SceneFrames, st.wrong, st.failed);
    }
    st.seconds = (SDL_GetTicks() - start) / 1000.0;
    return st;
}

bool ColourNear(const uint8* p, int r, int g, int b, int tol = 2) {
    return std::abs(p[0] - r) <= tol && std::abs(p[1] - g) <= tol && std::abs(p[2] - b) <= tol;
}

void ParticleStorm(Session& s, uint32 W, uint32 H) {
    // 50 000 rotating particles (6x6), each with its own velocity, wrapped inside the window,
    // drawn in 10 batches. Checked: the centre pixel of 32 random particles is white.
    const int count = g_ParticleCount;
    std::vector<float> px(count), py(count), vx(count), vy(count), spin(count);
    Rng rng(1234);
    for (int i = 0; i < count; ++i) {
        px[i] = rng.Unit() * W, py[i] = rng.Unit() * H;
        vx[i] = (rng.Unit() - .5f) * 8, vy[i] = (rng.Unit() - .5f) * 8,
        spin[i] = (rng.Unit() - .5f) * .3f;
    }
    const float spanX = W - 8.f, spanY = H - 8.f;
    auto position = [&](int i, long long frame, float& x, float& y) {
        x = 4 + std::fmod(std::fmod(px[i] + vx[i] * frame, spanX) + spanX, spanX);
        y = 4 + std::fmod(std::fmod(py[i] + vy[i] * frame, spanY) + spanY, spanY);
    };
    const Mat4 pixels = Mat4::Orthographic(0, float(W), float(H), 0, -1, 1);
    std::vector<RenderVertex> batch;
    auto st = RunScene(
        s, "particles",
        [&](long long frame) {
            bool ok = s.gpu.Clear(0, 0, .15f, 1);
            for (int b = 0; b < 10 && ok; ++b) {
                batch.clear();
                for (int i = b * count / 10; i < (b + 1) * count / 10; ++i) {
                    float x, y;
                    position(i, frame, x, y);
                    PushQuad(batch, x, y, 3, spin[i] * frame, Vec4(1, 1, 1, 1));
                }
                ok = s.gpu.DrawTriangles(batch, pixels);
            }
            return ok;
        },
        [&](long long frame, const GpuFrameCapture& c, SceneStats& st) {
            Rng pick(uint32(frame) + 7);
            for (int k = 0; k < 32; ++k) {
                const int i = int(pick.Next() % count);
                float x, y;
                position(i, frame, x, y);
                ++st.checks;
                if (!ColourNear(Pixel(c, uint32(x), uint32(y)), 255, 255, 255) && st.wrong++ < 5)
                    std::printf("  particles frame %lld: particle %d at (%.1f,%.1f) not drawn\n",
                                frame, i, x, y);
            }
        });
    Report("particles", st);
}

void TilemapScroll(Session& s, uint32 W, uint32 H) {
    // 256x256 tile map (32 px tiles) scrolling diagonally; tiles come from a 4x4 atlas
    // (16 solid colours). One draw call per visible row. Checked: 48 points per capture
    // land on the colour of the tile the scroll offset puts there.
    const int mapSize = 256, tile = 32;
    uint8 palette[16][3];
    for (int i = 0; i < 16; ++i) {
        palette[i][0] = uint8((i & 1) * 200 + 30), palette[i][1] = uint8(((i >> 1) & 1) * 200 + 30);
        palette[i][2] = uint8(((i >> 2) & 1) * 200 + 30 + ((i >> 3) & 1) * 20);
    }
    std::vector<uint8> atlas(64 * 64 * 4);
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 64; ++x) {
            const int t = (y / 16) * 4 + x / 16;
            uint8* p = &atlas[(y * 64 + x) * 4];
            p[0] = palette[t][0], p[1] = palette[t][1], p[2] = palette[t][2], p[3] = 255;
        }
    GpuTexture texture;
    if (!texture.Initialize(&s.gpu, 64, 64, atlas.data(), TextureFilter::Nearest))
        return Check(false, "tile atlas");
    std::vector<uint8> map(mapSize * mapSize);
    Rng rng(99);
    for (auto& t : map)
        t = uint8(rng.Next() % 16);
    const int world = mapSize * tile;
    auto scroll = [&](long long frame, int& sx, int& sy) {
        sx = int((frame * 3) % world), sy = int((frame * 2) % world);
    };
    const Mat4 pixels = Mat4::Orthographic(0, float(W), float(H), 0, -1, 1);
    std::vector<RenderVertex> row;
    auto st = RunScene(
        s, "tilemap",
        [&](long long frame) {
            int sx, sy;
            scroll(frame, sx, sy);
            bool ok = s.gpu.Clear(0, 0, 0, 1);
            for (int ty = sy / tile; ty * tile - sy < int(H) && ok; ++ty) {
                row.clear();
                for (int tx = sx / tile; tx * tile - sx < int(W); ++tx) {
                    const int t = map[(ty % mapSize) * mapSize + (tx % mapSize)];
                    const float u0 = ((t % 4) * 16 + .5f) / 64, v0 = ((t / 4) * 16 + .5f) / 64;
                    const float u1 = u0 + 15.f / 64, v1 = v0 + 15.f / 64;
                    const float x0 = float(tx * tile - sx), y0 = float(ty * tile - sy);
                    auto q =
                        Quad(x0, y0, x0 + tile, y0 + tile, 0, Vec4(1, 1, 1, 1), u0, v0, u1, v1);
                    row.insert(row.end(), q.begin(), q.end());
                }
                ok = s.gpu.DrawTriangles(row, pixels, &texture);
            }
            return ok;
        },
        [&](long long frame, const GpuFrameCapture& c, SceneStats& st) {
            int sx, sy;
            scroll(frame, sx, sy);
            Rng pick(uint32(frame) * 31 + 1);
            for (int k = 0; k < 48; ++k) {
                const uint32 x = pick.Next() % W, y = pick.Next() % H;
                const int wx = int(x) + sx, wy = int(y) + sy;
                if (wx % tile < 3 || wx % tile > tile - 4 || wy % tile < 3 || wy % tile > tile - 4)
                    continue; // tile borders are not interesting
                const int t = map[((wy / tile) % mapSize) * mapSize + ((wx / tile) % mapSize)];
                ++st.checks;
                if (!ColourNear(Pixel(c, x, y), palette[t][0], palette[t][1], palette[t][2]) &&
                    st.wrong++ < 5) {
                    const uint8* p = Pixel(c, x, y);
                    std::printf(
                        "  tilemap frame %lld: (%u,%u)=(%u,%u,%u) expected tile %d (%u,%u,%u)\n",
                        frame, x, y, p[0], p[1], p[2], t, palette[t][0], palette[t][1],
                        palette[t][2]);
                }
            }
        });
    Report("tilemap", st);
}

Vec3 TransformPoint(const Mat4& m, const Vec3& v) {
    const double* e = m.elements;
    return Vec3(e[0] * v.x + e[4] * v.y + e[8] * v.z + e[12],
                e[1] * v.x + e[5] * v.y + e[9] * v.z + e[13],
                e[2] * v.x + e[6] * v.y + e[10] * v.z + e[14]);
}

void CubeField(Session& s, uint32 W, uint32 H) {
    // 600 rotating cubes (10x10x6 grid behind) plus a magenta "hero" cube in front of the
    // camera; all depth tested, faces in solid colours. Checked: the hero always occludes
    // the field at the screen centre, and the field shows many different colours.
    const Mat4 view = Mat4::LookAt(Vec3(0, 0, 6), Vec3(0, 0, 0), Vec3(0, 1, 0));
    const Mat4 proj = Mat4::Perspective(1.0f, float(W) / float(H), 0.1f, 100.0f);
    const Mat4 viewProjection = proj * view;
    const Vec3 corners[8] = {{-1, -1, -1}, {1, -1, -1}, {1, 1, -1}, {-1, 1, -1},
                             {-1, -1, 1},  {1, -1, 1},  {1, 1, 1},  {-1, 1, 1}};
    const int faces[6][4] = {{0, 1, 2, 3}, {4, 5, 6, 7}, {0, 1, 5, 4},
                             {2, 3, 7, 6}, {0, 3, 7, 4}, {1, 2, 6, 5}};
    std::vector<RenderVertex> verts;
    auto cube = [&](const Mat4& model, Vec4 colour) {
        for (const auto& f : faces) {
            Vec3 p[4];
            for (int k = 0; k < 4; ++k)
                p[k] = TransformPoint(model, corners[f[k]]);
            const int order[6] = {0, 1, 2, 0, 2, 3};
            for (int k : order) {
                RenderVertex v{};
                v.position = p[k];
                v.color = colour;
                v.uv = Vec2(.5f, .5f);
                verts.push_back(v);
            }
        }
    };
    auto st = RunScene(
        s, "cubes",
        [&](long long frame) {
            verts.clear();
            const float t = frame * .02f;
            int index = 0;
            for (int z = 0; z < 6; ++z)
                for (int y = 0; y < 10; ++y)
                    for (int x = 0; x < 10; ++x, ++index) {
                        const Mat4 model =
                            Mat4::Translate(
                                Vec3((x - 4.5f) * 1.2f, (y - 4.5f) * 1.2f, -3.f - z * 2.f)) *
                            Mat4::RotateY(t + index * .1f) * Mat4::RotateX(t * .7f + index * .05f) *
                            Mat4::Scale(Vec3(.4f, .4f, .4f));
                        cube(model, Vec4(((index * 37) % 200 + 40) / 255.f,
                                         ((index * 91) % 200 + 40) / 255.f,
                                         ((index * 53) % 200 + 40) / 255.f, 1));
                    }
            cube(Mat4::Translate(Vec3(0, 0, 2.5f)) * Mat4::RotateY(t * 2) * Mat4::RotateX(t) *
                     Mat4::Scale(Vec3(.6f, .6f, .6f)),
                 Vec4(1, 0, 1, 1));
            return s.gpu.Clear(.05f, .05f, .05f, 1) &&
                   s.gpu.DrawTriangles(verts, viewProjection, nullptr, true);
        },
        [&](long long frame, const GpuFrameCapture& c, SceneStats& st) {
            ++st.checks;
            if (!ColourNear(Pixel(c, W / 2, H / 2), 255, 0, 255) && st.wrong++ < 5) {
                const uint8* p = Pixel(c, W / 2, H / 2);
                std::printf(
                    "  cubes frame %lld: centre (%u,%u,%u), hero cube should hide the field\n",
                    frame, p[0], p[1], p[2]);
            }
            int distinct = 0;
            uint32 seen[64] = {};
            for (uint32 y = 0; y < H && distinct < 64; y += 7)
                for (uint32 x = 0; x < W && distinct < 64; x += 7) {
                    const uint8* p = Pixel(c, x, y);
                    const uint32 key = (p[0] << 16) | (p[1] << 8) | p[2];
                    bool known = false;
                    for (int i = 0; i < distinct; ++i)
                        known |= seen[i] == key;
                    if (!known)
                        seen[distinct++] = key;
                }
            ++st.checks;
            if (distinct < 20 && st.wrong++ < 5)
                std::printf("  cubes frame %lld: only %d colours visible\n", frame, distinct);
        });
    Report("cubes", st);
}

void TextureStreaming(Session& s, uint32 W, uint32 H) {
    // Every frame: 4 new 64x64 textures with frame-dependent colours, drawn into the four
    // quadrants, released right after the frame (still in flight). Checked: quadrant colours.
    const Mat4 pixels = Mat4::Orthographic(0, float(W), float(H), 0, -1, 1);
    auto colour = [](long long frame, int q, int ch) {
        return int((frame * (7 + q * 3) + ch * 85 + q * 50) % 256);
    };
    std::vector<uint8> pixelsData(64 * 64 * 4);
    auto st = RunScene(
        s, "streaming",
        [&](long long frame) {
            GpuTexture textures[4];
            bool ok = s.gpu.Clear(0, 0, 0, 1);
            for (int q = 0; q < 4 && ok; ++q) {
                for (size_t i = 0; i < pixelsData.size(); i += 4) {
                    pixelsData[i] = uint8(colour(frame, q, 0)),
                    pixelsData[i + 1] = uint8(colour(frame, q, 1));
                    pixelsData[i + 2] = uint8(colour(frame, q, 2)), pixelsData[i + 3] = 255;
                }
                ok = textures[q].Initialize(&s.gpu, 64, 64, pixelsData.data(),
                                            TextureFilter::Nearest);
                const float x0 = (q % 2) * W / 2.f, y0 = (q / 2) * H / 2.f;
                auto quad = Quad(x0, y0, x0 + W / 2.f, y0 + H / 2.f, 0, Vec4(1, 1, 1, 1));
                ok = ok && s.gpu.DrawTriangles(quad, pixels, &textures[q]);
            }
            return ok; // textures released here, before EndFrame: the backend must keep them alive
        },
        [&](long long frame, const GpuFrameCapture& c, SceneStats& st) {
            for (int q = 0; q < 4; ++q) {
                const uint32 x = (q % 2) * W / 2 + W / 4, y = (q / 2) * H / 2 + H / 4;
                ++st.checks;
                if (!ColourNear(Pixel(c, x, y), colour(frame, q, 0), colour(frame, q, 1),
                                colour(frame, q, 2)) &&
                    st.wrong++ < 5)
                    std::printf("  streaming frame %lld quadrant %d wrong\n", frame, q);
            }
        });
    Report("streaming", st);
    Check(s.gpu.WaitIdle(), "streaming idle");
    for (int i = 0; i < 4; ++i)
        Begin(s.window, s.gpu) && s.gpu.Clear(0, 0, 0, 1) && s.gpu.EndFrame();
    s.gpu.WaitIdle();
    Check(s.gpu.GetMemoryStats().liveTextures == 0, "streaming leaves no live textures");
}

void Limits() {
    std::printf("[limits]\n");
    GpuDeviceConfig config;
    config.vsync = false;
    config.maxFrameVertexBytes = 8ull << 20;
    Session s(256, 256, config);
    if (!s.ok)
        return Check(false, "session for limits");
    const Mat4 pixels = Mat4::Orthographic(0, 256, 256, 0, -1, 1);
    auto tiny = Quad(0, 0, 1, 1, 0, Vec4(1, 1, 1, 1));
    // Draw-call limit per frame.
    Check(Begin(s.window, s.gpu) && s.gpu.Clear(0, 0, 0, 1), "frame for draw limit");
    int accepted = 0;
    while (accepted < 20000 && s.gpu.DrawTriangles(tiny, pixels))
        ++accepted;
    std::printf("  draws accepted in one frame: %d (%s)\n", accepted, s.gpu.GetLastError().c_str());
    Check(accepted == 16384, "draw-call limit is exactly 16384");
    Check(s.gpu.EndFrame() && s.gpu.GetStatus() == GpuStatus::Ready,
          "frame after draw limit completes");
    // Vertex bytes per frame (8 MiB configured).
    std::vector<RenderVertex> big(6 * 30000); // ~8.6 MB
    for (size_t i = 0; i < big.size(); ++i)
        big[i] = tiny[i % 6];
    Check(Begin(s.window, s.gpu) && s.gpu.Clear(0, 0, 0, 1), "frame for vertex limit");
    Check(!s.gpu.DrawTriangles(big, pixels), "draw above maxFrameVertexBytes rejected");
    std::printf("  vertex limit: %s\n", s.gpu.GetLastError().c_str());
    std::vector<RenderVertex> fits(big.begin(), big.begin() + 6 * 25000); // ~7.2 MB
    Check(s.gpu.DrawTriangles(fits, pixels), "draw below maxFrameVertexBytes accepted");
    Check(s.gpu.EndFrame(), "frame after vertex limit");
    // Texture count.
    std::vector<GpuTexture> many(4200);
    const uint8 px[4] = {1, 2, 3, 255};
    int created = 0;
    for (auto& t : many) {
        if (!t.Initialize(&s.gpu, 1, 1, px))
            break;
        ++created;
    }
    std::printf("  textures created before refusal: %d (%s)\n", created,
                s.gpu.GetLastError().c_str());
    Check(created == 4095, "texture limit (4096 slots, one used by the white texture)");
    many.clear();
    for (int i = 0; i < 4; ++i)
        Begin(s.window, s.gpu) && s.gpu.Clear(0, 0, 0, 1) && s.gpu.EndFrame();
    s.gpu.WaitIdle();
    GpuTexture again;
    Check(again.Initialize(&s.gpu, 1, 1, px), "textures available again after release");
    again.Release();
    // Big and invalid textures.
    // Large textures: every 16th texel row/column carries its coordinates so we can see which
    // part of the upload arrived. Drawn 1:1 (a 256x256 window onto the texture) at several offsets.
    GpuFrameCapture c;
    for (uint32 size : {1024u, 2048u, 4096u, 8192u}) {
        std::vector<uint8> data(size_t(size) * size * 4);
        for (uint32 y = 0; y < size; ++y)
            for (uint32 x = 0; x < size; ++x) {
                uint8* p = &data[(size_t(y) * size + x) * 4];
                p[0] = uint8(x * 255 / (size - 1)), p[1] = uint8(y * 255 / (size - 1)), p[2] = 200,
                p[3] = 255;
            }
        GpuTexture large;
        const bool created =
            large.Initialize(&s.gpu, size, size, data.data(), TextureFilter::Nearest);
        Check(created, "large texture created");
        int bad = 0;
        for (uint32 oy : {0u, size / 2, size - 256})
            for (uint32 ox : {0u, size / 2, size - 256}) {
                // Map texels [ox, ox+256) x [oy, oy+256) onto the 256x256 window exactly.
                const float u0 = ox / float(size), v0 = oy / float(size),
                            u1 = (ox + 256) / float(size), v1 = (oy + 256) / float(size);
                const bool ok =
                    created && CaptureFrame(s, c, [&] {
                        auto q = Quad(0, 0, 256, 256, 0, Vec4(1, 1, 1, 1), u0, v0, u1, v1);
                        return s.gpu.Clear(0, 0, 0, 1) && s.gpu.DrawTriangles(q, pixels, &large);
                    });
                for (uint32 py : {5u, 128u, 250u})
                    for (uint32 px2 : {5u, 128u, 250u}) {
                        const uint32 tx = ox + px2, ty = oy + py;
                        const uint8* e = &data[(size_t(ty) * size + tx) * 4];
                        if (!ok || !ColourNear(Pixel(c, px2, py), e[0], e[1], e[2], 1)) {
                            if (bad++ < 3)
                                std::printf(
                                    "  %u^2 texel (%u,%u): got (%u,%u,%u) expected (%u,%u,%u)\n",
                                    size, tx, ty, ok ? Pixel(c, px2, py)[0] : 0,
                                    ok ? Pixel(c, px2, py)[1] : 0, ok ? Pixel(c, px2, py)[2] : 0,
                                    e[0], e[1], e[2]);
                        }
                    }
            }
        std::printf("  %ux%u texture: %d wrong texels of 81\n", size, size, bad);
        Check(bad == 0, "large texture uploaded completely");
    }
    GpuTexture invalid;
    Check(!invalid.Initialize(&s.gpu, 16385, 4, nullptr), "16385-wide texture rejected");
    Check(!invalid.Initialize(&s.gpu, 0, 4, nullptr), "zero-size texture rejected");
    Check(s.gpu.GetStatus() == GpuStatus::Ready, "device ready after limits");
}

void TransitionStorm(Session& s) {
    // Random mix of resize, fullscreen toggle, minimize/restore, vsync toggle and captured
    // frames. Every capture must match the window size and the drawn pattern.
    Rng rng(4242);
    long long ops = 0, captures = 0, wrong = 0, failed = 0;
    const long long total = g_SceneFrames;
    for (long long i = 0; i < total; ++i) {
        const uint32 op = rng.Next() % 10;
        if (op == 0) {
            s.window.SetFullscreen(!s.window.IsFullscreen());
        } else if (op == 1) {
            SDL_MinimizeWindow(s.window.GetNativeHandle());
            for (int k = 0; k < 50 && !s.window.IsMinimized(); ++k) {
                s.window.PollEvents();
                SDL_Delay(5);
            }
            // While minimized the backend must skip frames, never fail them.
            if (s.window.IsMinimized() && s.gpu.BeginFrame() != GpuDevice::FrameStart::Skipped)
                ++failed;
            SDL_RestoreWindow(s.window.GetNativeHandle());
            // Restoring is asynchronous (and slow for fullscreen windows): wait for it.
            for (int k = 0; k < 200 && s.window.IsMinimized(); ++k) {
                s.window.PollEvents();
                SDL_Delay(5);
            }
            if (s.window.IsMinimized()) {
                std::printf(
                    "  storm: window manager did not restore the window; leaving fullscreen\n");
                s.window.SetFullscreen(false);
                SDL_RestoreWindow(s.window.GetNativeHandle());
                for (int k = 0; k < 200 && s.window.IsMinimized(); ++k) {
                    s.window.PollEvents();
                    SDL_Delay(5);
                }
            }
        } else if (op == 2) {
            if (!s.gpu.SetVSync(rng.Next() % 2 == 0))
                ++failed;
        } else if (op <= 5 && !s.window.IsFullscreen()) {
            s.window.SetSize(64 + rng.Next() % 1800, 48 + rng.Next() % 1000);
        }
        for (int k = 0; k < 3; ++k)
            s.window.PollEvents();
        ++ops;
        uint32 fw = 0, fh = 0;
        s.window.GetFramebufferSize(fw, fh);
        if (fw < 8 || fh < 8)
            continue;
        if (i % 5 == 0) {
            if (PatternOk(s, fw, fh, "storm"))
                ++captures;
            else if (++wrong > 5)
                break;
        } else if (!(Begin(s.window, s.gpu) && s.gpu.Clear(.2f, .2f, .2f, 1) && s.gpu.EndFrame())) {
            ++failed;
        }
    }
    s.window.SetFullscreen(false);
    s.gpu.SetVSync(false);
    std::printf(
        "  RESULT storm      %lld operations, %lld captured patterns ok, %lld wrong, %lld failed\n",
        ops, captures, wrong, failed);
    Check(wrong == 0 && failed == 0, "transition storm");
    Check(s.gpu.GetStatus() == GpuStatus::Ready, "device ready after storm");
}

// Mixed scenes per window size: particles (10k), tile map, cube field and texture streaming
// rotate in segments until g_FramesPerSize frames were rendered at each size.
void Mix() {
    std::printf("[mix] %lld frames per size\n", g_FramesPerSize);
    GpuDeviceConfig config;
    config.vsync = false;
    Session s(640, 480, config);
    if (!s.ok)
        return Check(false, "session for mix");
    g_QuietScenes = true;
    g_ParticleCount = 10000;
    g_SceneFrames = 1000;

    struct Size {
        uint32 w, h;
        bool fullscreen;
    };

    // Small to large: 21 steps from 160x90 to 1920x1080 (16:9), then fullscreen. The total
    // frame budget (g_FramesPerSize * 1 when --total is used) is split evenly across the steps.
    std::vector<Size> sizes;
    for (uint32 w = 160; w <= 1920; w += 88)
        sizes.push_back({w, w * 9 / 16, false});
    sizes.push_back({0, 0, true});
    if (g_TotalFrames > 0)
        g_FramesPerSize = std::max<long long>(4 * g_SceneFrames,
                                              g_TotalFrames / static_cast<long long>(sizes.size()));
    const double slot = g_RunSeconds > 0 ? g_RunSeconds / sizes.size() : 0;
    if (slot > 0)
        std::printf("  %zu sizes, %.0f s each (%.1f min in total)\n", sizes.size(), slot,
                    g_RunSeconds / 60);
    else
        std::printf("  %zu sizes, %lld frames each\n", sizes.size(), g_FramesPerSize);
    const uint64 begin = SDL_GetTicks();
    for (const Size& size : sizes) {
        if (StopRequested())
            break;
        if (size.fullscreen) {
            s.window.SetFullscreen(true);
            for (int i = 0; i < 100 && !s.window.IsFullscreen(); ++i) {
                s.window.PollEvents();
                SDL_Delay(10);
            }
        } else {
            s.window.SetFullscreen(false);
            s.window.SetSize(size.w, size.h);
        }
        for (int i = 0; i < 30; ++i) {
            s.window.PollEvents();
            SDL_Delay(5);
        }
        uint32 W = 0, H = 0;
        s.window.GetFramebufferSize(W, H);
        std::printf("  == %s %ux%u ==\n", size.fullscreen ? "fullscreen" : "windowed", W, H);
        g_SceneTotals.clear();
        const uint64 start = SDL_GetTicks();
        long long done = 0, nextReport = 20000;
        const long long grand = 0;
        (void)grand;
        auto more = [&] {
            if (slot > 0)
                return (SDL_GetTicks() - start) / 1000.0 < slot;
            return done < g_FramesPerSize;
        };
        while (more() && !StopRequested()) {
            ParticleStorm(s, W, H);
            TilemapScroll(s, W, H);
            CubeField(s, W, H);
            TextureStreaming(s, W, H);
            done += 4 * g_SceneFrames;
            if (done >= nextReport) {
                nextReport += 20000;
                long long wrong = 0, failed = 0, checks = 0;
                for (const auto& [name, st] : g_SceneTotals)
                    wrong += st.wrong, failed += st.failed, checks += st.checks;
                const double secs = (SDL_GetTicks() - start) / 1000.0;
                std::printf("  %ux%u progress %lld/%lld frames, %.0f s, %.0f fps: %lld checks, "
                            "%lld wrong, %lld failed\n",
                            W, H, done, g_FramesPerSize, secs, done / (secs > 0 ? secs : 1), checks,
                            wrong, failed);
            }
        }
        for (const auto& [name, st] : g_SceneTotals)
            std::printf("  RESULT %ux%u %-10s %lld frames, %.0f s (%.0f fps), %lld checks, %lld "
                        "wrong, %lld failed\n",
                        W, H, name.c_str(), st.frames, st.seconds,
                        st.frames / (st.seconds > 0 ? st.seconds : 1), st.checks, st.wrong,
                        st.failed);
    }
    s.window.SetFullscreen(false);
    g_QuietScenes = false;
    std::printf("  mix total %.1f min%s\n", (SDL_GetTicks() - begin) / 60000.0,
                StopRequested() ? " (stopped early)" : "");
}

// Grow: the window gets bigger every second (160x90 -> 1920x1080 in 80 px steps, then 3 s
// fullscreen, then starts small again) until the deadline, while every frame renders all
// scenes at once: scrolling tile map, 20 000 rotating particles, 300 rotating cubes plus a
// hero cube (depth tested), rotating textured sprites and 4 freshly streamed textures.
void Grow() {
    std::printf("[grow] until deadline (%.0f s): %d particles, %d cubes, %d sprites, %d overdraw "
                "layers, speed x%.0f\n",
                g_RunSeconds, g_GrowParticles, g_GrowCubeLayers * 100, g_GrowSprites,
                g_GrowOverdraw, g_GrowSpeed);
    GpuDeviceConfig config;
    config.vsync = false;
    config.maxFrameVertexBytes = 512ull << 20;
    Session s(160, 90, config);
    if (!s.ok)
        return Check(false, "session for grow");
    // Tile atlas: 16 solid colours.
    uint8 palette[16][3];
    for (int i = 0; i < 16; ++i) {
        palette[i][0] = uint8((i & 1) * 160 + 40), palette[i][1] = uint8(((i >> 1) & 1) * 160 + 40);
        palette[i][2] = uint8(((i >> 2) & 1) * 160 + 40 + ((i >> 3) & 1) * 30);
    }
    std::vector<uint8> atlasData(64 * 64 * 4);
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 64; ++x) {
            const int t = (y / 16) * 4 + x / 16;
            uint8* p = &atlasData[(y * 64 + x) * 4];
            p[0] = palette[t][0], p[1] = palette[t][1], p[2] = palette[t][2], p[3] = 255;
        }
    GpuTexture atlas, sprite;
    const uint8 checker[16] = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255};
    if (!atlas.Initialize(&s.gpu, 64, 64, atlasData.data(), TextureFilter::Nearest) ||
        !sprite.Initialize(&s.gpu, 2, 2, checker, TextureFilter::Nearest))
        return Check(false, "grow textures");
    std::vector<uint8> map(128 * 128);
    Rng rng(7);
    for (auto& t : map)
        t = uint8(rng.Next() % 16);
    const int particles = g_GrowParticles;
    std::vector<float> px(particles), py(particles), vx(particles), vy(particles), spin(particles);
    for (int i = 0; i < particles; ++i) {
        px[i] = rng.Unit(), py[i] = rng.Unit();
        vx[i] = (rng.Unit() - .5f) * .004f * g_GrowSpeed,
        vy[i] = (rng.Unit() - .5f) * .004f * g_GrowSpeed;
        spin[i] = (rng.Unit() - .5f) * .3f * g_GrowSpeed;
    }
    const Vec3 corners[8] = {{-1, -1, -1}, {1, -1, -1}, {1, 1, -1}, {-1, 1, -1},
                             {-1, -1, 1},  {1, -1, 1},  {1, 1, 1},  {-1, 1, 1}};
    const int faces[6][4] = {{0, 1, 2, 3}, {4, 5, 6, 7}, {0, 1, 5, 4},
                             {2, 3, 7, 6}, {0, 3, 7, 4}, {1, 2, 6, 5}};
    std::vector<RenderVertex> tiles, dots, cubes, sprites, overdraw;
    std::vector<uint8> stream(32 * 32 * 4);
    auto addCube = [&](const Mat4& model, Vec4 colour) {
        for (const auto& f : faces) {
            Vec3 q[4];
            for (int k = 0; k < 4; ++k)
                q[k] = TransformPoint(model, corners[f[k]]);
            for (int k : {0, 1, 2, 0, 2, 3}) {
                RenderVertex v{};
                v.position = q[k], v.color = colour, v.uv = Vec2(.5f, .5f);
                cubes.push_back(v);
            }
        }
    };
    auto streamColour = [](long long frame, int q, int ch) {
        return int((frame * (5 + q * 3) + ch * 85 + q * 60) % 256);
    };

    // Size schedule.
    std::vector<std::pair<uint32, uint32>> sizes;
    for (uint32 w = 160; w <= 1920; w += 80)
        sizes.push_back({w, w * 9 / 16});
    const int fullscreenSeconds = 3;
    const uint64 begin = SDL_GetTicks();
    long long frame = 0, failed = 0, checks = 0, wrong = 0, cycles = 0, sizeChanges = 0;
    size_t step = 0;
    int fullLeft = 0;
    long long spawnFrame = 0;
    uint64 nextStep = begin;
    uint64 stepFrames = 0, stepStart = begin;
    uint32 W = 0, H = 0;
    while ((SDL_GetTicks() - begin) / 1000.0 < g_RunSeconds && !StopRequested()) {
        const uint64 now = SDL_GetTicks();
        if (now >= nextStep) {
            if (W && stepFrames)
                std::printf("  %4ux%-4u %s: %llu frames in %.1f s (%.0f fps), checks %lld, wrong "
                            "%lld, failed %lld\n",
                            W, H, s.window.IsFullscreen() ? "full" : "win ",
                            static_cast<unsigned long long>(stepFrames), (now - stepStart) / 1000.0,
                            stepFrames * 1000.0 / std::max<uint64>(1, now - stepStart), checks,
                            wrong, failed);
            nextStep = now + static_cast<uint64>(g_GrowStepMs);
            stepFrames = 0, stepStart = now;
            ++sizeChanges;
            if (fullLeft > 0) {
                if (--fullLeft == 0) {
                    s.window.SetFullscreen(false);
                    step = 0;
                    ++cycles;
                    spawnFrame = frame; // objects are created again from zero every cycle
                }
            } else if (step < sizes.size()) {
                s.window.SetSize(sizes[step].first, sizes[step].second);
                ++step;
            } else {
                s.window.SetFullscreen(true);
                fullLeft = fullscreenSeconds;
            }
            if (!s.window.IsFullscreen() && fullLeft == 0 && step > 0)
                s.window.SetSize(sizes[step - 1].first, sizes[step - 1].second);
        }
        s.window.PollEvents();
        s.window.GetFramebufferSize(W, H);
        if (W < 16 || H < 16)
            continue;
        const float fw = float(W), fh = float(H);
        const Mat4 pixels = Mat4::Orthographic(0, fw, fh, 0, -1, 1);
        // Tile map scrolling (32 px tiles).
        tiles.clear();
        const int tile = 32, sx = int((frame * 3) % (128 * tile)),
                  sy = int((frame * 2) % (128 * tile));
        for (int ty = sy / tile; ty * tile - sy < int(H); ++ty)
            for (int tx = sx / tile; tx * tile - sx < int(W); ++tx) {
                const int t = map[(ty % 128) * 128 + (tx % 128)];
                const float u0 = ((t % 4) * 16 + .5f) / 64, v0 = ((t / 4) * 16 + .5f) / 64;
                const float x0 = float(tx * tile - sx), y0 = float(ty * tile - sy);
                auto q = Quad(x0, y0, x0 + tile, y0 + tile, 0, Vec4(1, 1, 1, 1), u0, v0,
                              u0 + 15.f / 64, v0 + 15.f / 64);
                tiles.insert(tiles.end(), q.begin(), q.end());
            }
        // Spawning: live object counts ramp up by g_GrowSpawnPerFrame every frame.
        const long long alive =
            g_GrowSpawnPerFrame > 0 ? (frame - spawnFrame + 1) * g_GrowSpawnPerFrame : (1ll << 40);
        const int liveParticles = static_cast<int>(std::min<long long>(particles, alive));
        const int liveSprites =
            static_cast<int>(std::min<long long>(g_GrowSprites, alive / 10 + 40));
        const int liveLayers =
            static_cast<int>(std::min<long long>(g_GrowCubeLayers, alive / 5000 + 1));
        // Particles (positions relative to the window so they fill it at every size).
        dots.clear();
        for (int i = 0; i < liveParticles; ++i) {
            const float x =
                3 + std::fmod(std::fmod(px[i] + vx[i] * frame, 1.f) + 1.f, 1.f) * (fw - 6);
            const float y =
                3 + std::fmod(std::fmod(py[i] + vy[i] * frame, 1.f) + 1.f, 1.f) * (fh - 6);
            PushQuad(dots, x, y, 2.5f, spin[i] * frame, Vec4(1, 1, 1, 1));
        }
        // Cubes.
        cubes.clear();
        const float t = frame * .02f * g_GrowSpeed;
        int index = 0;
        for (int z = 0; z < liveLayers; ++z)
            for (int y = 0; y < 10; ++y)
                for (int x = 0; x < 10; ++x, ++index)
                    addCube(
                        Mat4::Translate(
                            Vec3((x - 4.5f) * 1.3f, (y - 4.5f) * 1.3f, -3.f - z * .8f)) *
                            Mat4::RotateY(t + index * .1f) * Mat4::RotateX(t * .7f + index * .05f) *
                            Mat4::Scale(Vec3(.35f, .35f, .35f)),
                        Vec4(((index * 37) % 200 + 40) / 255.f, ((index * 91) % 200 + 40) / 255.f,
                             ((index * 53) % 200 + 40) / 255.f, 1));
        addCube(Mat4::Translate(Vec3(0, 0, 2.5f)) * Mat4::RotateY(t * 2) * Mat4::RotateX(t) *
                    Mat4::Scale(Vec3(.6f, .6f, .6f)),
                Vec4(1, 0, 1, 1));
        const Mat4 viewProjection = Mat4::Perspective(1.0f, fw / fh, .1f, 100.f) *
                                    Mat4::LookAt(Vec3(0, 0, 6), Vec3(0, 0, 0), Vec3(0, 1, 0));
        // Rotating textured sprites along the bottom edge.
        sprites.clear();
        const float spriteHalf = std::max(4.f, fh / 20);
        // Sprites: one row along the bottom edge, the rest flying around the window.
        for (int i = 0; i < liveSprites; ++i) {
            if (i < 40) {
                PushQuad(sprites, (i + .5f) * fw / 40, fh - spriteHalf - 2, spriteHalf,
                         t * (i % 2 ? 1 : -1) + i, Vec4(1, 1, 1, 1));
            } else {
                const float a = i * 2.39996f + t * (0.3f + (i % 7) * .05f);
                const float r = .45f * std::fmod(i * .618034f, 1.f);
                PushQuad(sprites, fw * (.5f + r * std::cos(a)), fh * (.5f + r * std::sin(a)),
                         spriteHalf * (.5f + std::fmod(i * .37f, 1.f)), t * ((i % 5) - 2) * .5f + i,
                         Vec4(1, 1, 1, .8f));
            }
        }
        // Overdraw: full-window translucent layers (fill-rate load).
        overdraw.clear();
        for (int l = 0; l < g_GrowOverdraw; ++l) {
            auto q = Quad(0, 0, fw, fh, 0,
                          Vec4((l % 3) / 2.f, ((l + 1) % 3) / 2.f, ((l + 2) % 3) / 2.f, .02f));
            overdraw.insert(overdraw.end(), q.begin(), q.end());
        }

        const bool capture = frame % 30 == 0;
        if (capture)
            s.gpu.RequestFrameCapture();
        const auto begun = s.gpu.BeginFrame();
        if (begun == GpuDevice::FrameStart::Skipped)
            continue;
        GpuTexture streamed[4];
        const float box = std::max(8.f, std::min(fw, fh) / 8);
        bool ok = begun == GpuDevice::FrameStart::Ready && s.gpu.Clear(0, 0, 0, 1) &&
                  s.gpu.DrawTriangles(tiles, pixels, &atlas) &&
                  (overdraw.empty() || s.gpu.DrawTriangles(overdraw, pixels)) &&
                  s.gpu.DrawTriangles(dots, pixels) &&
                  s.gpu.DrawTriangles(sprites, pixels, &sprite) &&
                  // 2D layers write no depth: the opaque cubes drawn after them stay on top
                  s.gpu.DrawTriangles(cubes, viewProjection, nullptr, true);
        for (int q = 0; q < 4 && ok; ++q) {
            for (size_t i = 0; i < stream.size(); i += 4)
                stream[i] = uint8(streamColour(frame, q, 0)),
                stream[i + 1] = uint8(streamColour(frame, q, 1)),
                stream[i + 2] = uint8(streamColour(frame, q, 2)), stream[i + 3] = 255;
            ok = streamed[q].Initialize(&s.gpu, 32, 32, stream.data(), TextureFilter::Nearest);
            const float x0 = q % 2 ? fw - box : 0, y0 = q / 2 ? fh * .5f : 0;
            auto quad = Quad(x0, y0, x0 + box, y0 + box, 0, Vec4(1, 1, 1, 1));
            ok = ok && s.gpu.DrawTriangles(quad, pixels, &streamed[q]);
        }
        if (begun == GpuDevice::FrameStart::Ready)
            ok = s.gpu.EndFrame() && ok;
        if (!ok) {
            if (failed++ < 5)
                std::printf("  frame %lld at %ux%u failed: %s\n", frame, W, H,
                            s.gpu.GetLastError().c_str());
            ++frame;
            continue;
        }
        ++stepFrames;
        if (capture) {
            GpuFrameCapture c;
            if (!s.gpu.ReadFrameCapture(c)) {
                ++failed;
            } else if (c.width == W && c.height == H) {
                // Hero cube in the centre, streamed textures in their corners.
                ++checks;
                bool good = ColourNear(Pixel(c, W / 2, H / 2), 255, 0, 255);
                for (int q = 0; q < 4; ++q) {
                    const uint32 x = uint32((q % 2 ? fw - box / 2 : box / 2)),
                                 y = uint32((q / 2 ? fh * .5f : 0) + box / 2);
                    good = good && ColourNear(Pixel(c, std::min(x, W - 1), std::min(y, H - 1)),
                                              streamColour(frame, q, 0), streamColour(frame, q, 1),
                                              streamColour(frame, q, 2));
                }
                if (!good && wrong++ < 5) {
                    const uint8* p = Pixel(c, W / 2, H / 2);
                    std::printf("  frame %lld at %ux%u: check failed (centre %u,%u,%u)\n", frame, W,
                                H, p[0], p[1], p[2]);
                }
            }
        }
        ++frame;
    }
    s.window.SetFullscreen(false);
    std::printf("  RESULT grow: %lld frames, %lld size steps, %lld full cycles, %lld checks, %lld "
                "wrong, %lld failed, %.1f min\n",
                frame, sizeChanges, cycles, checks, wrong, failed,
                (SDL_GetTicks() - begin) / 60000.0);
    Check(failed == 0, "grow: no failed frames");
    Check(wrong == 0, "grow: checks correct");
}

void Stress() {
    std::printf("[stress] %lld frames per scene\n", g_SceneFrames);
    Limits();
    GpuDeviceConfig config;
    config.vsync = false;
    Session s(1280, 720, config);
    if (!s.ok)
        return Check(false, "session for stress");
    const uint32 sizes[][2] = {{640, 480}, {1280, 720}, {1920, 1080}};
    for (const auto& size : sizes) {
        s.window.SetSize(size[0], size[1]);
        for (int i = 0; i < 20; ++i) {
            s.window.PollEvents();
            SDL_Delay(5);
        }
        uint32 W = 0, H = 0;
        s.window.GetFramebufferSize(W, H);
        std::printf("  == %ux%u ==\n", W, H);
        ParticleStorm(s, W, H);
        TilemapScroll(s, W, H);
        CubeField(s, W, H);
        TextureStreaming(s, W, H);
    }
    std::printf("  == transition storm ==\n");
    TransitionStorm(s);
}

} // namespace ForgeTests

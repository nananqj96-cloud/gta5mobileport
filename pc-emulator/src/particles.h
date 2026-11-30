#pragma once

#include "imgui.h"
#include "saas_theme.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace vicebox {

/**
 * ViceBox X v4.0 — Deep Space Cosmic Starfield, Nebula & Shooting Star Engine.
 * Renders a living, silky-smooth 60 FPS interstellar canvas behind the entire UI:
 * - Deep void-black to cosmic-indigo night sky gradient
 * - Slow-drifting translucent Andromeda Violet / Stellar Blue / Cosmic Cyan / Supernova Rose nebulae
 * - Diagonal Milky Way galactic stardust band + faint rotating celestial orbital rings
 * - 260 multi-depth twinkling stars (distant pinpoints, mid stars, bright 4-point flare stars) with mouse parallax
 * - Periodic glowing shooting stars / meteors with tapered starlight tails
 * - Delicate cursor-proximity constellation lines + stardust click/launch burst sparks
 */
class ParticleSystem {
public:
    void Init(float width, float height) {
        w_ = (width > 1.0f) ? width : 1280.0f;
        h_ = (height > 1.0f) ? height : 760.0f;
        rng_ = 0x53544152u; // 'STAR'

        stars_.clear();
        stars_.reserve(kStarCount);
        for (int i = 0; i < kStarCount; ++i) {
            Star s{};
            s.x = RandRange(0.0f, w_);
            s.y = RandRange(0.0f, h_);
            // 3 parallax strata: far pinpoint dust, mid stars, foreground bright flare stars
            if (i < 145) {
                s.depth = RandRange(0.12f, 0.35f);
                s.radius = RandRange(0.75f, 1.35f);
                s.flare = false;
            } else if (i < 228) {
                s.depth = RandRange(0.40f, 0.72f);
                s.radius = RandRange(1.25f, 2.05f);
                s.flare = false;
            } else {
                s.depth = RandRange(0.78f, 1.00f);
                s.radius = RandRange(1.85f, 2.85f);
                s.flare = (i % 2 == 0);
            }
            // Gentle slow cosmic drift (bottom-right -> top-left celestial rotation feel)
            s.vx = -RandRange(2.0f, 7.5f) * s.depth;
            s.vy = -RandRange(1.2f, 5.2f) * s.depth;
            s.twinkleSpeed = RandRange(1.1f, 3.8f);
            s.phase = RandRange(0.0f, 6.2831853f);
            s.tempIdx = i % 6; // Star spectral tint (white, ice-blue, violet, cyan, warm-gold, rose)
            stars_.push_back(s);
        }

        // Seed 3 staggered shooting star slots
        meteors_.clear();
        for (int i = 0; i < 3; ++i) {
            Meteor m{};
            m.cooldown = 1.6f + static_cast<float>(i) * 3.1f;
            m.active = false;
            meteors_.push_back(m);
        }
        initialized_ = true;
    }

    void EmitBurst(ImVec2 origin, int count, ImVec4 colA, ImVec4 colB) {
        for (int i = 0; i < count; ++i) {
            BurstSpark s{};
            float ang = RandRange(0.0f, 6.2831853f);
            float spd = RandRange(70.0f, 285.0f);
            s.x = origin.x;
            s.y = origin.y;
            s.vx = std::cos(ang) * spd;
            s.vy = std::sin(ang) * spd;
            s.life = 0.0f;
            s.maxLife = RandRange(0.45f, 1.00f);
            s.radius = RandRange(1.4f, 3.2f);
            float t = RandRange(0.0f, 1.0f);
            s.color = ImVec4(
                colA.x + (colB.x - colA.x) * t,
                colA.y + (colB.y - colA.y) * t,
                colA.z + (colB.z - colA.z) * t,
                1.0f);
            sparks_.push_back(s);
        }
        if (sparks_.size() > 280) {
            sparks_.erase(sparks_.begin(), sparks_.begin() + static_cast<ptrdiff_t>(sparks_.size() - 280));
        }
    }

    void UpdateAndRender(ImDrawList* dl, ImVec2 origin, ImVec2 size, ImVec2 mousePos, float dt, float time) {
        if (!initialized_) Init(size.x, size.y);
        w_ = (size.x > 1.0f) ? size.x : w_;
        h_ = (size.y > 1.0f) ? size.y : h_;
        dt = std::clamp(dt, 0.0005f, 0.05f);

        const SaasTheme& th = GetActiveTheme();

        // 1. Theme-Driven Deep Void Backdrop Gradient
        const ImU32 colTopL = ImGui::ColorConvertFloat4ToU32(th.bgVoidTop);
        const ImU32 colTopR = ImGui::ColorConvertFloat4ToU32(ImVec4(
            th.bgVoidTop.x * 1.15f, th.bgVoidTop.y * 1.08f, th.bgVoidTop.z * 1.18f, 1.0f));
        const ImU32 colBotR = ImGui::ColorConvertFloat4ToU32(th.bgVoidBot);
        const ImU32 colBotL = ImGui::ColorConvertFloat4ToU32(ImVec4(
            (th.bgVoidTop.x + th.bgVoidBot.x) * 0.5f,
            (th.bgVoidTop.y + th.bgVoidBot.y) * 0.5f,
            (th.bgVoidTop.z + th.bgVoidBot.z) * 0.5f, 1.0f));
        dl->AddRectFilledMultiColor(origin, ImVec2(origin.x + w_, origin.y + h_),
                                    colTopL, colTopR, colBotR, colBotL);

        // Smooth subtle mouse parallax offset
        float targetPx = ((mousePos.x - origin.x) / std::max(1.0f, w_) - 0.5f) * -22.0f;
        float targetPy = ((mousePos.y - origin.y) / std::max(1.0f, h_) - 0.5f) * -14.0f;
        float pLerp = 1.0f - std::exp(-3.2f * dt);
        parallaxX_ += (targetPx - parallaxX_) * pLerp;
        parallaxY_ += (targetPy - parallaxY_) * pLerp;

        // 2. Refined SaaS Ambient Nebula Glows (synced live to active theme!)
        DrawNebulaCloud(dl,
                        ImVec2(origin.x + w_ * (0.24f + 0.05f * std::sin(time * 0.14f)) + parallaxX_ * 0.25f,
                               origin.y + h_ * (0.22f + 0.04f * std::cos(time * 0.11f)) + parallaxY_ * 0.25f),
                        w_ * 0.40f, th.nebulaA);

        DrawNebulaCloud(dl,
                        ImVec2(origin.x + w_ * (0.82f + 0.06f * std::cos(time * 0.13f)) + parallaxX_ * 0.22f,
                               origin.y + h_ * (0.24f + 0.05f * std::sin(time * 0.16f)) + parallaxY_ * 0.22f),
                        w_ * 0.36f, th.nebulaB);

        DrawNebulaCloud(dl,
                        ImVec2(origin.x + w_ * (0.76f + 0.05f * std::sin(time * 0.12f + 2.1f)) + parallaxX_ * 0.28f,
                               origin.y + h_ * (0.82f + 0.05f * std::cos(time * 0.15f)) + parallaxY_ * 0.28f),
                        w_ * 0.35f, th.nebulaC);

        // 3. Subtle Milky Way & Celestial Orbital Arcs (tasteful SaaS depth)
        DrawMilkyWayAndOrbits(dl, origin, w_, h_, time, th);

        // 4. Update & Render Multi-Depth Twinkling Stars (scaled by theme intensity)
        const float relMouseX = mousePos.x - origin.x;
        const float relMouseY = mousePos.y - origin.y;
        const float starScale = th.starIntensity;

        struct StarPt { float sx, sy; ImVec4 col; };
        std::vector<StarPt> nearCursorStars;
        nearCursorStars.reserve(24);

        for (auto& s : stars_) {
            s.x += s.vx * dt;
            s.y += s.vy * dt;
            if (s.x < -12.0f) s.x += w_ + 24.0f;
            if (s.x > w_ + 12.0f) s.x -= w_ + 24.0f;
            if (s.y < -12.0f) s.y += h_ + 24.0f;
            if (s.y > h_ + 12.0f) s.y -= h_ + 24.0f;

            float sx = origin.x + s.x + parallaxX_ * s.depth;
            float sy = origin.y + s.y + parallaxY_ * s.depth;
            if (sx < origin.x - 10.0f) sx += w_ + 20.0f;
            if (sx > origin.x + w_ + 10.0f) sx -= w_ + 20.0f;
            if (sy < origin.y - 10.0f) sy += h_ + 20.0f;
            if (sy > origin.y + h_ + 10.0f) sy -= h_ + 20.0f;

            float twinkle = 0.56f + 0.44f * std::sin(time * s.twinkleSpeed + s.phase);
            ImVec4 col = StarSpectralColor(s.tempIdx, th);
            float baseA = (0.22f + 0.58f * s.depth) * twinkle * starScale;
            ImVec2 pos(sx, sy);

            if (s.depth >= 0.48f) {
                dl->AddCircleFilled(pos, s.radius * 2.8f,
                                    ImGui::ColorConvertFloat4ToU32(ImVec4(col.x, col.y, col.z, baseA * 0.12f)), 10);
                dl->AddCircleFilled(pos, s.radius * 1.55f,
                                    ImGui::ColorConvertFloat4ToU32(ImVec4(col.x, col.y, col.z, baseA * 0.30f)), 10);
            }

            dl->AddCircleFilled(pos, s.radius,
                                ImGui::ColorConvertFloat4ToU32(ImVec4(
                                    std::min(1.0f, col.x + 0.25f),
                                    std::min(1.0f, col.y + 0.25f),
                                    std::min(1.0f, col.z + 0.25f),
                                    baseA)),
                                s.radius > 1.8f ? 10 : 6);

            if (s.flare && twinkle > 0.72f && starScale > 0.55f) {
                float fl = s.radius * (3.2f + 1.8f * twinkle);
                ImU32 flareCol = ImGui::ColorConvertFloat4ToU32(ImVec4(col.x, col.y, col.z, baseA * 0.48f));
                dl->AddLine(ImVec2(sx - fl, sy), ImVec2(sx + fl, sy), flareCol, 1.0f);
                dl->AddLine(ImVec2(sx, sy - fl), ImVec2(sx, sy + fl), flareCol, 1.0f);
            }

            if (s.depth >= 0.62f) {
                float dx = (sx - origin.x) - relMouseX;
                float dy = (sy - origin.y) - relMouseY;
                if (dx * dx + dy * dy < 175.0f * 175.0f) {
                    nearCursorStars.push_back({ sx, sy, col });
                }
            }
        }

        // 5. Delicate Starlight Constellations Linking Stars Near Cursor
        const float maxLink = 130.0f;
        const float maxLinkSq = maxLink * maxLink;
        for (size_t i = 0; i < nearCursorStars.size(); ++i) {
            for (size_t j = i + 1; j < nearCursorStars.size(); ++j) {
                float dx = nearCursorStars[i].sx - nearCursorStars[j].sx;
                float dy = nearCursorStars[i].sy - nearCursorStars[j].sy;
                float d2 = dx * dx + dy * dy;
                if (d2 < maxLinkSq) {
                    float t = 1.0f - std::sqrt(d2) / maxLink;
                    float a = t * t * 0.18f * starScale;
                    const auto& c = nearCursorStars[i].col;
                    dl->AddLine(ImVec2(nearCursorStars[i].sx, nearCursorStars[i].sy),
                                ImVec2(nearCursorStars[j].sx, nearCursorStars[j].sy),
                                ImGui::ColorConvertFloat4ToU32(ImVec4(c.x, c.y, c.z, a)), 1.0f);
                }
            }
        }

        // 6. Animated Shooting Stars / Meteors (when enabled by theme)
        if (th.shootingStars) {
            for (auto& m : meteors_) {
                if (!m.active) {
                    m.cooldown -= dt;
                    if (m.cooldown <= 0.0f) {
                        m.active = true;
                        m.life = 0.0f;
                        m.maxLife = RandRange(0.55f, 1.15f);
                        m.x = RandRange(w_ * 0.22f, w_ * 0.98f);
                        m.y = RandRange(h_ * 0.03f, h_ * 0.34f);
                        float speed = RandRange(520.0f, 860.0f);
                        float ang = RandRange(2.38f, 2.78f);
                        m.vx = std::cos(ang) * speed;
                        m.vy = std::sin(ang) * speed;
                        m.tailLen = RandRange(68.0f, 138.0f);
                        m.color = (Rand01() < 0.5f) ? th.accentSecondary : th.accentPrimary;
                    }
                    continue;
                }
                m.life += dt;
                m.x += m.vx * dt;
                m.y += m.vy * dt;
                if (m.life >= m.maxLife) {
                    m.active = false;
                    m.cooldown = RandRange(3.2f, 7.6f);
                    continue;
                }
                float u = m.life / m.maxLife;
                float fade = std::sin(u * 3.14159265f);
                float spd = std::sqrt(m.vx * m.vx + m.vy * m.vy);
                float nx = m.vx / std::max(1.0f, spd);
                float ny = m.vy / std::max(1.0f, spd);

                ImVec2 head(origin.x + m.x, origin.y + m.y);
                constexpr int kSegs = 6;
                for (int seg = 0; seg < kSegs; ++seg) {
                    float t0 = static_cast<float>(seg) / static_cast<float>(kSegs);
                    float t1 = static_cast<float>(seg + 1) / static_cast<float>(kSegs);
                    ImVec2 p0(head.x - nx * m.tailLen * t0, head.y - ny * m.tailLen * t0);
                    ImVec2 p1(head.x - nx * m.tailLen * t1, head.y - ny * m.tailLen * t1);
                    float segA = (1.0f - t0) * (1.0f - t0) * fade * 0.62f;
                    dl->AddLine(p0, p1,
                                ImGui::ColorConvertFloat4ToU32(ImVec4(m.color.x, m.color.y, m.color.z, segA)),
                                std::max(0.8f, 2.2f * (1.0f - t0)));
                }
                dl->AddCircleFilled(head, 3.8f,
                                    ImGui::ColorConvertFloat4ToU32(ImVec4(m.color.x, m.color.y, m.color.z, fade * 0.28f)), 10);
                dl->AddCircleFilled(head, 1.6f,
                                    ImGui::ColorConvertFloat4ToU32(ImVec4(1.0f, 1.0f, 1.0f, fade * 0.94f)), 8);
            }
        }

        // 7. Interactive Stardust Click / Launch Burst Sparks
        for (size_t i = 0; i < sparks_.size();) {
            auto& s = sparks_[i];
            s.life += dt;
            if (s.life >= s.maxLife) {
                sparks_[i] = sparks_.back();
                sparks_.pop_back();
                continue;
            }
            float drag = std::exp(-3.2f * dt);
            s.vx *= drag;
            s.vy *= drag;
            s.x += s.vx * dt;
            s.y += s.vy * dt;

            float rem = 1.0f - (s.life / s.maxLife);
            float a = rem * rem;
            ImVec2 p(s.x, s.y);
            dl->AddCircleFilled(p, s.radius * 2.8f * rem,
                                ImGui::ColorConvertFloat4ToU32(ImVec4(s.color.x, s.color.y, s.color.z, a * 0.28f)), 10);
            dl->AddCircleFilled(p, s.radius * rem,
                                ImGui::ColorConvertFloat4ToU32(ImVec4(1.0f, 1.0f, 1.0f, a * 0.94f)), 8);
            ++i;
        }
    }

private:
    static constexpr int kStarCount = 260;

    struct Star {
        float x, y;
        float vx, vy;
        float depth;
        float radius;
        float twinkleSpeed;
        float phase;
        int   tempIdx;
        bool  flare;
    };

    struct Meteor {
        bool   active = false;
        float  cooldown = 2.0f;
        float  x = 0.0f, y = 0.0f;
        float  vx = 0.0f, vy = 0.0f;
        float  life = 0.0f, maxLife = 0.8f;
        float  tailLen = 100.0f;
        ImVec4 color{ 0.75f, 0.88f, 1.0f, 1.0f };
    };

    struct BurstSpark {
        float  x, y;
        float  vx, vy;
        float  life, maxLife;
        float  radius;
        ImVec4 color;
    };

    float w_ = 1280.0f;
    float h_ = 760.0f;
    float parallaxX_ = 0.0f;
    float parallaxY_ = 0.0f;
    bool initialized_ = false;
    uint32_t rng_ = 0x53544152u;
    std::vector<Star> stars_;
    std::vector<Meteor> meteors_;
    std::vector<BurstSpark> sparks_;

    float Rand01() {
        rng_ ^= rng_ << 13;
        rng_ ^= rng_ >> 17;
        rng_ ^= rng_ << 5;
        return static_cast<float>(rng_ & 0x00FFFFFFu) / static_cast<float>(0x01000000u);
    }

    float RandRange(float a, float b) { return a + (b - a) * Rand01(); }

    static ImVec4 StarSpectralColor(int idx, const SaasTheme& th) {
        switch (idx) {
            case 0: return th.textPrimary;
            case 1: return ImVec4(0.82f, 0.88f, 1.00f, 1.0f);
            case 2: return th.accentPrimary;
            case 3: return th.accentSecondary;
            case 4: return th.accentTertiary;
            default: return ImVec4(0.95f, 0.96f, 1.00f, 1.0f);
        }
    }

    static void DrawNebulaCloud(ImDrawList* dl, ImVec2 center, float radius, ImVec4 col) {
        constexpr int kRings = 8;
        for (int i = kRings; i >= 1; --i) {
            float t = static_cast<float>(i) / static_cast<float>(kRings);
            float r = radius * t;
            float a = col.w * (1.0f - t * 0.84f) * (1.0f / static_cast<float>(kRings)) * 2.4f;
            dl->AddCircleFilled(center, r,
                                ImGui::ColorConvertFloat4ToU32(ImVec4(col.x, col.y, col.z, a)), 44);
        }
    }

    void DrawMilkyWayAndOrbits(ImDrawList* dl, ImVec2 origin, float w, float h, float time, const SaasTheme& th) const {
        if (th.starIntensity < 0.55f) return; // Keep Vercel Carbon ultra-minimal!
        for (int i = 0; i < 4; ++i) {
            float u = (static_cast<float>(i) + 0.5f) / 4.0f;
            ImVec2 c(origin.x + w * (0.18f + 0.72f * u) + parallaxX_ * 0.14f,
                     origin.y + h * (0.86f - 0.68f * u) + parallaxY_ * 0.14f);
            dl->AddCircleFilled(c, w * 0.18f, ImGui::ColorConvertFloat4ToU32(ImVec4(th.accentPrimary.x, th.accentPrimary.y, th.accentPrimary.z, 0.024f)), 32);
        }

        ImVec2 orbCenter(origin.x + w * 0.58f + parallaxX_ * 0.12f,
                         origin.y + h * 0.56f + parallaxY_ * 0.12f);
        float baseR = std::min(w, h) * 0.44f;
        dl->AddCircle(orbCenter, baseR, ImGui::ColorConvertFloat4ToU32(ImVec4(th.accentSecondary.x, th.accentSecondary.y, th.accentSecondary.z, 0.036f)), 72, 1.0f);
        dl->AddCircle(orbCenter, baseR * 1.28f, ImGui::ColorConvertFloat4ToU32(ImVec4(th.accentPrimary.x, th.accentPrimary.y, th.accentPrimary.z, 0.028f)), 84, 1.0f);

        float a1 = time * 0.08f;
        ImVec2 sat1(orbCenter.x + std::cos(a1) * baseR, orbCenter.y + std::sin(a1) * baseR);
        dl->AddCircleFilled(sat1, 4.0f, ImGui::ColorConvertFloat4ToU32(ImVec4(th.accentSecondary.x, th.accentSecondary.y, th.accentSecondary.z, 0.10f)), 12);
        dl->AddCircleFilled(sat1, 1.6f, ImGui::ColorConvertFloat4ToU32(ImVec4(1.0f, 1.0f, 1.0f, 0.40f)), 8);
    }
};

} // namespace vicebox

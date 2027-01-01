// The sign for this player's own microphone: a microphone for T, a radio for Y. White on red: somebody gets it. Grey on black: nobody does. Shapes and no font, so it is the same on Windows, Linux and the Steam Deck. No system in here: tests/voice
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>
namespace rsx {
enum : int { OWN_MIC = 1, OWN_RADIO = 2, OWN_ALONE = 4 };               // OWN_ALONE with one of the others: nobody gets it
// into a picture w x h of premultiplied BGRA: a square with that corner and size, in pixels
inline void voice_sign(std::vector<uint8_t>& px, int w, int h, float left, float top, float size, int own) {
    struct P { float x, y; }; auto len = [](float x, float y) { return std::sqrt(x * x + y * y); }; // how far a point is from a shape, below 0 inside. The sign is 1 x 1
    auto line = [&](P p, P a, P b, float thick) { const float x = b.x - a.x, y = b.y - a.y, t = std::clamp(((p.x - a.x) * x + (p.y - a.y) * y) / (x * x + y * y), 0.f, 1.f); return len(p.x - a.x - t * x, p.y - a.y - t * y) - thick / 2; };
    auto box = [&](P p, float x0, float y0, float x1, float y1, float round) { const float x = std::fabs(p.x - (x0 + x1) / 2) - (x1 - x0) / 2 + round, y = std::fabs(p.y - (y0 + y1) / 2) - (y1 - y0) / 2 + round; return len(std::max(x, 0.f), std::max(y, 0.f)) + std::min(std::max(x, y), 0.f) - round; };
    auto microphone = [&](P p) { const float cup = std::max(std::fabs(len(p.x - .5f, p.y - .46f) - .29f) - .04f, .46f - p.y); return std::min({ line(p, { .5f, .2f }, { .5f, .46f }, .34f), cup, line(p, { .21f, .4f }, { .21f, .46f }, .08f), line(p, { .79f, .4f }, { .79f, .46f }, .08f), line(p, { .5f, .75f }, { .5f, .92f }, .08f), line(p, { .32f, .94f }, { .68f, .94f }, .09f) }); };
    auto radio = [&](P p) { float d = std::min(box(p, .2f, .34f, .66f, 1, .07f), line(p, { .3f, .36f }, { .3f, .12f }, .1f)); d = std::max(d, -box(p, .29f, .43f, .57f, .58f, .02f)); for (float y : { .69f, .79f, .89f }) d = std::max(d, -line(p, { .32f, y }, { .54f, y }, .045f));
        const float x = p.x - .38f, y = p.y - .18f; for (float r : { .2f, .37f }) d = std::min(d, std::max(std::fabs(len(x, y) - r) - .04f, .88f * std::fabs(y) - .47f * x)); return d; }; // two waves beside its aerial
    const bool alone = own & OWN_ALONE, is_radio = own & OWN_RADIO; const uint32_t back = alone ? 0x0A0B0C : 0xB21C16, front = alone ? 0xA2A29C : 0xFFFFFF; const float solid = alone ? .84f : .94f, inner = size * .7f;
    for (int y = std::max(0, (int)top); y < std::min(h, (int)std::ceil(top + size)); y++) for (int x = std::max(0, (int)left); x < std::min(w, (int)std::ceil(left + size)); x++) {
        const P p{ (x + .5f - left - (size - inner) / 2) / inner, (y + .5f - top - (size - inner) / 2) / inner }; const float a = std::clamp(.5f - (is_radio ? radio(p) : microphone(p)) * inner, 0.f, 1.f), all = a + solid * (1 - a);
        uint8_t* o = &px[((size_t)y * w + x) * 4]; for (int k = 0; k < 3; k++) o[k] = (uint8_t)std::lround((float)(front >> k * 8 & 255) * a + (float)(back >> k * 8 & 255) * solid * (1 - a)); o[3] = (uint8_t)std::lround(255 * all); } }
}

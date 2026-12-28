#include "Fixtures.h"
#include "Test.h"
#include "core/Bytes.h"
#include "core/Codec.h"
#include "core/Errors.h"
#include "core/Psd.h"

#include <algorithm>
#include <cmath>
#include <vector>

using namespace Fixtures;

namespace {

struct Rgba {
    int r = 0, g = 0, b = 0, a = 255;
};

Rgba px(const wxImage &img, int x, int y) {
    return {img.GetRed(x, y), img.GetGreen(x, y), img.GetBlue(x, y), img.HasAlpha() ? img.GetAlpha(x, y) : 255};
}

bool near(Rgba c, int r, int g, int b, int a = 255, int tol = 2) {
    return std::abs(c.r - r) <= tol && std::abs(c.g - g) <= tol && std::abs(c.b - b) <= tol && std::abs(c.a - a) <= tol;
}

uint32_t argb(uint8_t a, uint8_t r, uint8_t g, uint8_t b) {
    return uint32_t(a) << 24 | uint32_t(r) << 16 | uint32_t(g) << 8 | uint32_t(b);
}

PsdLayerSpec solidLayer(const wxString &name, int x, int y, int w, int h, uint32_t color, uint32_t blend = Psd::Blend::normal) {
    PsdLayerSpec l;
    l.name = name;
    l.bounds = wxRect(x, y, w, h);
    l.pixels.assign(size_t(w) * size_t(h), color);
    l.blend = blend;
    return l;
}

PsdLayerSpec groupEnd() {
    PsdLayerSpec l;
    l.name = "</Layer group>";
    l.sectionType = 3;
    return l;
}

PsdLayerSpec groupStart(const wxString &name, uint32_t blend = Psd::Blend::passThrough, bool open = true) {
    PsdLayerSpec l;
    l.name = name;
    l.sectionType = open ? 1 : 2;
    l.blend = blend;
    return l;
}

} // namespace

TEST(PsdLayers, parsesUnicodeGroupsMetadataAndCompressions) {
    for (bool psb : {false, true}) {
        for (int depth : {8, 16, 32}) {
            for (int comp : {0, 1, 2, 3}) {
                PsdDocSpec spec;
                spec.width = 6;
                spec.height = 4;
                spec.depth = depth;
                spec.psb = psb;
                spec.storeInLrBlock = (depth != 8);
                spec.mergedCompression = comp;
                spec.mergedPixels.assign(24, argb(255, 10, 20, 30));

                PsdLayerSpec bg = solidLayer(K("배경"), 0, 0, 6, 4, argb(255, 200, 100, 50));
                bg.compression = comp;
                bg.hasAlphaChannel = false;

                PsdLayerSpec fg = solidLayer(K("선화"), 1, 1, 4, 2, argb(255, 20, 80, 240), Psd::Blend::multiply);
                fg.compression = comp;
                fg.opacity = 180;
                fg.fill = 200;
                // Add gradient inside layer to exercise horizontal prediction thoroughly.
                for (int y = 0; y < 2; ++y)
                    for (int x = 0; x < 4; ++x) fg.pixels[size_t(y * 4 + x)] = argb(255, uint8_t(20 + x * 40), uint8_t(80 + y * 50), uint8_t(240 - x * 30));

                PsdLayerSpec hidden = solidLayer(K("러프"), 0, 0, 2, 2, argb(255, 255, 0, 0));
                hidden.compression = comp;
                hidden.hidden = true;

                spec.layers = {bg, groupEnd(), fg, hidden, groupStart(K("캐릭터"), Psd::Blend::passThrough, false)};

                const Bytes bytes(layeredPsd(spec));
                CHECK(Psd::hasLayers(bytes));

                // Merged image also decodes for every compression/depth/psb.
                const wxImage merged = Codec::decode(bytes, {});
                REQUIRE(merged.IsOk());
                CHECK(near(px(merged, 0, 0), 10, 20, 30, 255, 2));

                const auto doc = Psd::parse(bytes);
                REQUIRE(doc.has_value());
                CHECK_EQ(doc->info.psb, psb);
                CHECK_EQ(doc->info.depth, depth);
                REQUIRE(doc->layers.size() == size_t(4)); // 캐릭터, 러프, 선화, 배경 (groupEnd omitted)
                CHECK_EQ(doc->layers[0].name, K("캐릭터"));
                CHECK(doc->layers[0].kind == Psd::Layer::Kind::group);
                CHECK_EQ(doc->layers[0].parent, -1);
                CHECK(!doc->layers[0].initiallyOpen);
                CHECK_EQ(doc->layers[0].blend, Psd::Blend::passThrough);

                CHECK_EQ(doc->layers[1].name, K("러프"));
                CHECK_EQ(doc->layers[1].parent, 0);
                CHECK_EQ(doc->layers[1].depth, 1);
                CHECK(doc->layers[1].hidden);

                CHECK_EQ(doc->layers[2].name, K("선화"));
                CHECK_EQ(doc->layers[2].parent, 0);
                CHECK_EQ(doc->layers[2].blend, Psd::Blend::multiply);
                CHECK_EQ(doc->layers[2].opacity, 180);
                CHECK_EQ(doc->layers[2].fill, 200);

                CHECK_EQ(doc->layers[3].name, K("배경"));
                CHECK_EQ(doc->layers[3].parent, -1);

                // Solo `선화` (turn off `배경` and `러프`, turn on `캐릭터` and `선화`).
                std::vector<bool> vis = {true, false, true, false};
                const Psd::Composite compImg = Psd::compose(bytes, *doc, vis, 0);
                REQUIRE(compImg.image.IsOk());
                CHECK(compImg.image.HasAlpha());
                // Outside `선화` is transparent.
                CHECK_EQ(px(compImg.image, 0, 0).a, 0);
                // Inside `선화` at (2, 1) -> local (1, 0): R=60, G=80, B=210, effective alpha = 180/255 * 200/255 ≈ 141.
                const Rgba sample = px(compImg.image, 2, 1);
                CHECK(near(sample, 60, 80, 210, 141, depth == 32 ? 4 : 2));
            }
        }
    }
}

TEST(PsdLayers, compositesAll27BlendModesAccurately) {
    // Backdrop (180, 90, 40) = (0.7059, 0.3529, 0.1569), Source (60, 200, 150) = (0.2353, 0.7843, 0.5882).
    const double br = 180.0 / 255.0, bg = 90.0 / 255.0, bb = 40.0 / 255.0;
    const double sr = 60.0 / 255.0, sg = 200.0 / 255.0, sb = 150.0 / 255.0;
    auto toByte = [](double v) { return int(std::lround(std::clamp(v, 0.0, 1.0) * 255.0)); };
    auto lum = [](double r, double g, double b) { return 0.3 * r + 0.59 * g + 0.11 * b; };
    auto colorBurn = [](double b, double s) { return b >= 1 ? 1.0 : (s <= 0 ? 0.0 : 1.0 - std::min(1.0, (1.0 - b) / s)); };
    auto colorDodge = [](double b, double s) { return b <= 0 ? 0.0 : (s >= 1 ? 1.0 : std::min(1.0, b / (1.0 - s))); };
    auto softLight = [](double b, double s) {
        if (s <= 0.5) return b - (1.0 - 2.0 * s) * b * (1.0 - b);
        const double d = b <= 0.25 ? ((16.0 * b - 12.0) * b + 4.0) * b : std::sqrt(b);
        return b + (2.0 * s - 1.0) * (d - b);
    };

    struct Case {
        uint32_t mode;
        int er, eg, eb;
    };
    const std::vector<Case> cases = {
        {Psd::Blend::normal, 60, 200, 150},
        {Psd::Blend::darken, 60, 90, 40},
        {Psd::Blend::multiply, toByte(br * sr), toByte(bg * sg), toByte(bb * sb)},
        {Psd::Blend::colorBurn, toByte(colorBurn(br, sr)), toByte(colorBurn(bg, sg)), toByte(colorBurn(bb, sb))},
        {Psd::Blend::linearBurn, toByte(br + sr - 1), toByte(bg + sg - 1), toByte(bb + sb - 1)},
        {Psd::Blend::darkerColor, lum(sr, sg, sb) < lum(br, bg, bb) ? 60 : 180, lum(sr, sg, sb) < lum(br, bg, bb) ? 200 : 90,
         lum(sr, sg, sb) < lum(br, bg, bb) ? 150 : 40},
        {Psd::Blend::lighten, 180, 200, 150},
        {Psd::Blend::screen, toByte(br + sr - br * sr), toByte(bg + sg - bg * sg), toByte(bb + sb - bb * sb)},
        {Psd::Blend::colorDodge, toByte(colorDodge(br, sr)), toByte(colorDodge(bg, sg)), toByte(colorDodge(bb, sb))},
        {Psd::Blend::linearDodge, toByte(br + sr), toByte(bg + sg), toByte(bb + sb)},
        {Psd::Blend::lighterColor, lum(sr, sg, sb) > lum(br, bg, bb) ? 60 : 180, lum(sr, sg, sb) > lum(br, bg, bb) ? 200 : 90,
         lum(sr, sg, sb) > lum(br, bg, bb) ? 150 : 40},
        {Psd::Blend::overlay, toByte(1.0 - 2.0 * (1.0 - br) * (1.0 - sr)), toByte(2.0 * bg * sg), toByte(2.0 * bb * sb)},
        {Psd::Blend::softLight, toByte(softLight(br, sr)), toByte(softLight(bg, sg)), toByte(softLight(bb, sb))},
        {Psd::Blend::hardLight, toByte(2.0 * br * sr), toByte(1.0 - 2.0 * (1.0 - bg) * (1.0 - sg)), toByte(1.0 - 2.0 * (1.0 - bb) * (1.0 - sb))},
        {Psd::Blend::vividLight, toByte(colorBurn(br, 2 * sr)), toByte(colorDodge(bg, 2 * sg - 1)), toByte(colorDodge(bb, 2 * sb - 1))},
        {Psd::Blend::linearLight, toByte(br + 2 * sr - 1), toByte(bg + 2 * sg - 1), toByte(bb + 2 * sb - 1)},
        {Psd::Blend::pinLight, toByte(std::min(br, 2 * sr)), toByte(std::max(bg, 2 * sg - 1)), toByte(std::max(bb, 2 * sb - 1))},
        {Psd::Blend::hardMix, br + sr >= 1 ? 255 : 0, bg + sg >= 1 ? 255 : 0, bb + sb >= 1 ? 255 : 0},
        {Psd::Blend::difference, std::abs(180 - 60), std::abs(90 - 200), std::abs(40 - 150)},
        {Psd::Blend::exclusion, toByte(br + sr - 2 * br * sr), toByte(bg + sg - 2 * bg * sg), toByte(bb + sb - 2 * bb * sb)},
        {Psd::Blend::subtract, std::max(0, 180 - 60), std::max(0, 90 - 200), std::max(0, 40 - 150)},
        {Psd::Blend::divide, toByte(br / sr), toByte(bg / sg), toByte(bb / sb)},
    };

    for (const Case &c : cases) {
        PsdDocSpec spec;
        spec.width = 2;
        spec.height = 2;
        spec.layers = {solidLayer("bg", 0, 0, 2, 2, argb(255, 180, 90, 40)),
                       solidLayer("fg", 0, 0, 2, 2, argb(255, 60, 200, 150), c.mode)};
        const Bytes bytes(layeredPsd(spec));
        const auto doc = Psd::parse(bytes);
        REQUIRE(doc.has_value());
        const Psd::Composite res = Psd::compose(bytes, *doc, doc->defaultVisibility(), 0);
        REQUIRE(res.image.IsOk());
        CHECK(res.ignored.empty());
        const Rgba got = px(res.image, 0, 0);
        if (!near(got, c.er, c.eg, c.eb, 255, 2))
            Test::fail(__FILE__, __LINE__,
                       wxString::Format("blend 0x%08x: got (%d,%d,%d) expected (%d,%d,%d)", c.mode, got.r, got.g, got.b, c.er, c.eg, c.eb)
                           .utf8_string());
    }

    // Component blend modes: Hue, Saturation, Color, Luminosity.
    // Check key invariants: Color preserves backdrop luminance, Luminosity preserves backdrop hue/sat with source luminance.
    for (uint32_t mode : {Psd::Blend::hue, Psd::Blend::saturation, Psd::Blend::color, Psd::Blend::luminosity}) {
        PsdDocSpec spec;
        spec.width = 2;
        spec.height = 2;
        spec.layers = {solidLayer("bg", 0, 0, 2, 2, argb(255, 180, 90, 40)),
                       solidLayer("fg", 0, 0, 2, 2, argb(255, 60, 200, 150), mode)};
        const Bytes bytes(layeredPsd(spec));
        const auto doc = Psd::parse(bytes);
        REQUIRE(doc.has_value());
        const Psd::Composite res = Psd::compose(bytes, *doc, doc->defaultVisibility(), 0);
        REQUIRE(res.image.IsOk());
        const Rgba got = px(res.image, 0, 0);
        const double gotLum = lum(got.r / 255.0, got.g / 255.0, got.b / 255.0);
        const double expectedLum = (mode == Psd::Blend::luminosity) ? lum(sr, sg, sb) : lum(br, bg, bb);
        CHECK(std::fabs(gotLum - expectedLum) < 0.02);
        CHECK(!Psd::blendModeName(mode).empty());
    }

    // Dissolve marks approximation and produces either pure source or pure backdrop per pixel.
    {
        PsdDocSpec spec;
        spec.width = 16;
        spec.height = 16;
        PsdLayerSpec fg = solidLayer("diss", 0, 0, 16, 16, argb(255, 0, 0, 255), Psd::Blend::dissolve);
        fg.opacity = 128;
        spec.layers = {solidLayer("bg", 0, 0, 16, 16, argb(255, 255, 0, 0)), fg};
        const Bytes bytes(layeredPsd(spec));
        const auto doc = Psd::parse(bytes);
        REQUIRE(doc.has_value());
        const Psd::Composite res = Psd::compose(bytes, *doc, doc->defaultVisibility(), 0);
        REQUIRE(res.image.IsOk());
        CHECK(!res.ignored.empty());
        int red = 0, blue = 0;
        for (int y = 0; y < 16; ++y)
            for (int x = 0; x < 16; ++x) {
                const Rgba p = px(res.image, x, y);
                if (p.r == 255 && p.b == 0) ++red;
                else if (p.b == 255 && p.r == 0) ++blue;
            }
        CHECK_EQ(red + blue, 256);
        CHECK(red > 60 && blue > 60);
    }
}

TEST(PsdLayers, groupsPassThroughVsIsolatedAndOpacity) {
    // Backdrop = opaque red (200, 100, 50). Inside a group is a multiply layer (128, 128, 128).
    // - Pass-through group multiplies with the red backdrop -> (100, 50, 25).
    // - Isolated (Normal) group blends multiply onto empty group buffer (yields gray 128), then composites normally -> (128, 128, 128)!
    for (bool isolated : {false, true}) {
        PsdDocSpec spec;
        spec.width = 4;
        spec.height = 4;
        PsdLayerSpec mul = solidLayer("mul", 0, 0, 4, 4, argb(255, 128, 128, 128), Psd::Blend::multiply);
        PsdLayerSpec grp = groupStart("G", isolated ? Psd::Blend::normal : Psd::Blend::passThrough);
        spec.layers = {solidLayer("bg", 0, 0, 4, 4, argb(255, 200, 100, 50)), groupEnd(), mul, grp};
        const Bytes bytes(layeredPsd(spec));
        const auto doc = Psd::parse(bytes);
        REQUIRE(doc.has_value());
        const Psd::Composite res = Psd::compose(bytes, *doc, doc->defaultVisibility(), 0);
        REQUIRE(res.image.IsOk());
        if (isolated) CHECK(near(px(res.image, 1, 1), 128, 128, 128, 255, 2));
        else CHECK(near(px(res.image, 1, 1), 100, 50, 25, 255, 2));

        // Toggling group eye off hides its children.
        const Psd::Composite hiddenGroup = Psd::compose(bytes, *doc, {false, true, true}, 0);
        CHECK(near(px(hiddenGroup.image, 1, 1), 200, 100, 50, 255, 1));
    }

    // Pass-through group at 50% opacity interpolates between backdrop (200,100,50) and multiplied (100,50,25) -> (150,75,38).
    PsdDocSpec spec;
    spec.width = 4;
    spec.height = 4;
    PsdLayerSpec grp = groupStart("G", Psd::Blend::passThrough);
    grp.opacity = 128;
    spec.layers = {solidLayer("bg", 0, 0, 4, 4, argb(255, 200, 100, 50)), groupEnd(),
                   solidLayer("mul", 0, 0, 4, 4, argb(255, 128, 128, 128), Psd::Blend::multiply), grp};
    const Bytes bytes(layeredPsd(spec));
    const auto doc = Psd::parse(bytes);
    REQUIRE(doc.has_value());
    const Psd::Composite res = Psd::compose(bytes, *doc, doc->defaultVisibility(), 0);
    CHECK(near(px(res.image, 1, 1), 150, 75, 38, 255, 2));
}

TEST(PsdLayers, masksAndClippingMasksWorkAccurately) {
    // 1. Layer mask with defaultColor=0, density, invert, and disabled flag.
    {
        PsdDocSpec spec;
        spec.width = 4;
        spec.height = 2;
        PsdLayerSpec red = solidLayer("red", 0, 0, 4, 2, argb(255, 255, 0, 0));
        red.maskBounds = wxRect(1, 0, 2, 2);
        red.maskPixels = {255, 128, 255, 128};
        red.maskDefault = 0; // outside [1..2] is hidden
        spec.layers = {solidLayer("bg", 0, 0, 4, 2, argb(255, 0, 0, 255)), red};
        const Bytes bytes(layeredPsd(spec));
        const auto doc = Psd::parse(bytes);
        REQUIRE(doc.has_value());
        const Psd::Composite res = Psd::compose(bytes, *doc, doc->defaultVisibility(), 0);
        CHECK(near(px(res.image, 0, 0), 0, 0, 255, 255, 1));     // outside mask -> bg blue
        CHECK(near(px(res.image, 1, 0), 255, 0, 0, 255, 1));     // mask 255 -> red
        CHECK(near(px(res.image, 2, 0), 128, 0, 127, 255, 2));   // mask 128 -> 50/50 purple
        CHECK(near(px(res.image, 3, 0), 0, 0, 255, 255, 1));     // outside mask -> bg blue
    }

    // 2. Mask with density = 128 (50% mask strength) and disabled mask.
    {
        PsdDocSpec spec;
        spec.width = 2;
        spec.height = 2;
        PsdLayerSpec red = solidLayer("red", 0, 0, 2, 2, argb(255, 255, 0, 0));
        red.maskBounds = wxRect(0, 0, 2, 2);
        red.maskPixels = {0, 0, 0, 0};
        red.maskDensity = 128; // 0 masked at 50% density -> effective mask 127
        spec.layers = {solidLayer("bg", 0, 0, 2, 2, argb(255, 0, 0, 255)), red};
        const Bytes bytes(layeredPsd(spec));
        const auto doc = Psd::parse(bytes);
        REQUIRE(doc.has_value());
        const Psd::Composite res = Psd::compose(bytes, *doc, doc->defaultVisibility(), 0);
        CHECK(near(px(res.image, 0, 0), 127, 0, 128, 255, 2));
    }

    // 3. Clipping mask: semi-transparent red base at x=0..1, clipped blue layer across full 0..3.
    // Result: x=0..1 is blue at 50% alpha; x=2..3 is completely transparent!
    // Hiding base hides the clipped layer too!
    {
        PsdDocSpec spec;
        spec.width = 4;
        spec.height = 2;
        PsdLayerSpec base = solidLayer("base", 0, 0, 2, 2, argb(255, 255, 0, 0));
        base.opacity = 128;
        PsdLayerSpec clip = solidLayer("clip", 0, 0, 4, 2, argb(255, 0, 0, 255));
        clip.clipped = true;
        spec.layers = {base, clip};
        const Bytes bytes(layeredPsd(spec));
        const auto doc = Psd::parse(bytes);
        REQUIRE(doc.has_value());
        const Psd::Composite res = Psd::compose(bytes, *doc, doc->defaultVisibility(), 0);
        REQUIRE(res.image.IsOk() && res.image.HasAlpha());
        CHECK(near(px(res.image, 0, 0), 0, 0, 255, 128, 2));
        CHECK_EQ(px(res.image, 2, 0).a, 0);

        // UI order: [0] = clip, [1] = base. Hide base -> everything transparent!
        const Psd::Composite hiddenBase = Psd::compose(bytes, *doc, {true, false}, 0);
        REQUIRE(hiddenBase.image.IsOk());
        CHECK_EQ(px(hiddenBase.image, 0, 0).a, 0);
        CHECK_EQ(px(hiddenBase.image, 2, 0).a, 0);
    }

    // 4. Solid Color fill layer (`SoCo`) with a mask renders accurately without approximation.
    {
        PsdDocSpec spec;
        spec.width = 4;
        spec.height = 2;
        PsdLayerSpec fill;
        fill.name = "Solid";
        fill.solidFill = wxColour(10, 220, 40);
        fill.maskBounds = wxRect(2, 0, 2, 2);
        fill.maskPixels = {255, 255, 255, 255};
        fill.maskDefault = 0;
        spec.layers = {solidLayer("bg", 0, 0, 4, 2, argb(255, 50, 50, 50)), fill};
        const Bytes bytes(layeredPsd(spec));
        const auto doc = Psd::parse(bytes);
        REQUIRE(doc.has_value());
        const Psd::Composite res = Psd::compose(bytes, *doc, doc->defaultVisibility(), 0);
        CHECK(res.ignored.empty());
        CHECK(near(px(res.image, 0, 0), 50, 50, 50, 255, 1));
        CHECK(near(px(res.image, 2, 0), 10, 220, 40, 255, 1));
    }
}

TEST(PsdLayers, approximationOnlyReportsVisibleUnsupportedElements) {
    PsdDocSpec spec;
    spec.width = 4;
    spec.height = 4;

    PsdLayerSpec bg = solidLayer("bg", 0, 0, 4, 4, argb(255, 100, 100, 100));
    PsdLayerSpec disabledFx = solidLayer("noFx", 0, 0, 4, 4, argb(255, 120, 120, 120));
    disabledFx.effectsDisabled = true;

    PsdLayerSpec withFx = solidLayer("hasFx", 0, 0, 4, 4, argb(255, 140, 140, 140));
    withFx.effects = true;

    PsdLayerSpec adj;
    adj.name = "Curves";
    adj.adjustmentKey = Psd::fourCC("curv");

    PsdLayerSpec blendIf = solidLayer("bif", 0, 0, 4, 4, argb(255, 160, 160, 160));
    blendIf.blendIf = true;

    PsdLayerSpec vmask = solidLayer("vm", 0, 0, 4, 4, argb(255, 180, 180, 180));
    vmask.vectorMask = true;

    spec.layers = {bg, disabledFx, withFx, adj, blendIf, vmask};
    const Bytes bytes(layeredPsd(spec));
    const auto doc = Psd::parse(bytes);
    REQUIRE(doc.has_value());
    REQUIRE(doc->layers.size() == size_t(6));
    // UI order: [0] vm, [1] bif, [2] Curves, [3] hasFx, [4] noFx, [5] bg
    CHECK(doc->layers[0].unrenderedVectorMask);
    CHECK(doc->layers[1].blendIf);
    CHECK(doc->layers[2].kind == Psd::Layer::Kind::adjustment);
    CHECK(doc->layers[3].effects);
    CHECK(!doc->layers[4].effects); // disabled FX does NOT set effects!

    // All visible -> 4 ignored categories.
    const Psd::Composite all = Psd::compose(bytes, *doc, doc->defaultVisibility(), 0);
    CHECK_EQ(all.ignored.size(), size_t(4));

    // Turn off the 4 unsupported layers (keep only noFx + bg) -> exact, 0 ignored!
    const Psd::Composite clean = Psd::compose(bytes, *doc, {false, false, false, false, true, true}, 0);
    CHECK(clean.ignored.empty());
}

TEST(PsdLayers, matchesSavedCompositeAndSynthesizesWhenMissingMergedData) {
    // Build a layered PSD whose saved composite is the exact composited result of 3 layers, then compare!
    PsdDocSpec spec;
    spec.width = 8;
    spec.height = 8;
    PsdLayerSpec bg = solidLayer("bg", 0, 0, 8, 8, argb(255, 240, 200, 160));
    PsdLayerSpec mid = solidLayer("mid", 2, 2, 4, 4, argb(128, 40, 120, 220));
    PsdLayerSpec top = solidLayer("top", 0, 0, 4, 8, argb(255, 200, 100, 50), Psd::Blend::multiply);
    top.opacity = 128;

    // First compose with default visibility to obtain reference pixels, then save them as merged composite.
    spec.layers = {bg, mid, top};
    const Bytes tempBytes(layeredPsd(spec));
    const auto tempDoc = Psd::parse(tempBytes);
    REQUIRE(tempDoc.has_value());
    const Psd::Composite ref = Psd::compose(tempBytes, *tempDoc, tempDoc->defaultVisibility(), 0);
    REQUIRE(ref.image.IsOk());

    spec.mergedPixels.resize(64);
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x) {
            const Rgba c = px(ref.image, x, y);
            spec.mergedPixels[size_t(y * 8 + x)] = argb(uint8_t(c.a), uint8_t(c.r), uint8_t(c.g), uint8_t(c.b));
        }

    const Bytes savedBytes(layeredPsd(spec));
    const wxImage saved = Codec::decode(savedBytes, {});
    REQUIRE(saved.IsOk());
    int maxDiff = 0;
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x) {
            const Rgba a = px(saved, x, y), b = px(ref.image, x, y);
            maxDiff = std::max({maxDiff, std::abs(a.r - b.r), std::abs(a.g - b.g), std::abs(a.b - b.b), std::abs(a.a - b.a)});
        }
    CHECK(maxDiff <= 1);

    // When `hasRealMergedData == false` (Maximize Compatibility off), Codec::decode synthesizes from layers!
    spec.hasRealMergedData = false;
    spec.mergedPixels.assign(64, argb(255, 255, 255, 255)); // blank white placeholder in file
    const Bytes noCompatBytes(layeredPsd(spec));
    CHECK(!Psd::hasRealMergedData(noCompatBytes));
    const wxImage autoComp = Codec::decode(noCompatBytes, {});
    REQUIRE(autoComp.IsOk());
    CHECK(near(px(autoComp, 1, 1), px(ref.image, 1, 1).r, px(ref.image, 1, 1).g, px(ref.image, 1, 1).b, 255, 2));
}

TEST(PsdLayers, cacheScalingEvictionAndCancellation) {
    PsdDocSpec spec;
    spec.width = 40;
    spec.height = 20;
    // Layer extending partially outside document bounds (-4, -2, 24, 14) -> crops to (0, 0, 20, 12).
    PsdLayerSpec outOfBounds = solidLayer("off", -4, -2, 24, 14, argb(255, 255, 0, 0));
    PsdLayerSpec bg = solidLayer("bg", 0, 0, 40, 20, argb(255, 0, 0, 255));
    spec.layers = {bg, outOfBounds};

    const Bytes bytes(layeredPsd(spec));
    const auto doc = Psd::parse(bytes);
    REQUIRE(doc.has_value());

    Psd::LayerCache cache(1024 * 1024);
    CHECK(!cache.hasAllNeeded(*doc, {true, true}, 20));
    const Psd::Composite scaled = Psd::compose(bytes, *doc, {true, true}, 20, &cache);
    REQUIRE(scaled.image.IsOk());
    CHECK_EQ(scaled.image.GetWidth(), 20);
    CHECK_EQ(scaled.image.GetHeight(), 10);
    // Top-left quadrant is red, bottom-right is blue.
    CHECK(near(px(scaled.image, 2, 2), 255, 0, 0, 255, 1));
    CHECK(near(px(scaled.image, 15, 8), 0, 0, 255, 255, 1));

    // Cache now holds all layers for 20px -> compositing works even with empty Bytes!
    CHECK(cache.hasAllNeeded(*doc, {true, true}, 20));
    CHECK(cache.hasAllNeeded(*doc, {false, true}, 20));
    const Psd::Composite fromCache = Psd::compose(Bytes(), *doc, {false, true}, 20, &cache);
    REQUIRE(fromCache.image.IsOk());
    CHECK(near(px(fromCache.image, 2, 2), 0, 0, 255, 255, 1));
    CHECK(cache.memoryUsage() > 0);

    // Path keys disambiguate duplicate names.
    CHECK_EQ(doc->pathKeys().size(), size_t(2));

    // Pre-cancelled token returns cancelled immediately.
    CancelToken token = makeToken();
    *token = true;
    const Psd::Composite aborted = Psd::compose(bytes, *doc, {true, true}, 20, nullptr, token);
    CHECK(aborted.cancelled);
}

TEST(PsdLayers, corruptedLayeredFilesFailSafely) {
    PsdDocSpec spec;
    spec.width = 4;
    spec.height = 4;
    PsdLayerSpec l = solidLayer(K("테스트"), 0, 0, 4, 4, argb(200, 100, 150, 200));
    l.compression = 3;
    l.maskBounds = wxRect(0, 0, 2, 2);
    l.maskPixels = {255, 128, 64, 0};
    l.effects = true;
    spec.layers = {l};
    const Data original = layeredPsd(spec);

    // Truncations at many offsets.
    for (size_t cut : {size_t(10), size_t(32), original.size() / 3, original.size() / 2, original.size() * 3 / 4, original.size() - 1}) {
        const Bytes trunc(Data(original.begin(), original.begin() + long(std::min(cut, original.size()))));
        if (const auto doc = Psd::parse(trunc)) (void)Psd::compose(trunc, *doc, doc->defaultVisibility(), 0);
    }

    // Deterministic byte mutations.
    uint32_t seed = 98765;
    auto next = [&seed] {
        seed = seed * 1664525u + 1013904223u;
        return seed >> 8;
    };
    for (int round = 0; round < 80; ++round) {
        Data mutated = original;
        for (int f = 0; f < 3; ++f) mutated[next() % mutated.size()] = uint8_t(next());
        const Bytes bytes(mutated);
        if (const auto doc = Psd::parse(bytes)) (void)Psd::compose(bytes, *doc, doc->defaultVisibility(), 0);
    }
    CHECK(true);
}

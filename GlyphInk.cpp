#include "GlyphInk.h"
#include <hb.h>
#include <hb-ot.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <mutex>
#include <unordered_map>

namespace ooidget {

struct FontOutlines::Face {
    std::string family;
    std::vector<unsigned char> bytes;
    hb_blob_t* blob = nullptr;
    hb_face_t* face = nullptr;
    unsigned upem = 1000;
    bool weightAxis = false;
    mutable std::mutex lock;
    mutable std::unordered_map<int, hb_font_t*> fonts;   // (one per weight, its variation set)
    ~Face()
    {
        for (auto& [w, f] : fonts) hb_font_destroy(f);
        if (face) hb_face_destroy(face);
        if (blob) hb_blob_destroy(blob);
    }
    hb_font_t* at(int weight) const
    {
        std::lock_guard<std::mutex> g(lock);
        const int key = weightAxis ? weight : 0;
        if (const auto it = fonts.find(key); it != fonts.end()) return it->second;
        hb_font_t* f = hb_font_create(face);
        hb_font_set_scale(f, (int)upem, (int)upem);   // (in font units: scaled to the size asked by its caller)
        if (weightAxis) {
            const hb_variation_t v{ HB_TAG('w', 'g', 'h', 't'), (float)weight };
            hb_font_set_variations(f, &v, 1);
        }   // (opsz left at its default)
        return fonts.emplace(key, f).first->second;
    }
};

FontOutlines::FontOutlines() = default;
FontOutlines::~FontOutlines() = default;

std::string FontOutlines::firstFamily(const std::string& list)
{
    std::string f = list.substr(0, list.find(','));
    const auto trim = [](std::string s) {
        while (!s.empty() && (std::isspace((unsigned char)s.front()) || s.front() == '\'' || s.front() == '"')) s.erase(s.begin());
        while (!s.empty() && (std::isspace((unsigned char)s.back()) || s.back() == '\'' || s.back() == '"')) s.pop_back();
        return s;
    };
    return trim(f);
}

bool FontOutlines::add(const std::string& family, std::vector<unsigned char> bytes)
{
    if (bytes.empty()) return false;
    auto f = std::make_unique<Face>();
    f->family = family;
    f->bytes = std::move(bytes);
    f->blob = hb_blob_create((const char*)f->bytes.data(), (unsigned)f->bytes.size(), HB_MEMORY_MODE_READONLY, nullptr, nullptr);
    f->face = hb_face_create(f->blob, 0);
    if (!f->face || hb_face_get_glyph_count(f->face) == 0) return false;
    f->upem = std::max(1u, hb_face_get_upem(f->face));
    hb_ot_var_axis_info_t axis;
    unsigned n = 1;
    for (unsigned at = 0; hb_ot_var_get_axis_infos(f->face, at, &n, &axis) && n; ++at, n = 1)
        if (axis.tag == HB_TAG('w', 'g', 'h', 't')) f->weightAxis = true;
    std::lock_guard<std::mutex> g(lock_);
    faces_.push_back(std::move(f));
    return true;
}

std::string FontOutlines::familyOf(const std::vector<unsigned char>& bytes)
{
    if (bytes.empty()) return {};
    hb_blob_t* blob = hb_blob_create((const char*)bytes.data(), (unsigned)bytes.size(), HB_MEMORY_MODE_READONLY, nullptr, nullptr);
    hb_face_t* face = hb_face_create(blob, 0);
    std::string family;
    for (const hb_ot_name_id_t id : { HB_OT_NAME_ID_TYPOGRAPHIC_FAMILY, HB_OT_NAME_ID_FONT_FAMILY }) {
        char buf[256];
        unsigned n = sizeof buf;
        if (hb_ot_name_get_utf8(face, id, HB_LANGUAGE_INVALID, &n, buf) && n) {
            family.assign(buf, n);
            break;
        }
    }
    hb_face_destroy(face);
    hb_blob_destroy(blob);
    return family;
}

std::string FontOutlines::add(std::vector<unsigned char> bytes)
{
    const std::string family = familyOf(bytes);
    return !family.empty() && (has(family) || add(family, std::move(bytes))) ? family : std::string();   // (a face added once)
}

FontOutlines& FontOutlines::files()
{
    static FontOutlines all;
    return all;
}

bool FontOutlines::has(const std::string& family) const
{
    std::lock_guard<std::mutex> g(lock_);
    return std::any_of(faces_.begin(), faces_.end(), [&](const auto& f) { return f->family == family; });
}

std::optional<FontOutlines::Ink> FontOutlines::ink(const std::string& family, char32_t ch, float size, int weight) const
{
    const Face* face = nullptr;
    {
        std::lock_guard<std::mutex> g(lock_);
        for (const auto& f : faces_)
            if (f->family == family) {
                face = f.get();
                break;
            }
    }
    if (!face) return std::nullopt;
    hb_font_t* font = face->at(weight > 0 ? weight : 400);
    hb_codepoint_t g = 0;
    if (!hb_font_get_nominal_glyph(font, ch, &g)) return std::nullopt;
    const float k = size / (float)face->upem;
    const float advance = (float)hb_font_get_glyph_h_advance(font, g) * k;
    hb_glyph_extents_t e{};
    if (!hb_font_get_glyph_extents(font, g, &e) || e.width == 0) return Ink{ 0, 0, advance };   // (no outline - a space: its advance alone)
    return Ink{ (float)e.x_bearing * k, (float)(e.x_bearing + e.width) * k, advance };
}

std::optional<float> FontOutlines::capHeight(const std::string& family, float size, int weight) const
{
    const Face* face = nullptr;
    {
        std::lock_guard<std::mutex> g(lock_);
        for (const auto& f : faces_)
            if (f->family == family) {
                face = f.get();
                break;
            }
    }
    if (!face) return std::nullopt;
    hb_font_t* font = face->at(weight > 0 ? weight : 400);
    hb_codepoint_t g = 0;
    hb_glyph_extents_t e{};
    if (!hb_font_get_nominal_glyph(font, 'H', &g) || !hb_font_get_glyph_extents(font, g, &e) || e.y_bearing <= 0) return std::nullopt;
    return (float)e.y_bearing * size / (float)face->upem;
}

}

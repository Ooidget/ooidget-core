#pragma once
// A glyph's ink and advance from its font's own outlines, by HarfBuzz, its variations applied (weight set, optical size the face's
// default - as text is drawn, font-optical-sizing none): the numbers native and the page lay text out by, the same on both. Sizes
// in design units; a face is known by the family a layer names, from the font file a document or host gives.
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace ooidget {

class FontOutlines {
public:
    struct Ink { float left = 0, right = 0, advance = 0; };
    FontOutlines();
    ~FontOutlines();
    FontOutlines(const FontOutlines&) = delete;
    FontOutlines& operator=(const FontOutlines&) = delete;
    bool add(const std::string& family, std::vector<unsigned char> bytes);   // (a face's file; false when HarfBuzz cannot read it)
    std::string add(std::vector<unsigned char> bytes);   // (a face's file under the family its name table gives - typographic, else plain; "" unread)
    static FontOutlines& files();   // (the faces of the font files a program has added: native's, the Canvas's addFontFile)
    bool has(const std::string& family) const;
    // the glyph for a code point at a size and weight; none when the family is not here or has no such glyph
    std::optional<Ink> ink(const std::string& family, char32_t ch, float size, int weight) const;
    // its cap height at a size and weight: the ink top of its H above the baseline (what text is centred optically by)
    std::optional<float> capHeight(const std::string& family, float size, int weight) const;
    static std::string familyOf(const std::vector<unsigned char>& bytes);   // (a font file's family, its name table's - typographic, else plain; "" unread)
    static std::string firstFamily(const std::string& fontList);   // ("'Roboto Flex LCD', Inter" -> Roboto Flex LCD)
private:
    struct Face;
    std::vector<std::unique_ptr<Face>> faces_;
    mutable std::mutex lock_;   // (added to while others measure: native's files)
};

}

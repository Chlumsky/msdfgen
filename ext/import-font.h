
#pragma once

#include <cstddef>
#include <string>
#include <vector>
#include "../core/Shape.h"

namespace msdfgen {

#define MSDFGEN_LEGACY_FONT_COORDINATE_SCALE (1/64.)

typedef unsigned unicode_t;

class FontFaceHandle;
class FontHandle;

class GlyphIndex {

public:
    explicit GlyphIndex(unsigned index = 0);
    unsigned getIndex() const;

private:
    unsigned index;

};

/// Global metrics of a typeface (in font units).
struct FontMetrics {
    /// The size of one EM.
    double emSize;
    /// The vertical position of the ascender and descender relative to the baseline.
    double ascenderY, descenderY;
    /// The vertical difference between consecutive baselines.
    double lineHeight;
    /// The vertical position and thickness of the underline.
    double underlineY, underlineThickness;
};

/// A structure to model a given axis of a variable font.
struct FontVariationAxis {
    /// The 4-letter tag of the variation axis.
    struct Tag {
        char characters[4];
        Tag();
        explicit Tag(unsigned long tagValue);
        explicit Tag(const char *stringValue);
    } tag;
    /// The name of the variation axis.
    std::string name;
    /// The axis's minimum coordinate value.
    double minValue;
    /// The axis's maximum coordinate value.
    double maxValue;
    /// The axis's default coordinate value.
    double defaultValue;
};

/// The coordinate value of a single variation axis of a variable font.
struct FontVariationCoordinate {
    /// The 4-letter tag of the variation axis.
    FontVariationAxis::Tag tag;
    /// The axis coordinate value.
    double value;
};

/// The scaling applied to font glyph coordinates when loading a glyph
enum FontCoordinateScaling {
    /// The coordinates are kept as the integer values native to the font file
    FONT_SCALING_NONE,
    /// The coordinates will be normalized to the em size, i.e. 1 = 1 em
    FONT_SCALING_EM_NORMALIZED,
    /// The incorrect legacy version that was in effect before version 1.12, coordinate values are divided by 64 - DO NOT USE - for backwards compatibility only
    FONT_SCALING_LEGACY
};

/// Reusable working memory for loading glyphs. If not provided to the glyph loading functions, it is allocated temporarily for each call.
class GlyphLoadWorkspace {
    friend class FontHandle;

public:
    GlyphLoadWorkspace();
    ~GlyphLoadWorkspace();

private:
    void *memory;
    size_t size;

    GlyphLoadWorkspace(const GlyphLoadWorkspace &);
    GlyphLoadWorkspace &operator=(const GlyphLoadWorkspace &);
    bool reserve(size_t size);

};

/// Loads a font face from a file and returns its handle. The face is immutable and may be used by multiple threads simultaneously.
FontFaceHandle *loadFontFace(const char *filename, int faceIndex = 0);
/// Loads a font face from binary data and returns its handle. The data must remain valid until the face is destroyed.
FontFaceHandle *loadFontFaceData(const byte *data, int length, int faceIndex = 0);
/// Unloads a font face. All fonts created from it must be destroyed beforehand.
void destroyFontFace(FontFaceHandle *face);
/// Outputs the total number of glyphs available in the font face.
bool getGlyphCount(unsigned &output, const FontFaceHandle *face);
/// Outputs the glyph index corresponding to the specified Unicode character.
bool getGlyphIndex(GlyphIndex &glyphIndex, const FontFaceHandle *face, unicode_t unicode);

#ifndef MSDFGEN_DISABLE_VARIABLE_FONTS
/// Lists names and ranges of variation axes of a variable font face.
bool listFontVariationAxes(std::vector<FontVariationAxis> &axes, const FontFaceHandle *face);
/// Creates a font from a face with the specified variation axis coordinates. The face must remain valid until the font is destroyed.
FontHandle *createFont(const FontFaceHandle *face, const FontVariationCoordinate *variationCoordinates, int variationCoordinateCount);
#endif
/// Creates a font from a face and returns its handle. The face must remain valid until the font is destroyed.
FontHandle *createFont(const FontFaceHandle *face);

/// Loads a font file and returns the handle of its default font, which owns its face.
FontHandle *loadFont(const char *filename);
/// Loads a font from binary data and returns the handle of its default font, which owns its face. The data must remain valid until the font is destroyed.
FontHandle *loadFontData(const byte *data, int length);
/// Destroys a font.
void destroyFont(FontHandle *font);
/// Outputs the metrics of a font.
bool getFontMetrics(FontMetrics &metrics, const FontHandle *font, FontCoordinateScaling coordinateScaling = FONT_SCALING_LEGACY);
/// Outputs the width of the space and tab characters.
bool getFontWhitespaceWidth(double &spaceAdvance, double &tabAdvance, const FontHandle *font, FontCoordinateScaling coordinateScaling = FONT_SCALING_LEGACY, GlyphLoadWorkspace *workspace = NULL);
/// Outputs the total number of glyphs available in the font.
bool getGlyphCount(unsigned &output, const FontHandle *font);
/// Outputs the glyph index corresponding to the specified Unicode character.
bool getGlyphIndex(GlyphIndex &glyphIndex, const FontHandle *font, unicode_t unicode);
/// Loads the geometry of a glyph from a font.
bool loadGlyph(Shape &output, const FontHandle *font, GlyphIndex glyphIndex, FontCoordinateScaling coordinateScaling, double *outAdvance = NULL, GlyphLoadWorkspace *workspace = NULL);
bool loadGlyph(Shape &output, const FontHandle *font, unicode_t unicode, FontCoordinateScaling coordinateScaling, double *outAdvance = NULL, GlyphLoadWorkspace *workspace = NULL);
// Legacy API - FontCoordinateScaling is LEGACY
bool loadGlyph(Shape &output, const FontHandle *font, GlyphIndex glyphIndex, double *outAdvance = NULL);
bool loadGlyph(Shape &output, const FontHandle *font, unicode_t unicode, double *outAdvance = NULL);
/// Outputs the kerning distance adjustment between two specific glyphs.
bool getKerning(double &output, const FontHandle *font, GlyphIndex glyphIndex0, GlyphIndex glyphIndex1, FontCoordinateScaling coordinateScaling = FONT_SCALING_LEGACY);
bool getKerning(double &output, const FontHandle *font, unicode_t unicode0, unicode_t unicode1, FontCoordinateScaling coordinateScaling = FONT_SCALING_LEGACY);

#ifdef STATELESSTYPE_H // StatelessType included
/// Creates a FontFaceHandle from stt_face that was loaded by the user. destroyFontFace must still be called but will not affect the stt_face.
FontFaceHandle *adoptStatelessTypeFace(const stt_face *sttFace);
/// Converts the geometry of StatelessType's prepared glyph to a Shape object. Coordinates are in pixels or font units (see stt_glyph_units) multiplied by scale.
bool readStatelessTypeOutline(Shape &output, const stt_glyph *glyph, double scale = 1);
#endif

}

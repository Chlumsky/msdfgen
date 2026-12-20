
#include "import-font.h"

#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <vector>
#include <statelesstype.h>

namespace msdfgen {

#define F16DOT16_TO_DOUBLE(x) (1/65536.*double(x))
#define DOUBLE_TO_F16DOT16(x) stt_fixed(floor(65536.*(x)+.5))
#define MAX_GLYPH_LOAD_WORKSPACE_SIZE ((size_t) 1<<28)

class FontFaceHandle {
    friend FontFaceHandle *loadFontFace(const char *filename, int faceIndex);
    friend FontFaceHandle *loadFontFaceData(const byte *data, int length, int faceIndex);
    friend FontFaceHandle *adoptStatelessTypeFace(const stt_face *sttFace);
    friend void destroyFontFace(FontFaceHandle *face);
    friend bool getGlyphCount(unsigned &output, const FontFaceHandle *face);
    friend bool getGlyphIndex(GlyphIndex &glyphIndex, const FontFaceHandle *face, unicode_t unicode);
#ifndef MSDFGEN_DISABLE_VARIABLE_FONTS
    friend bool listFontVariationAxes(std::vector<FontVariationAxis> &axes, const FontFaceHandle *face);
    friend FontHandle *createFont(const FontFaceHandle *face, const FontVariationCoordinate *variationCoordinates, int variationCoordinateCount);
#endif
    friend class FontHandle;

    const stt_face *face;
    byte *fileData;
    bool ownership;

    static FontFaceHandle *create(const byte *data, size_t length, int faceIndex);

};

class FontHandle {
#ifndef MSDFGEN_DISABLE_VARIABLE_FONTS
    friend FontHandle *createFont(const FontFaceHandle *face, const FontVariationCoordinate *variationCoordinates, int variationCoordinateCount);
#endif
    friend FontHandle *createFont(const FontFaceHandle *face);
    friend FontHandle *loadFont(const char *filename);
    friend FontHandle *loadFontData(const byte *data, int length);
    friend void destroyFont(FontHandle *font);
    friend bool getFontMetrics(FontMetrics &metrics, const FontHandle *font, FontCoordinateScaling coordinateScaling);
    friend bool getFontWhitespaceWidth(double &spaceAdvance, double &tabAdvance, const FontHandle *font, FontCoordinateScaling coordinateScaling, GlyphLoadWorkspace *workspace);
    friend bool getGlyphCount(unsigned &output, const FontHandle *font);
    friend bool getGlyphIndex(GlyphIndex &glyphIndex, const FontHandle *font, unicode_t unicode);
    friend bool loadGlyph(Shape &output, const FontHandle *font, GlyphIndex glyphIndex, FontCoordinateScaling coordinateScaling, double *outAdvance, GlyphLoadWorkspace *workspace);
    friend bool loadGlyph(Shape &output, const FontHandle *font, unicode_t unicode, FontCoordinateScaling coordinateScaling, double *outAdvance, GlyphLoadWorkspace *workspace);
    friend bool getKerning(double &output, const FontHandle *font, GlyphIndex glyphIndex0, GlyphIndex glyphIndex1, FontCoordinateScaling coordinateScaling);
    friend bool getKerning(double &output, const FontHandle *font, unicode_t unicode0, unicode_t unicode1, FontCoordinateScaling coordinateScaling);

    const FontFaceHandle *faceHandle;
    FontFaceHandle *ownedFaceHandle;
    const stt_face *face;
    const stt_font *font;

    static FontHandle *create(const FontFaceHandle *face, const stt_axis_value *axes, size_t axisCount);
    static const stt_glyph *prepareGlyph(const FontHandle *font, GlyphIndex glyphIndex, GlyphLoadWorkspace &workspace);

};

struct SttContext {
    double scale;
    Point2 position;
    Point2 startPosition;
    Shape *shape;
    Contour *contour;
};

static Point2 sttPoint2(const stt_point &point, double scale) {
    return Point2(scale*point.x, scale*point.y);
}

static int sttPathSink(void *user, stt_verb verb, const stt_point *points) {
    SttContext *context = reinterpret_cast<SttContext *>(user);
    switch (verb) {
        case STT_MOVE:
            if (!(context->contour && context->contour->edges.empty()))
                context->contour = &context->shape->addContour();
            context->position = sttPoint2(points[0], context->scale);
            context->startPosition = context->position;
            break;
        case STT_LINE: {
            Point2 endpoint = sttPoint2(points[0], context->scale);
            if (endpoint != context->position) {
                context->contour->addEdge(EdgeHolder(context->position, endpoint));
                context->position = endpoint;
            }
            break;
        }
        case STT_QUAD: {
            Point2 endpoint = sttPoint2(points[1], context->scale);
            if (endpoint != context->position) {
                context->contour->addEdge(EdgeHolder(context->position, sttPoint2(points[0], context->scale), endpoint));
                context->position = endpoint;
            }
            break;
        }
        case STT_CUBIC: {
            Point2 control1 = sttPoint2(points[0], context->scale);
            Point2 control2 = sttPoint2(points[1], context->scale);
            Point2 endpoint = sttPoint2(points[2], context->scale);
            if (endpoint != context->position || crossProduct(control1-endpoint, control2-endpoint)) {
                context->contour->addEdge(EdgeHolder(context->position, control1, control2, endpoint));
                context->position = endpoint;
            }
            break;
        }
        case STT_CLOSE:
            if (context->startPosition != context->position) {
                context->contour->addEdge(EdgeHolder(context->position, context->startPosition));
                context->position = context->startPosition;
            }
            break;
    }
    return 1;
}

#ifndef MSDFGEN_DISABLE_VARIABLE_FONTS

static void appendUtf8(std::string &output, unsigned codepoint) {
    if (codepoint < 0x80)
        output.push_back(char(codepoint));
    else if (codepoint < 0x800) {
        output.push_back(char(0xc0|codepoint>>6));
        output.push_back(char(0x80|(codepoint&0x3f)));
    } else if (codepoint < 0x10000) {
        output.push_back(char(0xe0|codepoint>>12));
        output.push_back(char(0x80|(codepoint>>6&0x3f)));
        output.push_back(char(0x80|(codepoint&0x3f)));
    } else {
        output.push_back(char(0xf0|codepoint>>18));
        output.push_back(char(0x80|(codepoint>>12&0x3f)));
        output.push_back(char(0x80|(codepoint>>6&0x3f)));
        output.push_back(char(0x80|(codepoint&0x3f)));
    }
}

/// Outputs the specified string from the font's name table in UTF-8, preferring the US English Windows record.
static bool getFontName(std::string &output, const stt_face *face, unsigned nameId) {
    stt_name bestRecord = { };
    int bestScore = 0;
    for (size_t i = 0, count = stt_name_count(face); i < count; ++i) {
        stt_name record;
        if (stt_name_at(face, i, &record) != STT_OK || record.name_id != nameId)
            continue;
        // Only Unicode (UTF-16BE) records are considered
        int score = 0;
        if (record.platform_id == 3 && (record.encoding_id == 1 || record.encoding_id == 10))
            score = record.language_id == 0x0409 ? 3 : 2;
        else if (record.platform_id == 0)
            score = 1;
        if (score > bestScore) {
            bestRecord = record;
            bestScore = score;
        }
    }
    if (!bestScore)
        return false;
    output.clear();
    const unsigned char *text = reinterpret_cast<const unsigned char *>(bestRecord.text.data);
    size_t length = bestRecord.text.bytes/2;
    for (size_t i = 0; i < length; ++i) {
        unsigned codepoint = unsigned(text[2*i])<<8|unsigned(text[2*i+1]);
        if (codepoint >= 0xd800 && codepoint < 0xdc00 && i+1 < length) {
            unsigned lowSurrogate = unsigned(text[2*i+2])<<8|unsigned(text[2*i+3]);
            if (lowSurrogate >= 0xdc00 && lowSurrogate < 0xe000) {
                codepoint = 0x10000+((codepoint-0xd800)<<10)+(lowSurrogate-0xdc00);
                ++i;
            }
        }
        if (codepoint >= 0xd800 && codepoint < 0xe000)
            codepoint = 0xfffd;
        appendUtf8(output, codepoint);
    }
    return !output.empty();
}

#endif

static double getFontCoordinateScale(const stt_face *face, FontCoordinateScaling coordinateScaling) {
    switch (coordinateScaling) {
        case FONT_SCALING_NONE:
            return 1;
        case FONT_SCALING_EM_NORMALIZED: {
            uint32_t unitsPerEm = stt_units_per_em(face);
            return 1./(unitsPerEm ? unitsPerEm : 1);
        }
        case FONT_SCALING_LEGACY:
            return MSDFGEN_LEGACY_FONT_COORDINATE_SCALE;
    }
    return 1;
}

GlyphIndex::GlyphIndex(unsigned index) : index(index) { }

unsigned GlyphIndex::getIndex() const {
    return index;
}

FontVariationAxis::Tag::Tag() : characters() { }

FontVariationAxis::Tag::Tag(unsigned long tagValue) {
    characters[0] = (char) (tagValue>>24);
    characters[1] = (char) (tagValue>>16);
    characters[2] = (char) (tagValue>>8);
    characters[3] = (char) tagValue;
}

FontVariationAxis::Tag::Tag(const char *stringValue) : characters() {
    if (stringValue) {
        for (int i = 0; i < 4 && stringValue[i]; ++i)
            characters[i] = stringValue[i];
    }
}

GlyphLoadWorkspace::GlyphLoadWorkspace() : memory(NULL), size(0) { }

GlyphLoadWorkspace::~GlyphLoadWorkspace() {
    free(memory);
}

bool GlyphLoadWorkspace::reserve(size_t size) {
    if (size <= this->size)
        return true;
    free(memory);
    this->size = 0;
    if (!(memory = malloc(size)))
        return false;
    this->size = size;
    return true;
}

FontHandle *FontHandle::create(const FontFaceHandle *face, const stt_axis_value *axes, size_t axisCount) {
    if (!face)
        return NULL;
    FontHandle *handle = new FontHandle;
    if (stt_font_create(face->face, stt_design_config(axes, axisCount), &handle->font) != STT_OK) {
        delete handle;
        return NULL;
    }
    handle->faceHandle = face;
    handle->ownedFaceHandle = NULL;
    handle->face = face->face;
    return handle;
}

const stt_glyph *FontHandle::prepareGlyph(const FontHandle *font, GlyphIndex glyphIndex, GlyphLoadWorkspace &workspace) {
    if (!workspace.reserve(stt_font_scratch_bytes(font->font)))
        return NULL;
    while (true) {
        const stt_glyph *glyph = NULL;
        stt_memory scratch = { workspace.memory, workspace.size };
        stt_status status = stt_glyph_prepare_design(font->font, glyphIndex.getIndex(), scratch, &glyph);
        if (status != STT_SCRATCH_FULL)
            return status == STT_OK ? glyph : NULL;
        if (workspace.size >= MAX_GLYPH_LOAD_WORKSPACE_SIZE || !workspace.reserve(2*workspace.size))
            return NULL;
    }
}

FontFaceHandle *FontFaceHandle::create(const byte *data, size_t length, int faceIndex) {
    if (!data || faceIndex < 0)
        return NULL;
    FontFaceHandle *handle = new FontFaceHandle;
    stt_bytes file = { data, length };
    if (stt_face_create(file, uint32_t(faceIndex), &handle->face) != STT_OK) {
        delete handle;
        return NULL;
    }
    handle->fileData = NULL;
    handle->ownership = true;
    return handle;
}

FontFaceHandle *loadFontFace(const char *filename, int faceIndex) {
    FILE *file = fopen(filename, "rb");
    if (!file)
        return NULL;
    byte *data = NULL;
    long length = -1;
    if (!fseek(file, 0, SEEK_END) && (length = ftell(file)) > 0 && !fseek(file, 0, SEEK_SET)) {
        if ((data = (byte *) malloc(size_t(length))) && fread(data, 1, size_t(length), file) != size_t(length)) {
            free(data);
            data = NULL;
        }
    }
    fclose(file);
    if (!data)
        return NULL;
    FontFaceHandle *handle = FontFaceHandle::create(data, size_t(length), faceIndex);
    if (!handle) {
        free(data);
        return NULL;
    }
    handle->fileData = data;
    return handle;
}

FontFaceHandle *loadFontFaceData(const byte *data, int length, int faceIndex) {
    if (length < 0)
        return NULL;
    return FontFaceHandle::create(data, size_t(length), faceIndex);
}

FontFaceHandle *adoptStatelessTypeFace(const stt_face *sttFace) {
    if (!sttFace)
        return NULL;
    FontFaceHandle *handle = new FontFaceHandle;
    handle->face = sttFace;
    handle->fileData = NULL;
    handle->ownership = false;
    return handle;
}

void destroyFontFace(FontFaceHandle *face) {
    if (face->ownership)
        stt_face_destroy(face->face);
    free(face->fileData);
    delete face;
}

bool getGlyphCount(unsigned &output, const FontFaceHandle *face) {
    output = (unsigned) stt_glyph_count(face->face);
    return true;
}

bool getGlyphIndex(GlyphIndex &glyphIndex, const FontFaceHandle *face, unicode_t unicode) {
    glyphIndex = GlyphIndex(stt_glyph_index(face->face, unicode));
    return glyphIndex.getIndex() != 0;
}

#ifndef MSDFGEN_DISABLE_VARIABLE_FONTS

bool listFontVariationAxes(std::vector<FontVariationAxis> &axes, const FontFaceHandle *face) {
    size_t axisCount = stt_axis_count(face->face);
    if (!axisCount)
        return false;
    axes.resize(axisCount);
    for (size_t i = 0; i < axisCount; ++i) {
        stt_axis sttAxis;
        if (stt_axis_at(face->face, i, &sttAxis) != STT_OK)
            return false;
        FontVariationAxis &axis = axes[i];
        axis.tag = FontVariationAxis::Tag(sttAxis.tag);
        if (!getFontName(axis.name, face->face, sttAxis.name_id))
            axis.name = std::string(axis.tag.characters, sizeof(axis.tag.characters));
        axis.minValue = F16DOT16_TO_DOUBLE(sttAxis.minimum);
        axis.maxValue = F16DOT16_TO_DOUBLE(sttAxis.maximum);
        axis.defaultValue = F16DOT16_TO_DOUBLE(sttAxis.default_value);
    }
    return true;
}

FontHandle *createFont(const FontFaceHandle *face, const FontVariationCoordinate *variationCoordinates, int variationCoordinateCount) {
    if (!face)
        return NULL;
    if (!(variationCoordinates && variationCoordinateCount > 0))
        return FontHandle::create(face, NULL, 0);
    size_t axisCount = stt_axis_count(face->face);
    std::vector<stt_axis> sttAxes(axisCount);
    std::vector<stt_axis_value> axisValues(axisCount);
    for (size_t i = 0; i < axisCount; ++i) {
        if (stt_axis_at(face->face, i, &sttAxes[i]) != STT_OK)
            return NULL;
        axisValues[i].tag = sttAxes[i].tag;
        axisValues[i].value = sttAxes[i].default_value;
    }
    for (int i = 0; i < variationCoordinateCount; ++i) {
        const FontVariationAxis::Tag &tag = variationCoordinates[i].tag;
        stt_tag sttTag = STT_TAG(tag.characters[0], tag.characters[1], tag.characters[2], tag.characters[3]);
        size_t j = 0;
        while (j < axisCount && sttAxes[j].tag != sttTag)
            ++j;
        if (j == axisCount)
            return NULL;
        // Clamp coordinate to the axis's range like FreeType
        stt_fixed value = DOUBLE_TO_F16DOT16(variationCoordinates[i].value);
        if (value < sttAxes[j].minimum)
            value = sttAxes[j].minimum;
        if (value > sttAxes[j].maximum)
            value = sttAxes[j].maximum;
        axisValues[j].value = value;
    }
    return FontHandle::create(face, axisCount ? &axisValues[0] : NULL, axisCount);
}

#endif

FontHandle *createFont(const FontFaceHandle *face) {
    return FontHandle::create(face, NULL, 0);
}

FontHandle *loadFont(const char *filename) {
    FontFaceHandle *face = loadFontFace(filename);
    if (!face)
        return NULL;
    FontHandle *handle = FontHandle::create(face, NULL, 0);
    if (!handle) {
        destroyFontFace(face);
        return NULL;
    }
    handle->ownedFaceHandle = face;
    return handle;
}

FontHandle *loadFontData(const byte *data, int length) {
    FontFaceHandle *face = loadFontFaceData(data, length);
    if (!face)
        return NULL;
    FontHandle *handle = FontHandle::create(face, NULL, 0);
    if (!handle) {
        destroyFontFace(face);
        return NULL;
    }
    handle->ownedFaceHandle = face;
    return handle;
}

void destroyFont(FontHandle *font) {
    stt_font_destroy(font->font);
    if (font->ownedFaceHandle)
        destroyFontFace(font->ownedFaceHandle);
    delete font;
}

bool readStatelessTypeOutline(Shape &output, const stt_glyph *glyph, double scale) {
    output.contours.clear();
    output.setYAxisOrientation(Y_UPWARD);
    SttContext context = { };
    context.scale = stt_glyph_units(glyph) == STT_PIXELS_26_6 ? 1/64.*scale : scale;
    context.shape = &output;
    stt_status status = stt_glyph_outline(glyph, &sttPathSink, &context);
    if (!output.contours.empty() && output.contours.back().edges.empty())
        output.contours.pop_back();
    return status == STT_OK;
}

bool getFontMetrics(FontMetrics &metrics, const FontHandle *font, FontCoordinateScaling coordinateScaling) {
    stt_face_info faceInfo;
    if (stt_font_design_properties(font->font, &faceInfo) != STT_OK)
        return false;
    double scale = getFontCoordinateScale(font->face, coordinateScaling);
    metrics.emSize = scale*stt_units_per_em(font->face);
    metrics.ascenderY = scale*faceInfo.ascender;
    metrics.descenderY = scale*faceInfo.descender;
    metrics.lineHeight = scale*faceInfo.line_height;
    // FreeType's underline position is the center of the underline, not its top edge
    metrics.underlineY = scale*(faceInfo.underline_position-faceInfo.underline_thickness/2);
    metrics.underlineThickness = scale*faceInfo.underline_thickness;
    return true;
}

bool getFontWhitespaceWidth(double &spaceAdvance, double &tabAdvance, const FontHandle *font, FontCoordinateScaling coordinateScaling, GlyphLoadWorkspace *workspace) {
    GlyphLoadWorkspace localWorkspace;
    if (!workspace)
        workspace = &localWorkspace;
    double scale = getFontCoordinateScale(font->face, coordinateScaling);
    const stt_glyph *glyph = FontHandle::prepareGlyph(font, GlyphIndex(stt_glyph_index(font->face, ' ')), *workspace);
    if (!glyph)
        return false;
    spaceAdvance = scale*stt_glyph_metrics(glyph).advance_x;
    glyph = FontHandle::prepareGlyph(font, GlyphIndex(stt_glyph_index(font->face, '\t')), *workspace);
    if (!glyph)
        return false;
    tabAdvance = scale*stt_glyph_metrics(glyph).advance_x;
    return true;
}

bool getGlyphCount(unsigned &output, const FontHandle *font) {
    return getGlyphCount(output, font->faceHandle);
}

bool getGlyphIndex(GlyphIndex &glyphIndex, const FontHandle *font, unicode_t unicode) {
    return getGlyphIndex(glyphIndex, font->faceHandle, unicode);
}

bool loadGlyph(Shape &output, const FontHandle *font, GlyphIndex glyphIndex, FontCoordinateScaling coordinateScaling, double *outAdvance, GlyphLoadWorkspace *workspace) {
    if (!font)
        return false;
    GlyphLoadWorkspace localWorkspace;
    if (!workspace)
        workspace = &localWorkspace;
    const stt_glyph *glyph = FontHandle::prepareGlyph(font, glyphIndex, *workspace);
    if (!glyph)
        return false;
    double scale = getFontCoordinateScale(font->face, coordinateScaling);
    if (outAdvance)
        *outAdvance = scale*stt_glyph_metrics(glyph).advance_x;
    return readStatelessTypeOutline(output, glyph, scale);
}

bool loadGlyph(Shape &output, const FontHandle *font, unicode_t unicode, FontCoordinateScaling coordinateScaling, double *outAdvance, GlyphLoadWorkspace *workspace) {
    if (!font)
        return false;
    return loadGlyph(output, font, GlyphIndex(stt_glyph_index(font->face, unicode)), coordinateScaling, outAdvance, workspace);
}

bool loadGlyph(Shape &output, const FontHandle *font, GlyphIndex glyphIndex, double *outAdvance) {
    return loadGlyph(output, font, glyphIndex, FONT_SCALING_LEGACY, outAdvance);
}

bool loadGlyph(Shape &output, const FontHandle *font, unicode_t unicode, double *outAdvance) {
    return loadGlyph(output, font, unicode, FONT_SCALING_LEGACY, outAdvance);
}

bool getKerning(double &output, const FontHandle *font, GlyphIndex glyphIndex0, GlyphIndex glyphIndex1, FontCoordinateScaling coordinateScaling) {
    int32_t kerning = 0;
    if (stt_design_kerning(font->face, glyphIndex0.getIndex(), glyphIndex1.getIndex(), &kerning) != STT_OK) {
        output = 0;
        return false;
    }
    output = getFontCoordinateScale(font->face, coordinateScaling)*kerning;
    return true;
}

bool getKerning(double &output, const FontHandle *font, unicode_t unicode0, unicode_t unicode1, FontCoordinateScaling coordinateScaling) {
    return getKerning(output, font, GlyphIndex(stt_glyph_index(font->face, unicode0)), GlyphIndex(stt_glyph_index(font->face, unicode1)), coordinateScaling);
}

}

// Text in the game's own typeface, for the screens the port draws itself (the update offer and its
// progress, "Preparing shaders", the version on the title screen). The font is read from the
// player's copy of the game, as the game reads it; nothing of it is in the port.
//
// Two files in media\layer2.cpk (found through the archive's index, a CRI "@UTF" table), each in the
// game's "KPKy" wrapper:
//  - FONT/FONT_MAIN.X360.BIN: the header says where the data is (+12, 0x80); the data is "TNOF":
//    the number of glyphs (+4), a table of 256 entries of 12 bytes from +0x50 (for each high byte of
//    a character code: the index of its first glyph, how many, the first again), then 16 bytes a
//    glyph: its rectangle in the picture (left, top, right, bottom, 16 bits each), where that goes
//    against the pen and the baseline (left, top, right, bottom, signed bytes), flags (0x40: no
//    picture; 1, 2, 4, 8: which layer of the picture), the pen's advance, two bytes not used
//    here. Last, 4 bytes a glyph, in the same order: the character code (UTF-16) and its index in
//    its high byte's block. The codes are in rising order.
//  - FONT/FONT_VRAM.X360.BIN: after 0x1000 bytes, a 1024x1024 picture of 4 bytes a pixel in the
//    console's tiled order (as Xenia's texture_util describes it), each byte a layer of glyphs in
//    16 grey levels: flag 1 is byte 2, flag 2 byte 1, flag 4 byte 0, flag 8 byte 3.
// Capitals are 24 pixels high; the sizes below are in those pixels (1.0 is the font as stored).
//
// Yonah's walk from the game's loading screens is read the same way, for the port's own waits:
// 2D/LOADING/LOADING_MOVE.2DV and .2DP in media\layer1.cpk. The .2DV is a "KPKy" file of three
// parts. The first ("HEAP") lists the package's textures: where the list, the names and the
// textures' headers are (+8, +12, +16, from "HEAP"), how many (+28), then 32 bytes a texture
// ("TX2D", its name, its header, where its pixels are in the .2DP and how many bytes). A header is
// the console's own (D3DBaseTexture): the words at +0x1C say tiled, the row length, the format and
// the size. "loading_move_uv05" is the walk: 380x574, DXT3, tiled by blocks, its 16-bit words the
// console's way round. (uv01 is a run, uv04 a stumble and a fall.) The second part ("0DPS") holds
// the sprites and the animations, RUN_OPEN / WALK_OPEN / STUMBLE_OPEN: 56-byte tracks that step a
// sprite's rectangle through its texture; the walk's numbers are below, by the code that uses them.
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <mutex>
#include <string>
#include <vector>
#include "guest.h"
#include "glyphs.h"

namespace
{
    constexpr int kSide = 1024;
    struct Glyph { uint16_t code, left, top, right, bottom; int8_t offsetLeft, offsetTop; uint8_t flags, advance; };
    std::vector<Glyph> gGlyphs;            // by rising code
    std::vector<uint8_t> gLayers[4];       // by flag bit: 1, 2, 4, 8
    std::once_flag gOnce;
    bool gReady = false;

    uint32_t Be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
    uint16_t Be16(const uint8_t* p) { return uint16_t(p[0] << 8 | p[1]); }

    // One "@UTF" table: where each row's value of a column is, or the one value all rows share.
    struct UtfTable
    {
        const uint8_t* data = nullptr;
        size_t size = 0;
        uint32_t rowsOffset = 0, stringsOffset = 0, dataOffset = 0, rowWidth = 0, rows = 0;
        struct Column { std::string name; uint8_t kind = 0; bool perRow = false; uint32_t at = 0; };   // at: in a row, or in the schema for a shared value
        std::vector<Column> columns;

        static uint32_t Width(uint8_t kind) { switch (kind) { case 0: case 1: return 1; case 2: case 3: return 2; case 4: case 5: case 8: case 0xA: return 4; default: return 8; } }

        bool Parse(const uint8_t* table, size_t length)
        {
            if (length < 0x20 || memcmp(table, "@UTF", 4) != 0) return false;
            data = table; size = length;
            rowsOffset = Be32(table + 8) + 8; stringsOffset = Be32(table + 12) + 8; dataOffset = Be32(table + 16) + 8;
            const uint32_t count = Be16(table + 24);
            rowWidth = Be16(table + 26); rows = Be32(table + 28);
            size_t at = 0x20;
            uint32_t inRow = 0;
            for (uint32_t i = 0; i < count; i++)
            {
                if (at + 5 > length) return false;
                Column column;
                const uint8_t flags = table[at];
                const uint32_t name = Be32(table + at + 1);
                at += 5;
                if (stringsOffset + name < length) column.name = reinterpret_cast<const char*>(table + stringsOffset + name);
                column.kind = flags & 0x0F;
                const uint8_t storage = flags & 0xF0;
                if (storage == 0x30) { column.at = uint32_t(at); at += Width(column.kind); }
                else if (storage == 0x50) { column.perRow = true; column.at = inRow; inRow += Width(column.kind); }
                else column.kind = 0xFF;   // no value
                columns.push_back(column);
            }
            return rowsOffset + size_t(rows) * rowWidth <= length;
        }
        const uint8_t* Value(const char* name, uint32_t row, uint8_t& kind) const
        {
            for (const Column& c : columns)
                if (c.name == name && c.kind != 0xFF) { kind = c.kind; return c.perRow ? data + rowsOffset + size_t(row) * rowWidth + c.at : data + c.at; }
            return nullptr;
        }
        uint64_t Number(const char* name, uint32_t row) const
        {
            uint8_t kind = 0;
            const uint8_t* p = Value(name, row, kind);
            if (!p) return 0;
            switch (Width(kind)) { case 1: return p[0]; case 2: return Be16(p); case 4: return Be32(p); default: return uint64_t(Be32(p)) << 32 | Be32(p + 4); }
        }
        std::string Text(const char* name, uint32_t row) const
        {
            uint8_t kind = 0;
            const uint8_t* p = Value(name, row, kind);
            if (!p || kind != 0xA) return "";
            const uint32_t at = stringsOffset + Be32(p);
            return at < size ? reinterpret_cast<const char*>(data + at) : "";
        }
    };

    // Reads a file of the archive by its folder and name.
    bool ReadFromArchive(FILE* archive, const char* folder, const char* name, std::vector<uint8_t>& out)
    {
        std::vector<uint8_t> head(0x800);
        if (_fseeki64(archive, 0, SEEK_SET) != 0 || fread(head.data(), 1, head.size(), archive) != head.size() || memcmp(head.data(), "CPK ", 4) != 0) return false;
        UtfTable cpk;
        if (!cpk.Parse(head.data() + 0x10, head.size() - 0x10)) return false;
        const uint64_t tocOffset = cpk.Number("TocOffset", 0), contentOffset = cpk.Number("ContentOffset", 0);
        uint8_t chunk[16];
        if (!tocOffset || _fseeki64(archive, int64_t(tocOffset), SEEK_SET) != 0 || fread(chunk, 1, 16, archive) != 16 || memcmp(chunk, "TOC ", 4) != 0) return false;
        const uint32_t tocSize = uint32_t(chunk[8]) | chunk[9] << 8 | chunk[10] << 16 | uint32_t(chunk[11]) << 24;
        if (tocSize < 0x20 || tocSize > (64u << 20)) return false;
        std::vector<uint8_t> toc(tocSize);
        if (fread(toc.data(), 1, toc.size(), archive) != toc.size()) return false;
        UtfTable files;
        if (!files.Parse(toc.data(), toc.size())) return false;
        const uint64_t base = contentOffset && contentOffset < tocOffset ? contentOffset : tocOffset;
        for (uint32_t row = 0; row < files.rows; row++)
        {
            if (_stricmp(files.Text("FileName", row).c_str(), name) != 0 || _stricmp(files.Text("DirName", row).c_str(), folder) != 0) continue;
            const uint64_t size = files.Number("FileSize", row), extracted = files.Number("ExtractSize", row);
            if (!size || size > (16u << 20) || (extracted && extracted != size)) return false;   // (stored as it is, not packed)
            out.resize(size_t(size));
            return _fseeki64(archive, int64_t(files.Number("FileOffset", row) + base), SEEK_SET) == 0 && fread(out.data(), 1, out.size(), archive) == out.size();
        }
        return false;
    }

    // The console's order of pixels in a tiled texture (Xenia, texture_util: TiledOffset2DOuter / Inner).
    uint32_t TiledOuter(uint32_t y, uint32_t width, uint32_t logBytes)
    {
        const uint32_t macro = ((y >> 5) * (width >> 5)) << (logBytes + 7), micro = ((y & 6) << 2) << logBytes;
        return macro + ((micro & ~15u) << 1) + (micro & 15) + ((y & 8) << (3 + logBytes)) + ((y & 1) << 4);
    }
    uint32_t TiledInner(uint32_t x, uint32_t y, uint32_t logBytes, uint32_t outer)
    {
        const uint32_t macro = (x >> 5) << (logBytes + 7), micro = (x & 7) << logBytes;
        const uint32_t offset = outer + (macro + ((micro & ~15u) << 1) + (micro & 15));
        return ((offset & ~511u) << 3) + ((offset & 448) << 2) + (offset & 63) + ((y & 16) << 7) + (((((y & 8) >> 2) + (x >> 3)) & 3) << 6);
    }

    void Load()
    {
        if (g_gameDir.empty()) return;
        FILE* archive = fopen((g_gameDir + "\\media\\layer2.cpk").c_str(), "rb");
        if (!archive) return;
        std::vector<uint8_t> main, picture;
        const bool read = ReadFromArchive(archive, "FONT", "FONT_MAIN.X360.BIN", main) && ReadFromArchive(archive, "FONT", "FONT_VRAM.X360.BIN", picture);
        fclose(archive);
        if (!read || main.size() < 0x100 || memcmp(main.data(), "KPKy", 4) != 0 || picture.size() < 0x1000 + size_t(kSide) * kSide * 4 || memcmp(picture.data(), "KPKy", 4) != 0)
        {
            Log("[font] the game's font was not found in media\\layer2.cpk: the port's own screens use a system font\n");
            return;
        }
        const size_t start = Be32(&main[12]);
        if (start + 0x50 + 256 * 12 > main.size() || memcmp(&main[start], "TNOF", 4) != 0) { Log("[font] the game's font is not in the form expected\n"); return; }
        const uint8_t* font = &main[start];
        const uint32_t count = Be32(font + 4);
        const size_t records = 0x50 + 256 * 12, codes = records + size_t(count) * 16;
        if (count == 0 || count > 20000 || start + codes + size_t(count) * 4 > main.size()) { Log("[font] the game's font is not in the form expected\n"); return; }
        gGlyphs.resize(count);
        for (uint32_t i = 0; i < count; i++)
        {
            const uint8_t* r = font + records + size_t(i) * 16;
            Glyph& g = gGlyphs[i];
            g.code = Be16(font + codes + size_t(i) * 4);
            g.left = Be16(r); g.top = Be16(r + 2); g.right = Be16(r + 4); g.bottom = Be16(r + 6);
            g.offsetLeft = int8_t(r[8]); g.offsetTop = int8_t(r[9]);
            g.flags = r[12]; g.advance = r[13];
            if (g.right > kSide || g.bottom > kSide || g.right < g.left || g.bottom < g.top) g.flags = 0x40;
        }
        std::sort(gGlyphs.begin(), gGlyphs.end(), [](const Glyph& a, const Glyph& b) { return a.code < b.code; });
        static const int kByteOfFlag[4] = { 2, 1, 0, 3 };   // flags 1, 2, 4, 8
        for (auto& layer : gLayers) layer.resize(size_t(kSide) * kSide);
        const uint8_t* pixels = &picture[0x1000];
        for (uint32_t y = 0; y < kSide; y++)
        {
            const uint32_t outer = TiledOuter(y, kSide, 2);
            for (uint32_t x = 0; x < kSide; x++)
            {
                const uint32_t at = TiledInner(x, y, 2, outer);
                for (int f = 0; f < 4; f++) gLayers[f][size_t(y) * kSide + x] = pixels[at + kByteOfFlag[f]];
            }
        }
        gReady = true;
        Log("[font] the game's font: %u glyphs from media\\layer2.cpk\n", count);
    }

    const Glyph* Find(wchar_t c)
    {
        auto it = std::lower_bound(gGlyphs.begin(), gGlyphs.end(), uint16_t(c), [](const Glyph& g, uint16_t code) { return g.code < code; });
        return it != gGlyphs.end() && it->code == uint16_t(c) ? &*it : nullptr;
    }
}

namespace
{
    // Yonah's walk, as the game stores it: 20 pictures in 4 rows of 5 in one texture. The numbers are
    // those of the package's own animation "WALK_OPEN" (2 seconds long, repeating): the cell moves
    // 76 pixels along a row every 0.1 s and 143.75 down every 0.5 s, and is 76 by 143.5.
    constexpr int kWalkColumns = 5, kWalkRows = 4;
    constexpr float kWalkCellWidth = 76.0f, kWalkCellHeight = 143.5f, kWalkRowStep = 143.75f, kWalkFrameSeconds = 0.1f;
    std::vector<uint8_t> gWalk;            // RGBA, as stored (not multiplied by its alpha)
    int gWalkWidth = 0, gWalkHeight = 0;
    std::once_flag gWalkOnce;

    void LoadWalk()
    {
        if (g_gameDir.empty()) return;
        FILE* archive = fopen((g_gameDir + "\\media\\layer1.cpk").c_str(), "rb");
        if (!archive) return;
        std::vector<uint8_t> view, packed;
        const bool read = ReadFromArchive(archive, "2D/LOADING", "LOADING_MOVE.2DV", view) && ReadFromArchive(archive, "2D/LOADING", "LOADING_MOVE.2DP", packed);
        fclose(archive);
        static const char kHeap[4] = { 'H', 'E', 'A', 'P' };
        const auto found = read ? std::search(view.begin(), view.end(), kHeap, kHeap + 4) : view.end();
        if (found == view.end()) { Log("[font] the game's loading animation was not found in media\\layer1.cpk\n"); return; }
        const size_t heap = size_t(found - view.begin());
        if (heap + 32 > view.size()) return;
        const size_t table = heap + Be32(&view[heap + 8]), names = heap + Be32(&view[heap + 12]), headers = heap + Be32(&view[heap + 16]);
        const uint32_t count = Be32(&view[heap + 28]);
        for (uint32_t i = 0; i < count && i < 256; i++)
        {
            const size_t entry = table + size_t(i) * 32;
            if (entry + 32 > view.size() || memcmp(&view[entry], "TX2D", 4) != 0) return;
            const size_t name = names + Be32(&view[entry + 4]), header = headers + Be32(&view[entry + 12]);
            static const char kName[] = "loading_move_uv05";
            if (name + sizeof(kName) > view.size() || memcmp(&view[name], kName, sizeof(kName)) != 0) continue;
            if (header + 0x28 > view.size()) return;
            // The console's own words for the texture: tiled, its row length, its format, its size.
            const uint32_t word0 = Be32(&view[header + 0x1C]), word1 = Be32(&view[header + 0x20]), word2 = Be32(&view[header + 0x24]);
            const uint32_t pitchBlocks = (word0 >> 22 & 0x1FF) * 32 / 4, width = (word2 & 0x1FFF) + 1, height = (word2 >> 13 & 0x1FFF) + 1;
            const size_t dataAt = Be32(&view[entry + 20]), dataSize = Be32(&view[entry + 24]);
            if (!(word0 >> 31) || (word1 & 0x3F) != 0x13 || (word1 >> 6 & 3) != 1 || pitchBlocks < (width + 3) / 4 || width > 2048 || height > 2048 ||
                width < uint32_t(kWalkColumns * kWalkCellWidth) || height < uint32_t((kWalkRows - 1) * kWalkRowStep + kWalkCellHeight) || dataAt + dataSize > packed.size())
            {
                Log("[font] the game's loading animation is not in the form expected\n");
                return;
            }
            gWalk.assign(size_t(width) * height * 4, 0);
            for (uint32_t by = 0; by < (height + 3) / 4; by++)
            {
                const uint32_t outer = TiledOuter(by, pitchBlocks, 4);
                for (uint32_t bx = 0; bx < (width + 3) / 4; bx++)
                {
                    const size_t at = TiledInner(bx, by, 4, outer);
                    if (at + 16 > dataSize) continue;
                    uint8_t block[16];
                    for (int k = 0; k < 16; k++) block[k] = packed[dataAt + at + (k ^ 1)];   // 16-bit words, the console's way round
                    // DXT3: sixteen alphas of four bits, then two colours and sixteen choices between four.
                    const uint32_t c0 = block[8] | block[9] << 8, c1 = block[10] | block[11] << 8;
                    uint8_t colours[4][3];
                    const uint32_t ends[2] = { c0, c1 };
                    for (int e = 0; e < 2; e++)
                    {
                        colours[e][0] = uint8_t((ends[e] >> 11 & 31) * 255 / 31);
                        colours[e][1] = uint8_t((ends[e] >> 5 & 63) * 255 / 63);
                        colours[e][2] = uint8_t((ends[e] & 31) * 255 / 31);
                    }
                    for (int k = 0; k < 3; k++)
                    {
                        colours[2][k] = uint8_t((2 * colours[0][k] + colours[1][k]) / 3);
                        colours[3][k] = uint8_t((colours[0][k] + 2 * colours[1][k]) / 3);
                    }
                    const uint32_t choices = block[12] | block[13] << 8 | block[14] << 16 | uint32_t(block[15]) << 24;
                    for (uint32_t p = 0; p < 16; p++)
                    {
                        const uint32_t x = bx * 4 + p % 4, y = by * 4 + p / 4;
                        if (x >= width || y >= height) continue;
                        uint8_t* out = &gWalk[(size_t(y) * width + x) * 4];
                        memcpy(out, colours[choices >> (2 * p) & 3], 3);
                        out[3] = uint8_t((block[p / 2] >> ((p & 1) * 4) & 15) * 17);
                    }
                }
            }
            gWalkWidth = int(width); gWalkHeight = int(height);
            Log("[font] the game's loading animation: %ux%u from media\\layer1.cpk\n", width, height);
            return;
        }
        Log("[font] the game's loading animation is not in the form expected\n");
    }
}

// Yonah walking, as on the game's loading screens, laid over an RGBA picture: the picture of the
// moment `seconds`, the middle of its foot at (x, bottom), `size` pixels high. Nothing when the
// game's animation could not be read.
void GameWalkerDraw(uint8_t* rgba, int width, int height, float x, float bottom, float size, float seconds, uint8_t alpha)
{
    std::call_once(gWalkOnce, LoadWalk);
    if (gWalk.empty() || size <= 0.0f || seconds < 0.0f) return;
    const int frame = int(seconds / kWalkFrameSeconds) % (kWalkColumns * kWalkRows);
    const float cellLeft = float(frame % kWalkColumns) * kWalkCellWidth, cellTop = float(frame / kWalkColumns) * kWalkRowStep;
    const float scale = size / kWalkCellHeight, left = x - kWalkCellWidth * scale / 2.0f, top = bottom - size;
    for (int py = (std::max)(0, int(floorf(top))); py < (std::min)(height, int(ceilf(bottom))); py++)
        for (int px = (std::max)(0, int(floorf(left))); px < (std::min)(width, int(ceilf(left + kWalkCellWidth * scale))); px++)
        {
            // This pixel in the cell's own pixels; nothing is taken from the cells beside it.
            const float gx = (px + 0.5f - left) / scale - 0.5f, gy = (py + 0.5f - top) / scale - 0.5f;
            const int ix = int(floorf(gx)), iy = int(floorf(gy));
            const float fx = gx - ix, fy = gy - iy;
            float sum[4] = {};
            for (int corner = 0; corner < 4; corner++)
            {
                const int cx = ix + (corner & 1), cy = iy + (corner >> 1);
                if (cx < 0 || cy < 0 || cx >= int(kWalkCellWidth) || cy >= int(kWalkCellHeight)) continue;
                const int sx = int(cellLeft) + cx, sy = int(cellTop + 0.5f) + cy;
                if (sx >= gWalkWidth || sy >= gWalkHeight) continue;
                const uint8_t* texel = &gWalk[(size_t(sy) * gWalkWidth + sx) * 4];
                const float weight = ((corner & 1) ? fx : 1 - fx) * ((corner >> 1) ? fy : 1 - fy) * (texel[3] / 255.0f);
                for (int k = 0; k < 3; k++) sum[k] += texel[k] * weight;
                sum[3] += weight;
            }
            const float cover = sum[3] * (alpha / 255.0f);
            if (cover <= 0.003f) continue;
            uint8_t* out = rgba + (size_t(py) * width + px) * 4;
            for (int k = 0; k < 3; k++) out[k] = uint8_t((std::min)(255.0f, out[k] * (1 - cover) + sum[k] * (alpha / 255.0f) + 0.5f));
        }
}

bool GameFontReady()
{
    std::call_once(gOnce, Load);
    return gReady;
}

float GameFontWidth(const std::wstring& text, float size)
{
    if (!GameFontReady()) return 0.0f;
    float width = 0.0f;
    for (wchar_t c : text) { const Glyph* g = Find(c); width += (g ? g->advance : 10) * size; }
    return width;
}

// Draws one line into an RGBA picture: `x` is the left end, the middle or the right end of the text
// (align 0, 1, 2), `baseline` the row its letters stand on. The colour is laid over what is there by
// the glyphs' coverage times `alpha`; a see-through picture (a label) gets the coverage as its alpha.
void GameFontDraw(uint8_t* rgba, int width, int height, const std::wstring& text, float x, float baseline, float size, uint32_t rgb, uint8_t alpha, int align)
{
    if (!GameFontReady() || size <= 0.0f) return;
    float pen = align == 1 ? x - GameFontWidth(text, size) / 2 : align == 2 ? x - GameFontWidth(text, size) : x;
    const float colour[3] = { float(rgb >> 16 & 255), float(rgb >> 8 & 255), float(rgb & 255) };
    for (wchar_t c : text)
    {
        const Glyph* g = Find(c);
        if (!g) { pen += 10 * size; continue; }
        int layer = -1;
        for (int f = 0; f < 4; f++) if (g->flags == (1 << f)) layer = f;
        if (layer >= 0 && g->right > g->left && g->bottom > g->top)
        {
            const float left = pen + g->offsetLeft * size, top = baseline + g->offsetTop * size;
            const int x0 = (std::max)(0, int(floorf(left))), x1 = (std::min)(width, int(ceilf(left + (g->right - g->left) * size)) + 1);
            const int y0 = (std::max)(0, int(floorf(top))), y1 = (std::min)(height, int(ceilf(top + (g->bottom - g->top) * size)) + 1);
            const uint8_t* source = gLayers[layer].data();
            for (int py = y0; py < y1; py++)
                for (int px = x0; px < x1; px++)
                {
                    // The glyph's pixel under this one, between its four neighbours; outside its rectangle is empty.
                    const float gx = (px + 0.5f - left) / size - 0.5f, gy = (py + 0.5f - top) / size - 0.5f;
                    const int ix = int(floorf(gx)), iy = int(floorf(gy));
                    const float fx = gx - ix, fy = gy - iy;
                    auto at = [&](int ax, int ay) -> float {
                        if (ax < 0 || ay < 0 || ax >= g->right - g->left || ay >= g->bottom - g->top) return 0.0f;
                        return float(source[size_t(g->top + ay) * kSide + g->left + ax]);
                    };
                    const float cover = ((at(ix, iy) * (1 - fx) + at(ix + 1, iy) * fx) * (1 - fy) + (at(ix, iy + 1) * (1 - fx) + at(ix + 1, iy + 1) * fx) * fy) / 255.0f * (alpha / 255.0f);
                    if (cover <= 0.003f) continue;
                    uint8_t* out = rgba + (size_t(py) * width + px) * 4;
                    const float under = out[3] / 255.0f;
                    if (under >= 0.999f)
                        for (int k = 0; k < 3; k++) out[k] = uint8_t(out[k] + (colour[k] - out[k]) * cover + 0.5f);
                    else
                    {
                        const float total = cover + under * (1 - cover);
                        for (int k = 0; k < 3; k++) out[k] = uint8_t((colour[k] * cover + out[k] * under * (1 - cover)) / total + 0.5f);
                        out[3] = uint8_t((std::min)(total, 1.0f) * 255.0f + 0.5f);
                    }
                }
        }
        pen += g->advance * size;
    }
}

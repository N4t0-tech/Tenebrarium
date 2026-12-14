// TerminalScreen — buffer de celdas 2D que abstrae el rendering de texto en Raylib.
// Cada celda almacena un codepoint Unicode, colores fg/bg y flags (negrita, atenuado, invertido).
// El buffer se llena por la lógica de juego/renderer y se vuelca a Raylib en render().

#include "TerminalScreen.hpp"
#include "XpLoader.hpp"
#include <raylib.h>

TerminalScreen::TerminalScreen(int cols, int rows, int cellW, int cellH, Font font,
                               Font fontItalic, int fontH, Font fontLarge, int largeFontH)
    : cols_(cols), rows_(rows), cellW_(cellW), cellH_(cellH),
      fontH_(fontH > 0 ? fontH : cellH),
      largeFontH_(largeFontH > 0 ? largeFontH : fontH_),
      font_(font), fontItalic_(fontItalic), fontLarge_(fontLarge), buf_(cols * rows)
{}

void TerminalScreen::clear() {
    for (auto& c : buf_) {
        c.codepoint = ' ';
        c.fg        = WHITE;
        c.bg        = BLACK;
        c.flags     = 0;
    }
    tiles_.clear();
    largeGlyphs_.clear();
}

void TerminalScreen::putTile(int px, int py, int size, uint8_t cp, Color fg, Color bg) {
    tiles_.push_back({ px, py, size, cp, fg, bg });
}

void TerminalScreen::put(int col, int row, int codepoint,
                         Color fg, Color bg, uint8_t flags) {
    if (!inBounds(col, row)) return;
    Cell& c   = buf_[idx(col, row)];
    c.codepoint = codepoint;
    c.fg        = fg;
    c.bg        = bg;
    c.flags     = flags;
}

// Avanza por los codepoints UTF-8 de la string
int TerminalScreen::putStr(int col, int row, const std::string& utf8,
                           Color fg, Color bg, uint8_t flags) {
    int startCol = col;
    const unsigned char* s = reinterpret_cast<const unsigned char*>(utf8.c_str());
    while (*s) {
        int cp;
        int len;
        if      (*s < 0x80)  { cp = *s;                                    len = 1; }
        else if (*s < 0xE0)  { cp = (*s & 0x1F) << 6  | (s[1] & 0x3F);   len = 2; }
        else if (*s < 0xF0)  { cp = (*s & 0x0F) << 12 | (s[1] & 0x3F) << 6
                                                        | (s[2] & 0x3F);   len = 3; }
        else                 { cp = (*s & 0x07) << 18 | (s[1] & 0x3F) << 12
                                   | (s[2] & 0x3F) << 6 | (s[3] & 0x3F); len = 4; }
        put(col++, row, cp, fg, bg, flags);
        s += len;
    }
    return col - startCol;
}

int TerminalScreen::putLargeStr(int px, int py, const std::string& utf8,
                                Color fg, Color bg, uint8_t flags) {
    const unsigned char* s = reinterpret_cast<const unsigned char*>(utf8.c_str());
    int i = 0;
    while (*s) {
        int cp;
        int len;
        if      (*s < 0x80)  { cp = *s;                                    len = 1; }
        else if (*s < 0xE0)  { cp = (*s & 0x1F) << 6  | (s[1] & 0x3F);   len = 2; }
        else if (*s < 0xF0)  { cp = (*s & 0x0F) << 12 | (s[1] & 0x3F) << 6
                                                     | (s[2] & 0x3F);   len = 3; }
        else                 { cp = (*s & 0x07) << 18 | (s[1] & 0x3F) << 12
                                    | (s[2] & 0x3F) << 6 | (s[3] & 0x3F); len = 4; }
        largeGlyphs_.push_back({px + i * largeCellW(), py, cp, fg, bg, flags});
        i++;
        s += len;
    }
    return i;
}

Color TerminalScreen::dimColor(Color c) {
    return { (uint8_t)(c.r / 2), (uint8_t)(c.g / 2),
             (uint8_t)(c.b / 2), c.a };
}

void TerminalScreen::render(int offsetX, int offsetY) const {
    float fs    = static_cast<float>(fontH_);
    // padY centra el glifo verticalmente cuando fontH < cellH (ocurre en zoom x2/x3)
    int   padY  = (cellH_ - fontH_) / 2;

    // Dos pasadas: primero todos los backgrounds, luego todos los glifos.
    // Así el +1px de solape del background nunca recorta el anti-aliasing
    // de los glifos, eliminando gaps en bordes con caracteres de dibujo de caja.

    // Pasada 1: backgrounds
    for (int row = 0; row < rows_; row++) {
        for (int col = 0; col < cols_; col++) {
            const Cell& c = buf_[idx(col, row)];
            int px = offsetX + col * cellW_;
            int py = offsetY + row * cellH_;

            Color bg = (c.flags & CELL_INVERTED) ? c.fg : c.bg;

            // +1px de solape con la siguiente celda (no en la última) para
            // evitar líneas negras entre texels escalados sin salirse del grid
            int bw = (col < cols_ - 1) ? cellW_ + 1 : cellW_;
            int bh = (row < rows_ - 1) ? cellH_ + 1 : cellH_;
            DrawRectangle(px, py, bw, bh, bg);
        }
    }

    // Pasada 2: glifos
    float g = tileAtlas_.width / 16.0f;
    for (int row = 0; row < rows_; row++) {
        for (int col = 0; col < cols_; col++) {
            const Cell& c = buf_[idx(col, row)];
            if (c.codepoint <= 32) continue;

            int px = offsetX + col * cellW_;
            int py = offsetY + row * cellH_;

            Color fg = c.fg;
            if (c.flags & CELL_INVERTED) fg = c.bg;
            if (c.flags & CELL_DIM)      fg = dimColor(fg);

            int cp = (atlasCells_ && hasTileAtlas()) ? unicodeToCp437(c.codepoint) : -1;
            if (cp > 0) {
                Rectangle src{ (cp % 16) * g, (cp / 16) * g, g, g };
                DrawTexturePro(tileAtlas_, src, { (float)px, (float)py, (float)cellW_, (float)cellH_ },
                               { 0, 0 }, 0.0f, fg);
            } else DrawTextCodepoint(
                (c.flags & CELL_ITALIC) ? fontItalic_ : font_,
                c.codepoint,
                { (float)px, (float)(py + padY) }, fs, fg);

            if (c.flags & CELL_STRIKETHROUGH) {
                int lineY = py + cellH_ / 2;
                DrawRectangle(px, lineY, cellW_, 1, fg);
            }
        }
    }

    // Pasada 3: glifos del atlas CP437
    for (const GlyphTile& t : tiles_) {
        Rectangle dst{ (float)(offsetX + t.x), (float)(offsetY + t.y), (float)t.size, (float)t.size };
        DrawRectangleRec(dst, t.bg);
        if (t.cp == 0 || t.cp == ' ' || !hasTileAtlas()) continue;
        Rectangle src{ (t.cp % 16) * g, (t.cp / 16) * g, g, g };
        DrawTexturePro(tileAtlas_, src, dst, { 0, 0 }, 0.0f, t.fg);
    }

    const Font* largeFont = (fontLarge_.texture.id != 0) ? &fontLarge_ : &font_;
    for (const LargeGlyph& gl : largeGlyphs_) {
        Color bg = (gl.flags & CELL_INVERTED) ? gl.fg : gl.bg;
        int px = offsetX + gl.x;
        int py = offsetY + gl.y;
        DrawRectangle(px, py, largeCellW() + 1, largeCellH() + 1, bg);
        if (gl.codepoint <= 32) continue;
        Color fg = gl.fg;
        if (gl.flags & CELL_INVERTED) fg = gl.bg;
        if (gl.flags & CELL_DIM)      fg = dimColor(fg);
        DrawTextCodepoint(*largeFont, gl.codepoint, { (float)px, (float)py },
                          (float)largeFontH_, fg);
    }
}

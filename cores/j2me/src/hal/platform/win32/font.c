#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "hal/platform/win32/font.h"

#include <stdlib.h>
#include <string.h>

#define SM_FONT_RASTER 32
#define SM_FONT_CACHE 256

struct SmWin32Font {
    HDC dc;
    HBITMAP bitmap;
    HGDIOBJ old_bitmap;
    HFONT font;
    HGDIOBJ old_font;
    uint32_t *bits;
    uint32_t keys[SM_FONT_CACHE];
    SmFontGlyph glyphs[SM_FONT_CACHE];
    unsigned count;
};

static HFONT make_font(void)
{
    static const wchar_t *faces[] = {L"Microsoft YaHei", L"SimSun",
                                     L"MS Gothic", L"Arial Unicode MS"};
    for (size_t i = 0; i < sizeof(faces) / sizeof(faces[0]); i++) {
        HFONT font = CreateFontW(-11, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_TT_PRECIS,
                                 CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                                 DEFAULT_PITCH | FF_DONTCARE, faces[i]);
        if (font != NULL) {
            return font;
        }
    }
    return NULL;
}

SmWin32Font *sm_win32_font_create(void)
{
    SmWin32Font *font = (SmWin32Font *)calloc(1, sizeof(*font));
    if (font == NULL) {
        return NULL;
    }
    HDC screen = GetDC(NULL);
    if (screen == NULL) {
        free(font);
        return NULL;
    }
    font->dc = CreateCompatibleDC(screen);
    ReleaseDC(NULL, screen);
    if (font->dc == NULL) {
        free(font);
        return NULL;
    }
    BITMAPINFO info;
    memset(&info, 0, sizeof(info));
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = SM_FONT_RASTER;
    info.bmiHeader.biHeight = -SM_FONT_RASTER; /* top-down */
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void *bits = NULL;
    font->bitmap = CreateDIBSection(font->dc, &info, DIB_RGB_COLORS, &bits,
                                    NULL, 0);
    if (font->bitmap == NULL || bits == NULL) {
        sm_win32_font_destroy(font);
        return NULL;
    }
    font->bits = (uint32_t *)bits;
    font->old_bitmap = SelectObject(font->dc, font->bitmap);
    font->font = make_font();
    if (font->font == NULL) {
        sm_win32_font_destroy(font);
        return NULL;
    }
    font->old_font = SelectObject(font->dc, font->font);
    SetBkMode(font->dc, TRANSPARENT);
    SetTextColor(font->dc, RGB(255, 255, 255));
    SetTextAlign(font->dc, TA_LEFT | TA_TOP);
    for (unsigned i = 0; i < SM_FONT_CACHE; i++) {
        font->keys[i] = UINT32_MAX;
    }
    return font;
}

void sm_win32_font_destroy(void *user)
{
    SmWin32Font *font = (SmWin32Font *)user;
    if (font == NULL) {
        return;
    }
    if (font->dc != NULL) {
        if (font->old_font != NULL) {
            SelectObject(font->dc, font->old_font);
        }
        if (font->font != NULL) {
            DeleteObject(font->font);
        }
        if (font->old_bitmap != NULL) {
            SelectObject(font->dc, font->old_bitmap);
        }
        if (font->bitmap != NULL) {
            DeleteObject(font->bitmap);
        }
        DeleteDC(font->dc);
    }
    free(font);
}

static bool render_glyph(SmWin32Font *font, uint32_t codepoint,
                         SmFontGlyph *out)
{
    memset(font->bits, 0, SM_FONT_RASTER * SM_FONT_RASTER * sizeof(uint32_t));
    wchar_t character = (wchar_t)codepoint;
    if (!TextOutW(font->dc, 0, 0, &character, 1)) {
        return false;
    }
    int min_x = SM_FONT_RASTER;
    int min_y = SM_FONT_RASTER;
    int max_x = -1;
    int max_y = -1;
    for (int y = 0; y < SM_FONT_RASTER; y++) {
        for (int x = 0; x < SM_FONT_RASTER; x++) {
            uint32_t value = font->bits[y * SM_FONT_RASTER + x];
            if ((value & 0x00FFFFFFu) == 0) {
                continue;
            }
            if (x < min_x) {
                min_x = x;
            }
            if (y < min_y) {
                min_y = y;
            }
            if (x > max_x) {
                max_x = x;
            }
            if (y > max_y) {
                max_y = y;
            }
        }
    }
    memset(out, 0, sizeof(*out));
    if (max_x < min_x || max_y < min_y) {
        /* A space or unsupported code point: keep an empty cell. */
        return codepoint == 0x3000u || codepoint == 0x00A0u;
    }
    int width = max_x - min_x + 1;
    int height = max_y - min_y + 1;
    int offset_x = (SM_FONT_CJK_CELL - (width > SM_FONT_CJK_CELL
                                             ? SM_FONT_CJK_CELL
                                             : width)) /
                   2;
    for (int y = 0; y < SM_FONT_CJK_CELL; y++) {
        int source_y = y;
        if (height > SM_FONT_CJK_CELL) {
            source_y = y * height / SM_FONT_CJK_CELL;
        }
        if (source_y >= height) {
            source_y = height - 1;
        }
        for (int x = 0; x < SM_FONT_CJK_CELL; x++) {
            int source_x = x - offset_x;
            if (width > SM_FONT_CJK_CELL) {
                source_x = x * width / SM_FONT_CJK_CELL;
            }
            if (source_x < 0 || source_x >= width) {
                continue;
            }
            uint32_t value =
                font->bits[(min_y + source_y) * SM_FONT_RASTER + min_x +
                           source_x];
            uint8_t red = (uint8_t)(value >> 16);
            uint8_t green = (uint8_t)(value >> 8);
            uint8_t blue = (uint8_t)value;
            uint8_t alpha = red > green ? red : green;
            if (blue > alpha) {
                alpha = blue;
            }
            out->alpha[y * SM_FONT_CJK_CELL + x] = alpha;
        }
    }
    return true;
}

bool sm_win32_font_glyph(void *user, uint32_t codepoint, SmFontGlyph *out)
{
    SmWin32Font *font = (SmWin32Font *)user;
    if (font == NULL || out == NULL || codepoint < 0x80u) {
        return false;
    }
    unsigned slot = codepoint % SM_FONT_CACHE;
    if (font->keys[slot] == codepoint) {
        *out = font->glyphs[slot];
        return true;
    }
    SmFontGlyph glyph;
    if (!render_glyph(font, codepoint, &glyph)) {
        return false;
    }
    font->keys[slot] = codepoint;
    font->glyphs[slot] = glyph;
    font->count++;
    *out = glyph;
    return true;
}

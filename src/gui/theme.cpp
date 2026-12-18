/*
 * Disgrace - Digital Audio Workstation
 * Copyright (C) 2025  Miroslav Shaltev
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include "theme.h"
#include "../core/engine.h"
#include <wx/colour.h>

namespace disgrace_ns {

namespace {

// Build a named theme; boxtype fields keep their zero defaults (unused).
Theme make_theme(const char* name,
                 uint32_t background, uint32_t foreground,
                 uint32_t selection, uint32_t inactive,
                 uint32_t button_color, uint32_t input_background,
                 uint32_t text_color, uint32_t label_color,
                 uint32_t tracker_bg, uint32_t tracker_text,
                 uint32_t tracker_cursor, uint32_t tracker_row_highlight,
                 uint32_t tracker_lpb_highlight,
                 uint32_t tracker_note, uint32_t tracker_sample,
                 uint32_t tracker_volume, uint32_t tracker_effect,
                 uint32_t selection_color, uint32_t warning_color) {
    Theme t;
    t.name = name;
    t.background = background;
    t.foreground = foreground;
    t.selection = selection;
    t.inactive = inactive;
    t.boxtype = 0;
    t.button_boxtype = 0;
    t.label_boxtype = 0;
    t.button_color = button_color;
    t.input_background = input_background;
    t.text_color = text_color;
    t.label_color = label_color;
    t.scheme = "none";
    t.tracker_bg = tracker_bg;
    t.tracker_text = tracker_text;
    t.tracker_cursor = tracker_cursor;
    t.tracker_row_highlight = tracker_row_highlight;
    t.tracker_lpb_highlight = tracker_lpb_highlight;
    t.tracker_note = tracker_note;
    t.tracker_sample = tracker_sample;
    t.tracker_volume = tracker_volume;
    t.tracker_effect = tracker_effect;
    t.selection_color = selection_color;
    t.warning_color = warning_color;
    return t;
}

} // namespace

std::vector<Theme> ThemeManager::m_themes;
ThemeType ThemeManager::m_current_theme = ThemeType::Classic;
bool ThemeManager::m_initialized = false;

void ThemeManager::init_themes() {
    if (m_initialized) return;

    m_themes.clear();
    m_themes.reserve(static_cast<size_t>(ThemeType::Custom) + 1);

    // Helper argument order: name, background, foreground, selection,
    // inactive, button, input_bg, text, label,
    // tracker_bg, tracker_text, tracker_cursor, tracker_row_highlight,
    // tracker_lpb_highlight, tracker_note, tracker_sample, tracker_volume,
    // tracker_effect, selection_color, warning_color.

    // Modern Dark
    m_themes.push_back(make_theme(
        "Modern Dark",
        0x2D2D2DFF, 0xDCDCDCFF, 0x4B4B4BFF, 0x646464FF,
        0x3C3C3CFF, 0x1E1E1EFF, 0xDCDCDCFF, 0xAAAAAAFF,
        0x121212FF, 0xB0B0B0FF, 0x00A0FFFF, 0x242424FF, 0x1A1A1AFF,
        0x569CD6FF, 0x4EC9B0FF, 0xCE9178FF, 0xC586C0FF,
        0x0078D4FF, 0xFF5555FF));

    // Modern Light
    m_themes.push_back(make_theme(
        "Modern Light",
        0xF3F3F3FF, 0x333333FF, 0xADD6FFFF, 0xCCCCCCFF,
        0xE5E5E5FF, 0xFFFFFFFF, 0x333333FF, 0x666666FF,
        0xFFFFFFFF, 0x333333FF, 0x007ACCFF, 0xF0F7FFFF, 0xF3F3F3FF,
        0x0000FFFF, 0x008000FF, 0xA31515FF, 0xAF5700FF,
        0x007ACCFF, 0xCC0000FF));

    // Classic (FastTracker II inspired)
    m_themes.push_back(make_theme(
        "Classic",
        0xCCCCCCFF, 0x000000FF, 0x808080FF, 0xAAAAAAFF,
        0xCCCCCCFF, 0xFFFFFFFF, 0x000000FF, 0x000000FF,
        0x000000FF, 0xC0C0C0FF, 0xFFFF00FF, 0x404040FF, 0x202020FF,
        0xFFFFFFFF, 0x00FF00FF, 0x00FFFFFF, 0xFFFF00FF,
        0x4040C0FF, 0xCC0000FF));

    // Dracula
    m_themes.push_back(make_theme(
        "Dracula",
        0x282A36FF, 0xF8F8F2FF, 0x44475AFF, 0x6272A4FF,
        0x373A47FF, 0x1E1F29FF, 0xF8F8F2FF, 0xBD93F9FF,
        0x1E1F29FF, 0xF8F8F2FF, 0xFF79C6FF, 0x343746FF, 0x2A2C3AFF,
        0x8BE9FDFF, 0x50FA7BFF, 0xFFB86CFF, 0xBD93F9FF,
        0xBD93F9FF, 0xFF5555FF));

    // Nord
    m_themes.push_back(make_theme(
        "Nord",
        0x2E3440FF, 0xD8DEE9FF, 0x4C566AFF, 0x616E88FF,
        0x3B4252FF, 0x272C36FF, 0xECEFF4FF, 0x88C0D0FF,
        0x272C36FF, 0xD8DEE9FF, 0x88C0D0FF, 0x3B4252FF, 0x2E3440FF,
        0x88C0D0FF, 0xA3BE8CFF, 0xD08770FF, 0xB48EADFF,
        0x5E81ACFF, 0xBF616AFF));

    // Monokai
    m_themes.push_back(make_theme(
        "Monokai",
        0x272822FF, 0xF8F8F2FF, 0x49483EFF, 0x75715EFF,
        0x3E3D32FF, 0x1E1F1CFF, 0xF8F8F2FF, 0xA59F85FF,
        0x1E1F1CFF, 0xF8F8F2FF, 0xF92672FF, 0x31322CFF, 0x272822FF,
        0x66D9EFFF, 0xA6E22EFF, 0xFD971FFF, 0xAE81FFFF,
        0xF92672FF, 0xFF6188FF));

    // Solarized Dark
    m_themes.push_back(make_theme(
        "Solarized Dark",
        0x002B36FF, 0x839496FF, 0x073642FF, 0x586E75FF,
        0x073642FF, 0x00212BFF, 0x93A1A1FF, 0x657B83FF,
        0x00212BFF, 0x839496FF, 0x2AA198FF, 0x073642FF, 0x002B36FF,
        0x268BD2FF, 0x859900FF, 0xB58900FF, 0x6C71C4FF,
        0x268BD2FF, 0xDC322FFF));

    // Solarized Light
    m_themes.push_back(make_theme(
        "Solarized Light",
        0xFDF6E3FF, 0x657B83FF, 0xEEE8D5FF, 0x93A1A1FF,
        0xEEE8D5FF, 0xFFFBF0FF, 0x586E75FF, 0x657B83FF,
        0xFFFBF0FF, 0x586E75FF, 0x2AA198FF, 0xEEE8D5FF, 0xF7F0DDFF,
        0x268BD2FF, 0x859900FF, 0xB58900FF, 0x6C71C4FF,
        0x268BD2FF, 0xDC322FFF));

    // Gruvbox Dark
    m_themes.push_back(make_theme(
        "Gruvbox Dark",
        0x282828FF, 0xEBDBB2FF, 0x504945FF, 0x928374FF,
        0x3C3836FF, 0x1D2021FF, 0xEBDBB2FF, 0xA89984FF,
        0x1D2021FF, 0xEBDBB2FF, 0xFE8019FF, 0x3C3836FF, 0x282828FF,
        0x83A598FF, 0xB8BB26FF, 0xFABD2FFF, 0xD3869BFF,
        0x458588FF, 0xFB4934FF));

    // Gruvbox Light
    m_themes.push_back(make_theme(
        "Gruvbox Light",
        0xFBF1C7FF, 0x3C3836FF, 0xD5C4A1FF, 0x928374FF,
        0xEBDBB2FF, 0xF9F5D7FF, 0x3C3836FF, 0x7C6F64FF,
        0xFFFBEAFF, 0x3C3836FF, 0xAF3A03FF, 0xEBDBB2FF, 0xF2E5BCFF,
        0x076678FF, 0x79740EFF, 0xB57614FF, 0x8F3F71FF,
        0x458588FF, 0x9D0006FF));

    // Tokyo Night
    m_themes.push_back(make_theme(
        "Tokyo Night",
        0x1A1B26FF, 0xC0CAF5FF, 0x33467CFF, 0x565F89FF,
        0x24283BFF, 0x16161EFF, 0xC0CAF5FF, 0x7AA2F7FF,
        0x16161EFF, 0xC0CAF5FF, 0x7DCFFFFF, 0x292E42FF, 0x1F2335FF,
        0x7AA2F7FF, 0x9ECE6AFF, 0xFF9E64FF, 0xBB9AF7FF,
        0x7AA2F7FF, 0xF7768EFF));

    // One Dark
    m_themes.push_back(make_theme(
        "One Dark",
        0x282C34FF, 0xABB2BFFF, 0x3E4451FF, 0x5C6370FF,
        0x353B45FF, 0x21252BFF, 0xABB2BFFF, 0x9DA5B4FF,
        0x21252BFF, 0xABB2BFFF, 0x61AFEFFF, 0x2C313AFF, 0x242830FF,
        0x61AFEFFF, 0x98C379FF, 0xD19A66FF, 0xC678DDFF,
        0x528BFFFF, 0xE06C75FF));

    // Matrix (green phosphor CRT)
    m_themes.push_back(make_theme(
        "Matrix",
        0x0A0F0AFF, 0x33FF33FF, 0x1B3A1BFF, 0x1F7A1FFF,
        0x122612FF, 0x050A05FF, 0x33FF33FF, 0x00AA00FF,
        0x000000FF, 0x33FF33FF, 0xB6FFB6FF, 0x0F200FFF, 0x071207FF,
        0x66FF66FF, 0x33FF33FF, 0x99FF99FF, 0x00CC00FF,
        0x00AA00FF, 0xFF3333FF));

    // Amber (amber phosphor CRT)
    m_themes.push_back(make_theme(
        "Amber CRT",
        0x1A1200FF, 0xFFB000FF, 0x4A3200FF, 0x8A5A00FF,
        0x2E1E00FF, 0x0D0900FF, 0xFFC040FF, 0xCC8400FF,
        0x0A0700FF, 0xFFB000FF, 0xFFE066FF, 0x261A00FF, 0x140D00FF,
        0xFFCC55FF, 0xFFD966FF, 0xFFA000FF, 0xFF8C00FF,
        0xB37400FF, 0xFF4040FF));

    // Custom (placeholder: starts as a copy of Modern Dark)
    m_themes.push_back(m_themes[0]);
    m_themes.back().name = "Custom";

    m_initialized = true;
}

void ThemeManager::apply_theme(ThemeType type) {
    init_themes();
    if (static_cast<size_t>(type) >= m_themes.size())
        type = ThemeType::Classic;
    m_current_theme = type;
}

void ThemeManager::apply_theme(const Theme& theme) {
    init_themes();
    m_current_theme = ThemeType::Custom;
    const size_t custom_idx = static_cast<size_t>(ThemeType::Custom);
    if (custom_idx < m_themes.size()) {
        m_themes[custom_idx] = theme;
        m_themes[custom_idx].name = "Custom";
    }
}

void ThemeManager::apply_theme_and_settings(Engine& engine) {
    init_themes();
    ThemeType type = engine.m_gui_theme;

    size_t idx = static_cast<size_t>(type);
    if (idx >= m_themes.size()) {
        type = ThemeType::Classic;
        idx = static_cast<size_t>(type);
        engine.m_gui_theme = type;
    }
    m_current_theme = type;

    const Theme& theme = m_themes[idx];

    engine.m_gui_theme = type;
    engine.m_bg_color = theme.background;
    engine.m_fg_color = theme.foreground;
    engine.m_button_color = theme.button_color;

    engine.m_tracker_bg = theme.tracker_bg;
    engine.m_tracker_text = theme.tracker_text;
    engine.m_tracker_cursor = theme.tracker_cursor;
    engine.m_tracker_row_highlight = theme.tracker_row_highlight;
    engine.m_tracker_lpb_highlight = theme.tracker_lpb_highlight;
    engine.m_tracker_note = theme.tracker_note;
    engine.m_tracker_sample = theme.tracker_sample;
    engine.m_tracker_volume = theme.tracker_volume;
    engine.m_tracker_effect = theme.tracker_effect;

    engine.m_selection_color = theme.selection_color;
    engine.m_warning_color   = theme.warning_color;
    engine.m_input_bg_color  = theme.input_background;
    engine.m_label_color     = theme.label_color;
}

wxColour ThemeManager::contrastColor(uint32_t bg) {
    uint8_t r = (bg >> 24) & 0xFF;
    uint8_t g = (bg >> 16) & 0xFF;
    uint8_t b = (bg >>  8) & 0xFF;
    // Perceived luminance (sRGB)
    double lum = 0.299 * r + 0.587 * g + 0.114 * b;
    return (lum >= 128.0) ? wxColour(0, 0, 0) : wxColour(255, 255, 255);
}

const std::vector<Theme>& ThemeManager::get_available_themes() {
    init_themes();
    return m_themes;
}

wxColour ThemeManager::toWxColour(uint32_t c) {
    uint8_t a = c & 0xFF;
    if (a == 0) a = 0xFF; // Force opaque if alpha is 0
    return wxColour((c >> 24) & 0xFF, (c >> 16) & 0xFF, (c >> 8) & 0xFF, a);
}

} // namespace disgrace_ns

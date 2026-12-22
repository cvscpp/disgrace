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

#include "wx_tracker_view.h"
#include "theme.h"
#include "wx_main_window.h"
#include "../core/engine.h"
#include "../edit/cmd_edit_block.h"
#include "../instrument/voice_instrument.h"

#include <wx/dcbuffer.h>
#include <wx/dcclient.h>
#include <wx/dcmemory.h>
#include <wx/menu.h>
#include <wx/msgdlg.h>
#include <wx/settings.h>
#include <algorithm>

namespace disgrace_ns {

wxBEGIN_EVENT_TABLE(TrackerView, wxScrolledWindow)
    EVT_PAINT(TrackerView::OnPaint)
    EVT_KEY_DOWN(TrackerView::OnKeyDown)
    EVT_KEY_UP(TrackerView::OnKeyUp)
    EVT_LEFT_DOWN(TrackerView::OnMouseDown)
    EVT_MOTION(TrackerView::OnMouseDrag)
    EVT_LEFT_UP(TrackerView::OnMouseUp)
    EVT_RIGHT_DOWN(TrackerView::OnRightClick)
wxEND_EVENT_TABLE()

namespace {
    // Width of the fixed row-number gutter on the left of the grid. It is
    // drawn in client coordinates so it stays put while the tracks scroll.
    constexpr int kRowGutterW = 40;

    bool is_note_action(Action action) {
        return action == Action::NoteOff || KeyBindings::note_semitone(action) >= 0;
    }

    enum {
        ID_TRANSPOSE_UP1   = wxID_HIGHEST + 200,
        ID_TRANSPOSE_DOWN1,
        ID_TRANSPOSE_UP12,
        ID_TRANSPOSE_DOWN12,
        // Pattern-scope (whole current track in current pattern)
        ID_TRANS_PAT_UP1,
        ID_TRANS_PAT_DOWN1,
        ID_TRANS_PAT_UP12,
        ID_TRANS_PAT_DOWN12,
        // Song-scope (whole track across all patterns)
        ID_TRANS_SONG_UP1,
        ID_TRANS_SONG_DOWN1,
        ID_TRANS_SONG_UP12,
        ID_TRANS_SONG_DOWN12,
        ID_SEL_SUBCOLUMN,
        ID_SEL_TRACK,
        // Join the cursor track into an adjacent track as extra subtracks
        ID_JOIN_PREV,
        ID_JOIN_NEXT,
        // Block clipboard
        ID_EDIT_CUT,
        ID_EDIT_COPY,
        ID_EDIT_PASTE,
        ID_EDIT_DELETE,
        ID_EDIT_SELECT_ALL,
    };
}

static const char* note_names[] = {"C-", "C#", "D-", "D#", "E-", "F-", "F#", "G-", "G#", "A-", "A#", "B-"};

TrackerView::TrackerView(wxWindow* parent, wxWindowID id, Pattern& pattern, Engine& engine)
    : wxScrolledWindow(parent, id), m_engine(engine), m_pattern(&pattern)
{
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    // wxWANTS_CHARS ensures Tab and other special keys reach OnKeyDown
    SetWindowStyle(GetWindowStyle() | wxWANTS_CHARS);
    // Use a fixed-width font for the grid
    SetFont(wxFont(10, wxFONTFAMILY_TELETYPE, wxFONTSTYLE_NORMAL, wxFONTWEIGHT_NORMAL));
    recalculate_size();
}

void TrackerView::recalculate_size() {
    clear_row_cache();
    if (!m_pattern) return;

    int track_count = (int)m_engine.track_count();
    int row_count = (int)m_pattern->row_count();
    int char_w = 8;
    int row_h = 18;
    int header_w = kRowGutterW;

    m_track_ui.clear();
    int cur_x = header_w;
    for (int t = 0; t < track_count; ++t) {
        TrackUI tui;
        tui.x = cur_x;
        int num_cols = (int)m_pattern->column_count(t);
        tui.cols = num_cols;
        // note(4) + sample(3) + vol(3) per col + 2x(fx(3)+param(3))
        tui.w = (int)(num_cols * 10 * char_w + 12 * char_w + 10);
        tui.btn_plus_x = cur_x + tui.w - 20;
        tui.btn_minus_x = cur_x + tui.w - 40;
        m_track_ui.push_back(tui);
        cur_x += tui.w + 10;
    }

    int total_w = cur_x + 50;
    int total_h = 20 + row_count * row_h + 20;
    SetVirtualSize(total_w, total_h);
    SetScrollRate(8, 18);
}

int TrackerView::get_center_row_y() {
    int row_h = 18;
    int h = GetClientSize().GetHeight();
    int center_y = 20 + (h - 20) / 2;
    // Align center_y to row grid
    return ((center_y - 20) / row_h) * row_h + 20;
}

int TrackerView::get_field_at(int track, int x) {
    if (track < 0 || track >= (int)m_track_ui.size() || !m_pattern) return 0;
    int rx = x - m_track_ui[track].x - 2;
    int char_w = 8;
    int char_x = rx / char_w;
    int num_cols = (int)m_pattern->column_count(track);
    
    if (char_x < num_cols * 10) {
        int col = char_x / 10;
        int field_x = char_x % 10;
        if (field_x < 4) return col * 3 + 0; // Note
        if (field_x < 7) return col * 3 + 1; // Sample
        return col * 3 + 2; // Volume
    } else {
        int fx_char_x = char_x - num_cols * 10;
        int fx_field = fx_char_x / 3;
        return num_cols * 3 + std::min(3, fx_field); // 3, 4, 5, 6
    }
}

int TrackerView::get_field_x(int track, int abs_field, int& width) {
    if (track < 0 || track >= (int)m_track_ui.size() || !m_pattern) return 0;
    int num_cols = (int)m_pattern->column_count(track);
    int char_w = 8;
    int x = m_track_ui[track].x + 2;
    if (abs_field < num_cols * 3) {
        int col = abs_field / 3;
        int field = abs_field % 3;
        x += col * 10 * char_w;
        if (field == 0) { width = 3 * char_w; }
        else if (field == 1) { x += 4 * char_w; width = 2 * char_w; }
        else { x += 7 * char_w; width = 2 * char_w; }
    } else {
        x += num_cols * 10 * char_w;
        int fx_field = abs_field - num_cols * 3;
        x += fx_field * 3 * char_w;
        width = 2 * char_w;
    }
    return x;
}

void TrackerView::OnPaint(wxPaintEvent& event) {
    wxAutoBufferedPaintDC dc(this);
    PrepareDC(dc);
    draw(dc);
}

static const wxString& tracker_note_text(uint8_t note) {
    static wxString empty("---");
    static wxString off("OFF");
    static wxString labels[NOTE_MAX + 1];
    static bool ready = false;
    if (!ready) {
        for (int n = 0; n <= NOTE_MAX; ++n)
            labels[n].Printf("%s%d", note_names[n % 12], note_display_octave((uint8_t)n));
        ready = true;
    }
    if (note == NOTE_EMPTY_VALUE) return empty;
    if (note == NOTE_OFF_VALUE) return off;
    if (note <= NOTE_MAX) return labels[note];
    return empty;
}

static const wxString& tracker_hex2(unsigned v) {
    static wxString table[256];
    static bool ready = false;
    if (!ready) {
        for (int i = 0; i < 256; ++i) table[i].Printf("%02X", i);
        ready = true;
    }
    return table[v & 255];
}

static const wxString& tracker_row3(int r) {
    static wxString table[MAX_ROWS];
    static wxString extra;
    static bool ready = false;
    if (!ready) {
        for (size_t i = 0; i < MAX_ROWS; ++i) table[i].Printf("%03zu", i);
        ready = true;
    }
    if (r >= 0 && (size_t)r < MAX_ROWS) return table[r];
    extra.Printf("%03d", r);
    return extra;
}

static const wxString& tracker_dots() {
    static wxString dots("..");
    return dots;
}

void TrackerView::clear_row_cache() {
    m_row_cache.clear();
}

uint32_t TrackerView::compute_style_stamp(const GridColours& col, uint32_t lpb) const {
    auto pack = [](const wxColour& c) -> uint32_t {
        return ((uint32_t)c.Red() << 16) | ((uint32_t)c.Green() << 8) | c.Blue();
    };
    return pack(col.bg) ^ (pack(col.text) << 1) ^ (pack(col.note) << 2)
        ^ (pack(col.sample) << 3) ^ (pack(col.effect) << 4) ^ (pack(col.volume) << 5)
        ^ (pack(col.lpb) << 6) ^ (lpb * 0x9E3779B9u);
}

uint64_t TrackerView::compute_row_stamp(int row) const {
    uint64_t stamp = 14695981039346656037ull;
    auto mix = [&](uint64_t v) {
        stamp ^= v;
        stamp *= 1099511628211ull;
    };
    if (!m_pattern) return stamp;
    int track_count = (int)m_engine.track_count();
    mix((uint64_t)track_count);
    for (int t = 0; t < track_count; ++t) {
        auto* inst = m_engine.track(t).instrument();
        mix(inst ? (uint64_t)inst->type() : 0);
        int cols = (int)m_pattern->column_count(t);
        mix((uint64_t)cols);
        for (int c = 0; c < cols; ++c) {
            const auto& ev = m_pattern->event(t, (size_t)row, (size_t)c);
            mix(ev.note);
            mix(ev.sample_idx);
            mix(ev.volume);
            if (c == 0) {
                mix(ev.effect1);
                mix(ev.param1);
                mix(ev.effect2);
                mix(ev.param2);
            }
        }
    }
    return stamp;
}

bool TrackerView::row_is_hot(int row, int playing_row, bool is_playing) const {
    if (row == m_cursor_row) return true;
    if (is_playing && row == playing_row) return true;
    if (!m_sel_active) return false;
    int min_r = std::min(m_sel_start.row, m_sel_end.row);
    int max_r = std::max(m_sel_start.row, m_sel_end.row);
    return row >= min_r && row <= max_r;
}

void TrackerView::draw_track_cells(wxDC& dc, int t, int r, int ry, bool overlay_only, const GridColours& col) {
    if (!m_pattern || t < 0 || t >= (int)m_track_ui.size()) return;
    auto& track_obj = m_engine.track(t);
    bool is_sampler = track_obj.instrument() && track_obj.instrument()->type() == InstrumentType::Sampler;
    bool is_voice = track_obj.instrument() && track_obj.instrument()->type() == InstrumentType::Voice;
    int num_cols = (int)m_pattern->column_count(t);
    const int row_h = 18;

    auto selected = [&](int field) {
        if (!m_sel_active) return false;
        auto start = std::make_pair(m_sel_start.track, m_sel_start.field);
        auto end = std::make_pair(m_sel_end.track, m_sel_end.field);
        if (start > end) std::swap(start, end);
        int min_r = std::min(m_sel_start.row, m_sel_end.row);
        int max_r = std::max(m_sel_start.row, m_sel_end.row);
        auto pos = std::make_pair(t, field);
        return r >= min_r && r <= max_r && pos >= start && pos <= end;
    };

    auto paint_cell = [&](int field, int cursor_field, bool cursor_col_match, const wxString& text, const wxColour& normal) {
        int f_w = 0;
        int f_x = get_field_x(t, field, f_w);
        bool sel = selected(field);
        bool cur = cursor_col_match && r == m_cursor_row && t == m_cursor_track && m_cursor_field == cursor_field;
        if (overlay_only) {
            if (!sel && !cur) return;
            if (sel) {
                dc.SetBrush(wxBrush(wxSystemSettings::GetColour(wxSYS_COLOUR_HIGHLIGHT)));
                dc.SetPen(wxPen(wxSystemSettings::GetColour(wxSYS_COLOUR_HIGHLIGHT)));
                dc.SetTextForeground(wxSystemSettings::GetColour(wxSYS_COLOUR_HIGHLIGHTTEXT));
            } else {
                dc.SetBrush(wxBrush(col.cursor));
                dc.SetPen(wxPen(col.cursor));
                dc.SetTextForeground(col.bg);
            }
            dc.DrawRectangle(f_x - 1, ry, f_w + 2, row_h);
        } else {
            dc.SetTextForeground(normal);
        }
        dc.DrawText(text, f_x, ry + 2);
    };

    for (int c = 0; c < num_cols; ++c) {
        const auto& ev = m_pattern->event(t, (size_t)r, (size_t)c);
        bool col_match = c == m_cursor_col;
        paint_cell(c * 3 + 0, 0, col_match, tracker_note_text(ev.note),
                   ev.note == 255 ? col.lpb : col.note);

        wxString sample_text = tracker_dots();
        wxColour sample_col = is_sampler ? col.sample : col.sample_dim;
        if (is_voice) {
            // Voice tracks show the phrase index (00..FE) like a normal
            // instrument column; FF/blank is "no index" and renders as "..".
            // Only rows that hold a real note show an index: empty/note-off
            // cells keep the default sample_idx (0) and must stay "..".
            // The phrase text itself is shown/edited in the bottom Text bar.
            if (ev.note != 255 && ev.note != 254 && ev.sample_idx != VOICE_NO_PHRASE)
                sample_text = tracker_hex2(ev.sample_idx);
        } else if (ev.sample_idx != 0) {
            sample_text = tracker_hex2(ev.sample_idx);
        }
        paint_cell(c * 3 + 1, 1, col_match, sample_text, sample_col);

        paint_cell(c * 3 + 2, 2, col_match,
                   ev.volume == 255 ? tracker_dots() : tracker_hex2(ev.volume),
                   col.volume);
    }

    const auto& row_ev = m_pattern->event(t, (size_t)r, 0);
    int fx_base = num_cols * 3;
    paint_cell(fx_base + 0, 3, true, tracker_hex2(row_ev.effect1), col.effect);
    paint_cell(fx_base + 1, 4, true, tracker_hex2(row_ev.param1), col.effect);
    paint_cell(fx_base + 2, 5, true, tracker_hex2(row_ev.effect2), col.effect);
    paint_cell(fx_base + 3, 6, true, tracker_hex2(row_ev.param2), col.effect);
}

void TrackerView::ensure_row_cache(int row, int width, const GridColours& col, uint32_t style, uint32_t lpb) {
    if (row < 0 || !m_pattern || width < 1) return;
    if ((size_t)row >= m_row_cache.size()) m_row_cache.resize((size_t)row + 1);
    uint64_t stamp = compute_row_stamp(row);
    auto& entry = m_row_cache[(size_t)row];
    if (entry.bmp.IsOk() && entry.width == width && entry.stamp == stamp && entry.style == style)
        return;
    const int row_h = 18;
    entry.bmp = wxBitmap(width, row_h);
    if (!entry.bmp.IsOk()) return;
    wxMemoryDC mdc(entry.bmp);
    mdc.SetFont(GetFont());
    mdc.SetBackground(wxBrush(col.bg));
    mdc.Clear();
    if (lpb > 0 && row % (int)lpb == 0) {
        mdc.SetPen(wxPen(col.lpb));
        mdc.DrawLine(0, 0, width, 0);
    }
    mdc.SetTextForeground(col.text);
    mdc.DrawText(tracker_row3(row), 2, 2);
    int track_count = (int)m_engine.track_count();
    for (int t = 0; t < track_count; ++t)
        draw_track_cells(mdc, t, row, 0, false, col);
    entry.stamp = stamp;
    entry.style = style;
    entry.width = width;
}

void TrackerView::draw(wxDC& dc) {
    if (!m_pattern) return;

    int track_count = (int)m_engine.track_count();
    bool cols_changed = false;
    if (track_count == (int)m_track_ui.size()) {
        // Live MIDI recording can add subtracks from the audio thread; the
        // cached widths have to follow or new columns would overlap/clip.
        for (int t = 0; t < track_count; ++t) {
            if (m_track_ui[t].cols != (int)m_pattern->column_count(t)) {
                cols_changed = true;
                break;
            }
        }
    }
    if (track_count != (int)m_track_ui.size() || cols_changed)
        recalculate_size();

    GridColours col;
    col.bg = ThemeManager::toWxColour(m_engine.m_tracker_bg);
    col.text = ThemeManager::toWxColour(m_engine.m_tracker_text);
    col.note = ThemeManager::toWxColour(m_engine.m_tracker_note);
    col.sample = ThemeManager::toWxColour(m_engine.m_tracker_sample);
    col.sample_dim = wxColour(col.sample.Red() / 3, col.sample.Green() / 3, col.sample.Blue() / 3);
    col.effect = ThemeManager::toWxColour(m_engine.m_tracker_effect);
    col.volume = ThemeManager::toWxColour(m_engine.m_tracker_volume);
    col.lpb = ThemeManager::toWxColour(m_engine.m_tracker_lpb_highlight);
    col.cursor = ThemeManager::toWxColour(m_engine.m_tracker_cursor);

    dc.SetFont(GetFont());
    dc.SetBrush(wxBrush(col.bg));
    dc.SetPen(wxPen(col.bg));
    wxSize client_size = GetClientSize();
    wxRect clip_box;
    if (!dc.GetClippingBox(clip_box) || clip_box.IsEmpty())
        clip_box = wxRect(0, 0, client_size.x, client_size.y);
    dc.DrawRectangle(clip_box.x, clip_box.y, clip_box.width, clip_box.height);

    if (track_count == 0) {
        dc.SetTextForeground(*wxWHITE);
        dc.DrawText("No tracks available. Add tracks in Project tab.", 50, 50);
        return;
    }

    const int row_h = 18;
    int row_count = (int)m_pattern->row_count();
    int playing_row = (int)m_engine.current_row();
    bool is_playing = m_engine.transport_state() != TransportState::Stopped;
    int center_row = is_playing ? playing_row : m_cursor_row;
    int center_y = get_center_row_y();
    uint32_t lpb = m_engine.lpb();
    uint32_t style = compute_style_stamp(col, lpb);

    int content_w = kRowGutterW;
    if (!m_track_ui.empty()) {
        const auto& last = m_track_ui.back();
        content_w = last.x + last.w + 8;
    }
    bool use_cache = content_w > 0 && content_w <= 8192;
    int span_w = std::max(content_w, client_size.x);

    wxColour header_bg = ThemeManager::toWxColour(m_engine.m_bg_color);
    wxColour fg = ThemeManager::toWxColour(m_engine.m_fg_color);
    wxColour btn = ThemeManager::toWxColour(m_engine.m_button_color);
    wxColour row_hl = ThemeManager::toWxColour(m_engine.m_tracker_row_highlight);
    wxColour cursor_row_dim(row_hl.Red() / 2, row_hl.Green() / 2, row_hl.Blue() / 2);

    for (int t = 0; t < track_count && t < (int)m_track_ui.size(); ++t) {
        const auto& tui = m_track_ui[t];
        auto& track_obj = m_engine.track(t);
        dc.SetBrush(wxBrush(header_bg));
        dc.SetPen(wxPen(fg));
        dc.DrawRectangle(tui.x, 0, tui.w, 20);
        dc.SetTextForeground(fg);
        dc.DrawText(track_obj.name().substr(0, 10), tui.x + 5, 2);
        dc.SetBrush(wxBrush(btn));
        dc.DrawRectangle(tui.btn_minus_x, 2, 18, 16);
        dc.DrawRectangle(tui.btn_plus_x, 2, 18, 16);
        dc.DrawText("-", tui.btn_minus_x + 5, 2);
        dc.DrawText("+", tui.btn_plus_x + 5, 2);
        dc.SetPen(wxPen(col.lpb));
        dc.DrawLine(tui.x + tui.w + 5, 0, tui.x + tui.w + 5, client_size.y + 200);
    }

    int first = 0;
    int last = row_count;
    if (row_h > 0) {
        first = center_row + (20 - center_y) / row_h - 1;
        last = center_row + (client_size.y + row_h - center_y) / row_h + 1;
        if (first < 0) first = 0;
        if (last > row_count) last = row_count;
    }

    for (int r = first; r < last; ++r) {
        int ry = center_y + (r - center_row) * row_h;
        if (ry + row_h <= 20) continue;
        if (ry > client_size.y) break;
        bool hot = row_is_hot(r, playing_row, is_playing);
        if (use_cache)
            ensure_row_cache(r, content_w, col, style, lpb);
        if (use_cache && !hot && (size_t)r < m_row_cache.size() && m_row_cache[(size_t)r].bmp.IsOk()) {
            dc.DrawBitmap(m_row_cache[(size_t)r].bmp, 0, ry, false);
            continue;
        }

        if (is_playing && r == playing_row) {
            dc.SetBrush(wxBrush(row_hl));
            dc.SetPen(wxPen(row_hl));
            dc.DrawRectangle(0, ry, span_w, row_h);
        }
        if (r == m_cursor_row) {
            const wxColour& cur_row_col = HasFocus() ? row_hl : cursor_row_dim;
            dc.SetBrush(wxBrush(cur_row_col));
            dc.SetPen(wxPen(cur_row_col));
            dc.DrawRectangle(kRowGutterW, ry, span_w, row_h);
        }
        if (lpb > 0 && r % (int)lpb == 0) {
            dc.SetPen(wxPen(col.lpb));
            dc.DrawLine(0, ry, span_w, ry);
        }
        dc.SetTextForeground(col.text);
        dc.DrawText(tracker_row3(r), 2, ry + 2);
        for (int t = 0; t < track_count; ++t) {
            draw_track_cells(dc, t, r, ry, false, col);
            draw_track_cells(dc, t, r, ry, true, col);
        }
    }

    // ── Fixed row-number gutter ──────────────────────────────────────────
    // Row numbers live at the left edge of the (scrollable) virtual grid and
    // used to scroll out of view with the tracks. Repaint them last, in
    // client coordinates, so the gutter stays pinned while the tracks scroll
    // underneath it.
    const wxPoint origin = dc.GetDeviceOrigin();
    dc.SetDeviceOrigin(0, 0);

    // Cover whatever scrolled in beneath the gutter.
    dc.SetBrush(wxBrush(header_bg));
    dc.SetPen(wxPen(header_bg));
    dc.DrawRectangle(0, 0, kRowGutterW, std::min(20, client_size.y));
    if (client_size.y > 20) {
        dc.SetBrush(wxBrush(col.bg));
        dc.SetPen(wxPen(col.bg));
        dc.DrawRectangle(0, 20, kRowGutterW, client_size.y - 20);
    }

    if (row_h > 0) {
        for (int r = first; r < last; ++r) {
            int ry = center_y + (r - center_row) * row_h;
            if (ry + row_h <= 20) continue;
            if (ry > client_size.y) break;
            int cy = ry + origin.y; // virtual -> client (origin.y == -scroll_y)
            if (is_playing && r == playing_row) {
                dc.SetBrush(wxBrush(row_hl));
                dc.SetPen(wxPen(row_hl));
                dc.DrawRectangle(0, cy, kRowGutterW, row_h);
            }
            if (r == m_cursor_row) {
                const wxColour& cur_row_col = HasFocus() ? row_hl : cursor_row_dim;
                dc.SetBrush(wxBrush(cur_row_col));
                dc.SetPen(wxPen(cur_row_col));
                dc.DrawRectangle(0, cy, kRowGutterW, row_h);
            }
            if (lpb > 0 && r % (int)lpb == 0) {
                dc.SetPen(wxPen(col.lpb));
                dc.DrawLine(0, cy, kRowGutterW, cy);
            }
            dc.SetTextForeground(col.text);
            dc.DrawText(tracker_row3(r), 2, cy + 2);
        }
    }

    // Separator between the pinned gutter and the scrolling tracks.
    dc.SetPen(wxPen(col.lpb));
    dc.DrawLine(kRowGutterW, 0, kRowGutterW, client_size.y);

    dc.SetDeviceOrigin(origin.x, origin.y);

    for (int r = 0; r < (int)m_row_cache.size(); ++r) {
        if (std::abs(r - center_row) > 80 && m_row_cache[(size_t)r].bmp.IsOk())
            m_row_cache[(size_t)r] = RowCache();
    }
}

void TrackerView::OnKeyDown(wxKeyEvent& event) {
    int key = normalize_key_for_binding(event.GetKeyCode(), event.GetUnicodeKey());
    int wx_mods = event.GetModifiers();
    int modifiers = 0;
    if (wx_mods & wxMOD_CONTROL) modifiers |= 0x1000;
    if (wx_mods & wxMOD_ALT)     modifiers |= 0x2000;
    if (wx_mods & wxMOD_SHIFT)   modifiers |= 0x4000;

    Action action = m_engine.m_key_bindings.get_action(key, modifiers);
    bool shift = (wx_mods & wxMOD_SHIFT);

    if (m_cursor_track >= (int)m_engine.track_count()) return;
    int num_cols = (int)m_pattern->column_count(m_cursor_track);
    int total_fields = num_cols * 3 + 4;
    int abs_field = (m_cursor_field < 3) ? (m_cursor_col * 3 + m_cursor_field) : (num_cols * 3 + m_cursor_field - 3);

    int old_row = m_cursor_row;
    int old_track = m_cursor_track;
    int old_field = abs_field;

    bool navigated = false;

    switch (key) {
        case WXK_UP:
            // Always move 1 row up (Renoise convention); step only applies after note entry
            m_cursor_row--;
            if (m_cursor_row < 0) m_cursor_row = (int)m_pattern->row_count() - 1;
            navigated = true;
            break;
        case WXK_DOWN:
            // Always move 1 row down (Renoise convention)
            m_cursor_row++;
            if (m_cursor_row >= (int)m_pattern->row_count()) m_cursor_row = 0;
            navigated = true;
            break;
        case WXK_LEFT:
            abs_field--;
            if (abs_field < 0) {
                if (m_cursor_track > 0) {
                    m_cursor_track--;
                    abs_field = (int)m_pattern->column_count(m_cursor_track) * 3 + 4 - 1;
                } else abs_field = 0;
            }
            if (abs_field < (int)m_pattern->column_count(m_cursor_track) * 3) {
                m_cursor_col = abs_field / 3;
                m_cursor_field = abs_field % 3;
            } else {
                m_cursor_col = 0;
                m_cursor_field = 3 + (abs_field - (int)m_pattern->column_count(m_cursor_track) * 3);
            }
            navigated = true;
            break;
        case WXK_RIGHT:
            abs_field++;
            if (abs_field >= total_fields) {
                if (m_cursor_track < (int)m_engine.track_count() - 1) {
                    m_cursor_track++;
                    abs_field = 0;
                } else abs_field = total_fields - 1;
            }
            if (abs_field < (int)m_pattern->column_count(m_cursor_track) * 3) {
                m_cursor_col = abs_field / 3;
                m_cursor_field = abs_field % 3;
            } else {
                m_cursor_col = 0;
                m_cursor_field = 3 + (abs_field - (int)m_pattern->column_count(m_cursor_track) * 3);
            }
            navigated = true;
            break;
        case WXK_TAB:
            // Tab/Shift+Tab: jump to note field of next/previous track (Renoise convention)
            if (shift) {
                if (m_cursor_track > 0) m_cursor_track--;
            } else {
                if (m_cursor_track < (int)m_engine.track_count() - 1) m_cursor_track++;
            }
            m_cursor_col   = 0;
            m_cursor_field = 0;
            navigated = true;
            break;
        case WXK_PAGEUP:
            m_cursor_row = std::max(0, m_cursor_row - 16);
            navigated = true;
            break;
        case WXK_PAGEDOWN:
            m_cursor_row = std::min((int)m_pattern->row_count() - 1, m_cursor_row + 16);
            navigated = true;
            break;
        case WXK_HOME:
            if (wx_mods & wxMOD_CONTROL) {
                // Ctrl+Home: go to very beginning
                m_cursor_track = 0;
                m_cursor_col   = 0;
                m_cursor_field = 0;
                m_cursor_row   = 0;
            } else if (m_cursor_col != 0 || m_cursor_field != 0) {
                // First press: go to first field of this track
                m_cursor_col   = 0;
                m_cursor_field = 0;
            } else {
                // Already at first field: go to row 0
                m_cursor_row = 0;
            }
            navigated = true;
            break;
        case WXK_END:
            if (wx_mods & wxMOD_CONTROL) {
                // Ctrl+End: go to very end
                m_cursor_track = (int)m_engine.track_count() - 1;
                m_cursor_row   = (int)m_pattern->row_count() - 1;
            } else {
                m_cursor_row = (int)m_pattern->row_count() - 1;
            }
            navigated = true;
            break;
        case WXK_DELETE:
            if (m_engine.m_record_enabled.load()) {
                delete_current_field();
            }
            break;
        case WXK_BACK:
            if (m_engine.m_record_enabled.load()) {
                m_pattern->delete_row_track(m_cursor_row, m_cursor_track);
                m_cursor_row--;
                if (m_cursor_row < 0) m_cursor_row = (int)m_pattern->row_count() - 1;
            }
            break;
        case WXK_RETURN: {
            // Check if we're in a voice instrument's text field (field 1)
            if (m_cursor_track < (int)m_engine.track_count() && m_cursor_field == 1) {
                auto& track = m_engine.track(m_cursor_track);
                auto inst = track.instrument();
                if (inst && inst->type() == InstrumentType::Voice) {
                    start_text_edit();
                    return;
                }
            }
            break;
        }
        default: {
            // Handle hex input for fields that support it
            if (m_engine.m_record_enabled.load() && m_cursor_field > 0) {
                int hex_val = -1;
                if (key >= '0' && key <= '9') hex_val = key - '0';
                else if (key >= 'A' && key <= 'F') hex_val = 10 + (key - 'A');
                else if (key >= 'a' && key <= 'f') hex_val = 10 + (key - 'a');

                if (hex_val != -1) {
                    int abs_f = (m_cursor_field < 3) ? (m_cursor_col * 3 + m_cursor_field) : ((int)m_pattern->column_count(m_cursor_track) * 3 + m_cursor_field - 3);
                    uint8_t current_v = m_pattern->get_field(m_cursor_track, m_cursor_row, abs_f);
                    
                    // Simple "shift and add" for 2-digit hex fields
                    uint8_t new_v = (uint8_t)((current_v << 4) | (hex_val & 0x0F));
                    // 255 is the "empty/default" value for the volume column and
                    // for a voice phrase index (VOICE_NO_PHRASE); the first
                    // typed digit replaces it instead of shifting 0xF in.
                    if ((m_cursor_field == 1 || m_cursor_field == 2) && current_v == 255)
                        new_v = (uint8_t)hex_val;

                    if (current_v != new_v) {
                        std::vector<CmdEditBlock::CellEdit> edits;
                        edits.push_back({(size_t)m_cursor_track, (size_t)m_cursor_row, (size_t)abs_f, current_v, new_v});
                        m_engine.undo_stack().execute(std::make_unique<CmdEditBlock>(*m_pattern, edits));
                        Refresh();
                    }
                    return;
                }
            }

            if (!handle_action(action)) {
                event.Skip();
            }
            return;
        }
    }

    if (navigated) {
        if (shift) {
            if (!m_sel_active) { m_sel_active = true; m_sel_start = {old_track, old_row, old_field}; }
            int cur_f = (m_cursor_field < 3) ? (m_cursor_col * 3 + m_cursor_field) : ((int)m_pattern->column_count(m_cursor_track) * 3 + m_cursor_field - 3);
            m_sel_end = {m_cursor_track, m_cursor_row, cur_f};
        } else {
            m_sel_active = false;
        }
    }

    sync_record_track();
    ensure_cursor_visible();
    Refresh();
}

void TrackerView::OnMouseDown(wxMouseEvent& event) {
    if (m_is_editing_text) {
        stop_text_edit(true);
    }
    SetFocus();
    int mx, my;
    CalcUnscrolledPosition(event.GetX(), event.GetY(), &mx, &my);
    // Clicks on the pinned row-number gutter must not select a track that is
    // currently scrolled underneath it.
    const bool over_gutter = event.GetX() < kRowGutterW;

    if (my >= 0 && my < 20) { // Header
        for (size_t t = 0; t < m_track_ui.size() && !over_gutter; ++t) {
            const auto& ui = m_track_ui[t];
            if (mx >= ui.btn_plus_x && mx < ui.btn_plus_x + 18) {
                m_engine.set_track_columns(t, m_engine.track_columns(t) + 1);
                recalculate_size(); Refresh(); return;
            }
            if (mx >= ui.btn_minus_x && mx < ui.btn_minus_x + 18) {
                size_t current = m_engine.track_columns(t);
                if (current > 1) { m_engine.set_track_columns(t, current - 1); recalculate_size(); Refresh(); }
                return;
            }
        }
    } else {
        int row_h = 18;
        int center_y = get_center_row_y();
        bool is_playing = m_engine.transport_state() != TransportState::Stopped;
        int center_row = is_playing ? (int)m_engine.current_row() : m_cursor_row;

        int row = center_row + (my - center_y) / row_h;
        row = std::max(0, std::min((int)m_pattern->row_count() - 1, row));
        m_cursor_row = row;

        int track = -1;
        if (!over_gutter) {
            for (size_t t = 0; t < m_track_ui.size(); ++t) {
                if (mx >= m_track_ui[t].x && mx < m_track_ui[t].x + m_track_ui[t].w) { track = (int)t; break; }
            }
        }
        if (track != -1) m_cursor_track = track;
        
        int field = over_gutter ? 0 : get_field_at(m_cursor_track, mx);
        int num_cols = (int)m_pattern->column_count(m_cursor_track);
        if (field < num_cols * 3) {
            m_cursor_col = field / 3;
            m_cursor_field = field % 3;
        } else {
            m_cursor_col = 0;
            m_cursor_field = 3 + (field - num_cols * 3);
        }

        if (event.ShiftDown()) {
            if (!m_sel_active) { 
                m_sel_active = true; 
                m_sel_start = {m_cursor_track, m_cursor_row, field};
            }
            m_sel_end = {m_cursor_track, m_cursor_row, field};
        } else { m_sel_active = false; }
        
        m_selecting = true;
        if (!event.ShiftDown()) {
            m_sel_start = {m_cursor_track, m_cursor_row, field};
            m_sel_end = {m_cursor_track, m_cursor_row, field};
        }
        
        sync_record_track();
        ensure_cursor_visible();
        Refresh();
    }
}

void TrackerView::OnMouseDrag(wxMouseEvent& event) {
    if (m_selecting) {
        int mx, my;
        CalcUnscrolledPosition(event.GetX(), event.GetY(), &mx, &my);
        int row_h = 18;
        int center_y = get_center_row_y();
        bool is_playing = m_engine.transport_state() != TransportState::Stopped;
        int center_row = is_playing ? (int)m_engine.current_row() : m_cursor_row;

        int row = center_row + (my - center_y) / row_h;
        row = std::max(0, std::min((int)m_pattern->row_count() - 1, row));
        
        int track = 0;
        if (event.GetX() >= kRowGutterW) {
            for (size_t t = 0; t < m_track_ui.size(); ++t) {
                if (mx >= m_track_ui[t].x && mx < m_track_ui[t].x + m_track_ui[t].w) { track = (int)t; break; }
            }
        }

        int field = (event.GetX() < kRowGutterW) ? 0 : get_field_at(track, mx);

        if (!m_sel_active) { m_sel_active = true; }
        m_sel_end = {track, row, field};
        Refresh();
    }
}

void TrackerView::OnMouseUp(wxMouseEvent& event) {
    m_selecting = false;
}

void TrackerView::set_current_row(int row) {
    if (row == m_cursor_row) {
        return;
    }
    m_cursor_row = row;
    clamp_cursor();
    Refresh();
}

void TrackerView::set_pattern(Pattern& pattern) {
    m_pattern = &pattern;
    clear_row_cache();
    recalculate_size();
    Refresh();
}

void TrackerView::ensure_cursor_visible() {
    // Horizontal scrolling:
    if (m_cursor_track < (int)m_track_ui.size()) {
        int tx = m_track_ui[m_cursor_track].x;
        int tw = m_track_ui[m_cursor_track].w;
        int x, y;
        GetViewStart(&x, &y);
        int xu, yu;
        GetScrollPixelsPerUnit(&xu, &yu);
        int vx = x * xu;
        int vw = GetClientSize().x;

        // Keep the cursor track clear of the fixed row-number gutter: the
        // track's left edge must sit at least kRowGutterW pixels in from the
        // viewport's left edge.
        int left_limit = vx + kRowGutterW;
        if (tx < left_limit) Scroll(std::max(0, tx - kRowGutterW) / xu, y);
        else if (tx + tw > vx + vw) Scroll((tx + tw - vw + 20) / xu, y);
    }
}

void TrackerView::delete_current_field() {
    if (!m_pattern) return;
    int abs_f = (m_cursor_field < 3) ? (m_cursor_col * 3 + m_cursor_field) : ((int)m_pattern->column_count(m_cursor_track) * 3 + m_cursor_field - 3);
    uint8_t old_v = m_pattern->get_field(m_cursor_track, m_cursor_row, abs_f);
    uint8_t new_v = 0;
    if (m_cursor_field == 0) new_v = 255;
    else if (m_cursor_field == 2) new_v = 255;
    else if (m_cursor_field == 1 && m_cursor_track >= 0 &&
             m_cursor_track < (int)m_engine.track_count()) {
        // Cleared voice phrase index means "no index", not phrase 00.
        auto* inst = m_engine.track((size_t)m_cursor_track).instrument();
        if (inst && inst->type() == InstrumentType::Voice) new_v = VOICE_NO_PHRASE;
    }

    if (old_v != new_v) {
        std::vector<CmdEditBlock::CellEdit> edits;
        edits.push_back({(size_t)m_cursor_track, (size_t)m_cursor_row, (size_t)abs_f, old_v, new_v});
        m_engine.undo_stack().execute(std::make_unique<CmdEditBlock>(*m_pattern, edits));
        Refresh();
    }
}

void TrackerView::clamp_cursor() {
    if (m_pattern) {
        if (m_cursor_row < 0) m_cursor_row = 0;
        if (m_cursor_row >= (int)m_pattern->row_count()) m_cursor_row = (int)m_pattern->row_count() - 1;
        if (m_cursor_track < 0) m_cursor_track = 0;
        if (m_cursor_track >= (int)m_engine.track_count()) m_cursor_track = (int)m_engine.track_count() - 1;
    }
    sync_record_track();
}

void TrackerView::sync_record_track() {
    if (m_engine.track_count() == 0) return;
    int t = m_cursor_track;
    if (t < 0) t = 0;
    if (t >= (int)m_engine.track_count()) t = (int)m_engine.track_count() - 1;
    m_engine.set_record_track((size_t)t);
}

void TrackerView::insert_note(uint8_t note) {
    if (!m_pattern) return;
    int target_row = m_cursor_row;
    if (m_engine.is_playing() && m_engine.m_record_enabled.load()) {
        target_row = (int)m_engine.current_row();
    }

    uint8_t final_note = note;
    if (note != NOTE_OFF_VALUE) {
        // Octave numbering follows Renoise/MIDI convention (Oct 4 + C =
        // C-4 = value 60 = 261.6 Hz): the key semitone sits one octave
        // above the raw base multiple, matching the documented keyboard
        // layout (lower row C4-B4) and the tracker labels.  The keys cover
        // C-0..B-9 over Oct 0..9; at the very top the upper row clamps to
        // B-9 instead of collapsing several keys onto one note.
        int octave_note = note + (m_engine.base_octave() + 1) * 12;
        final_note = note_clamp(octave_note);
    }

    if (m_engine.m_record_enabled.load()) {
        std::vector<CmdEditBlock::CellEdit> edits;
        int abs_note = m_cursor_col * 3 + 0;
        uint8_t old_note = m_pattern->get_field(m_cursor_track, target_row, abs_note);
        if (old_note != final_note)
            edits.push_back({(size_t)m_cursor_track, (size_t)target_row, (size_t)abs_note, old_note, final_note});

        // A note typed into a fresh voice-track cell defaults to "no phrase
        // index" (VOICE_NO_PHRASE) rather than 0, so it inherits the phrase
        // that is currently playing instead of implicitly selecting phrase 00.
        auto* inst = m_engine.track(m_cursor_track).instrument();
        if (inst && inst->type() == InstrumentType::Voice &&
            final_note != NOTE_OFF_VALUE && old_note == 255) {
            int abs_samp = m_cursor_col * 3 + 1;
            uint8_t old_samp = m_pattern->get_field(m_cursor_track, target_row, abs_samp);
            if (old_samp == 0)
                edits.push_back({(size_t)m_cursor_track, (size_t)target_row, (size_t)abs_samp, old_samp, VOICE_NO_PHRASE});
        }

        if (!edits.empty())
            m_engine.undo_stack().execute(std::make_unique<CmdEditBlock>(*m_pattern, edits));

        if (!m_engine.is_playing()) {
            m_cursor_row = std::min((int)m_pattern->row_count() - 1, m_cursor_row + (int)m_engine.step_size());
        }
    }

    if (m_preview_active && (m_preview_track != m_cursor_track || m_preview_col != m_cursor_col || m_preview_note != final_note)) {
        m_engine.stop_preview((size_t)m_preview_track, (size_t)m_preview_col);
        m_preview_active = false;
    }
    m_engine.preview_note(m_cursor_track, final_note, m_cursor_col);
    m_preview_active = true;
    m_preview_track = m_cursor_track;
    m_preview_col = m_cursor_col;
    m_preview_note = final_note;
    Refresh();
}

bool TrackerView::handle_action(Action action) {
    // Notes go through the shared action -> semitone table, so the tracker
    // and the instrument-tab keyboard can never drift apart.
    if (action == Action::NoteOff) {
        insert_note(NOTE_OFF_VALUE);
        ensure_cursor_visible();
        Refresh();
        return true;
    }
    if (const int semitone = KeyBindings::note_semitone(action); semitone >= 0) {
        insert_note((uint8_t)semitone);
        ensure_cursor_visible();
        Refresh();
        return true;
    }

    switch (action) {
        case Action::Undo: m_engine.undo_stack().undo(); Refresh(); return true;
        case Action::Redo: m_engine.undo_stack().redo(); Refresh(); return true;

        case Action::Copy: {
            if (!m_sel_active) return true;
            auto& clip = m_engine.clipboard();
            clip.cells.clear();
            auto start = std::make_pair(m_sel_start.track, m_sel_start.field);
            auto end = std::make_pair(m_sel_end.track, m_sel_end.field);
            if (start > end) std::swap(start, end);
            int min_r = std::min(m_sel_start.row, m_sel_end.row);
            int max_r = std::max(m_sel_start.row, m_sel_end.row);
            clip.width_tracks = end.first - start.first + 1;
            clip.height_rows = max_r - min_r + 1;
            for (int t = start.first; t <= end.first; ++t) {
                int total_f = (int)m_pattern->column_count(t) * 3 + 4;
                for (int r = min_r; r <= max_r; ++r) {
                    for (int f = 0; f < total_f; ++f) {
                        auto cur_pos = std::make_pair(t, f);
                        if (cur_pos >= start && cur_pos <= end) {
                            uint8_t val = m_pattern->get_field(t, r, f);
                            clip.cells.push_back({t - start.first, r - min_r, f, val});
                        }
                    }
                }
            }
            return true;
        }
        case Action::Cut: {
            if (!m_sel_active) return true;
            handle_action(Action::Copy);
            handle_action(Action::Clear);
            return true;
        }
        case Action::Paste: {
            const auto& clip = m_engine.clipboard();
            if (clip.cells.empty()) return true;
            std::vector<CmdEditBlock::CellEdit> edits;
            for (const auto& cell : clip.cells) {
                int target_t = m_cursor_track + cell.rel_track;
                int target_r = m_cursor_row + cell.rel_row;
                int target_f = cell.abs_field;
                if (target_t < (int)m_engine.track_count() && target_r < (int)m_pattern->row_count()) {
                    int total_f = (int)m_pattern->column_count(target_t) * 3 + 4;
                    if (target_f < total_f) {
                        uint8_t old_v = m_pattern->get_field(target_t, target_r, target_f);
                        if (old_v != cell.value)
                            edits.push_back({(size_t)target_t, (size_t)target_r, (size_t)target_f, old_v, cell.value});
                    }
                }
            }
            if (!edits.empty()) {
                m_engine.undo_stack().execute(std::make_unique<CmdEditBlock>(*m_pattern, edits));
                Refresh();
            }
            return true;
        }

        case Action::JumpToRow0:  m_cursor_row = 0; Refresh(); return true;
        case Action::JumpToRow16: m_cursor_row = 16; clamp_cursor(); Refresh(); return true;
        case Action::JumpToRow32: m_cursor_row = 32; clamp_cursor(); Refresh(); return true;
        case Action::JumpToRow48: m_cursor_row = 48; clamp_cursor(); Refresh(); return true;

        case Action::JumpToNextColumn: {
            int num_cols = (int)m_pattern->column_count(m_cursor_track);
            m_cursor_col++;
            if (m_cursor_col >= num_cols) {
                m_cursor_col = 0;
                m_cursor_track++;
                if (m_cursor_track >= (int)m_engine.track_count()) m_cursor_track = 0;
            }
            m_cursor_field = 0;
            sync_record_track();
            ensure_cursor_visible(); Refresh(); return true;
        }
        case Action::JumpToPrevColumn: {
            m_cursor_col--;
            if (m_cursor_col < 0) {
                m_cursor_track--;
                if (m_cursor_track < 0) m_cursor_track = (int)m_engine.track_count() - 1;
                m_cursor_col = (int)m_pattern->column_count(m_cursor_track) - 1;
            }
            m_cursor_field = 0;
            sync_record_track();
            ensure_cursor_visible(); Refresh(); return true;
        }

        case Action::IncPatternIndex: {
            size_t pos = m_engine.m_edit_order_pos.load();
            auto order = m_engine.order_list();
            if (pos < order.size()) {
                if (order[pos] < m_engine.pattern_count() - 1) {
                    order[pos]++;
                    m_engine.set_order(order);
                    m_engine.set_active_pattern(order[pos]);
                    set_pattern(m_engine.pattern());
                    Refresh();
                }
            }
            return true;
        }
        case Action::DecPatternIndex: {
            size_t pos = m_engine.m_edit_order_pos.load();
            auto order = m_engine.order_list();
            if (pos < order.size()) {
                if (order[pos] > 0) {
                    order[pos]--;
                    m_engine.set_order(order);
                    m_engine.set_active_pattern(order[pos]);
                    set_pattern(m_engine.pattern());
                    Refresh();
                }
            }
            return true;
        }

        case Action::SelectAll:
            m_sel_active = true;
            m_sel_start = {0, 0, 0};
            m_sel_end = {(int)m_engine.track_count() - 1, (int)m_pattern->row_count() - 1, (int)m_pattern->column_count(m_engine.track_count() - 1) * 3 + 3};
            Refresh();
            return true;

        case Action::Clear:
            if (m_sel_active) {
                std::vector<CmdEditBlock::CellEdit> edits;
                auto start = std::make_pair(m_sel_start.track, m_sel_start.field);
                auto end = std::make_pair(m_sel_end.track, m_sel_end.field);
                if (start > end) std::swap(start, end);
                int min_r = std::min(m_sel_start.row, m_sel_end.row);
                int max_r = std::max(m_sel_start.row, m_sel_end.row);

                for (int t = start.first; t <= end.first; ++t) {
                    int num_cols = (int)m_pattern->column_count(t);
                    int total_f = num_cols * 3 + 4;
                    for (int r = min_r; r <= max_r; ++r) {
                        for (int f = 0; f < total_f; ++f) {
                            auto cur_pos = std::make_pair(t, f);
                            if (cur_pos >= start && cur_pos <= end) {
                                uint8_t old_v = m_pattern->get_field(t, r, f);
                                uint8_t new_v = 0;
                                if (f < num_cols * 3) {
                                    if (f % 3 == 0) new_v = 255; // Note
                                    else if (f % 3 == 2) new_v = 255; // Vol
                                }
                                if (old_v != new_v)
                                    edits.push_back({(size_t)t, (size_t)r, (size_t)f, old_v, new_v});
                            }
                        }
                    }
                }
                if (!edits.empty()) {
                    m_engine.undo_stack().execute(std::make_unique<CmdEditBlock>(*m_pattern, edits));
                    Refresh();
                }
                return true;
            } else if (m_engine.m_record_enabled.load()) {
                delete_current_field();
                return true;
            }
            break;

        case Action::InsertRow:
            if (m_engine.m_record_enabled.load()) {
                m_pattern->insert_row_track(m_cursor_row, m_cursor_track);
                Refresh(); return true;
            }
            break;
        case Action::DeleteRow:
            if (m_engine.m_record_enabled.load()) {
                m_pattern->delete_row_track(m_cursor_row, m_cursor_track);
                m_cursor_row--;
                if (m_cursor_row < 0) m_cursor_row = (int)m_pattern->row_count() - 1;
                Refresh(); return true;
            }
            break;

        case Action::InsertPattern:
            m_engine.add_pattern_to_order();
            Refresh(); return true;
        case Action::DeletePattern: {
            size_t pos = m_engine.m_edit_order_pos.load();
            m_engine.remove_pattern_from_order(pos);
            if (pos >= m_engine.m_order.size() && pos > 0) m_engine.m_edit_order_pos.store(pos - 1);
            if (!m_engine.m_order.empty()) m_engine.set_active_pattern(m_engine.m_order[m_engine.m_edit_order_pos.load()]);
            set_pattern(m_engine.pattern());
            Refresh(); return true;
        }
        case Action::DuplicatePattern: {
            size_t pos = m_engine.m_edit_order_pos.load();
            m_engine.copy_pattern_in_order(pos);
            Refresh(); return true;
        }

        default: return false;
    }

    return false;
}

void TrackerView::OnKeyUp(wxKeyEvent& event) {
    int key = normalize_key_for_binding(event.GetKeyCode(), event.GetUnicodeKey());
    int wx_mods = event.GetModifiers();
    int modifiers = 0;
    if (wx_mods & wxMOD_CONTROL) modifiers |= 0x1000;
    if (wx_mods & wxMOD_ALT)     modifiers |= 0x2000;
    if (wx_mods & wxMOD_SHIFT)   modifiers |= 0x4000;

    Action action = m_engine.m_key_bindings.get_action(key, modifiers);
    if (is_note_action(action) && m_preview_active && m_preview_track >= 0 && m_preview_col >= 0) {
        m_engine.stop_preview((size_t)m_preview_track, (size_t)m_preview_col);
        m_preview_active = false;
        m_preview_track = -1;
        m_preview_col = -1;
        m_preview_note = 255;
    }
    event.Skip();
}

uint8_t TrackerView::ensure_voice_phrase_index(int track, int row, int col,
                                               const std::string& text) {
    if (!m_pattern || track < 0 || track >= (int)m_engine.track_count())
        return VOICE_NO_PHRASE;
    auto* inst = m_engine.track((size_t)track).instrument();
    if (!inst || inst->type() != InstrumentType::Voice) return VOICE_NO_PHRASE;
    auto* voice = static_cast<VoiceInstrument*>(inst);

    uint8_t idx = m_pattern->event((size_t)track, (size_t)row, (size_t)col).sample_idx;
    if (idx != VOICE_NO_PHRASE) return idx;
    if (text.empty()) return VOICE_NO_PHRASE; // keep "no index"

    // Lowest unused phrase (0..254); if every slot has text, reuse phrase 00.
    uint8_t n = 0;
    while (n < VOICE_NO_PHRASE && !voice->get_text(n).empty()) ++n;
    if (n >= VOICE_NO_PHRASE) n = 0;
    m_pattern->event((size_t)track, (size_t)row, (size_t)col).sample_idx = n;
    m_engine.mark_dirty();
    return n;
}

void TrackerView::start_text_edit() {
    if (m_is_editing_text) return;
    
    auto& track = m_engine.track(m_cursor_track);
    auto inst = track.instrument();
    if (!inst || inst->type() != InstrumentType::Voice) return;
    
    VoiceInstrument* voice = static_cast<VoiceInstrument*>(inst);
    const auto& ev = m_pattern->event(m_cursor_track, m_cursor_row, m_cursor_col);
    // A note with "no index" has no phrase yet: start the editor empty.
    std::string current_text = (ev.sample_idx == VOICE_NO_PHRASE)
                                   ? std::string()
                                   : voice->get_text(ev.sample_idx);
    
    int fw = 0;
    int abs_f = m_cursor_col * 3 + 1;
    int fx = get_field_x(m_cursor_track, abs_f, fw);
    
    int row_h = 18;
    int center_y = get_center_row_y();
    bool is_playing = m_engine.transport_state() != TransportState::Stopped;
    int center_row = is_playing ? (int)m_engine.current_row() : m_cursor_row;
    int ry = center_y + (m_cursor_row - center_row) * row_h;
    
    // Position text editor over the field
    // Map to unscrolled client coordinates
    int ux, uy;
    CalcScrolledPosition(fx, ry, &ux, &uy);
    
    if (!m_text_editor) {
        m_text_editor = new wxTextCtrl(this, wxID_ANY, "", wxPoint(ux, uy), wxSize(fw + 20, row_h), wxTE_PROCESS_ENTER | wxBORDER_NONE);
        m_text_editor->Bind(wxEVT_TEXT_ENTER, &TrackerView::on_text_enter, this);
        m_text_editor->Bind(wxEVT_KILL_FOCUS, &TrackerView::on_text_kill_focus, this);
    } else {
        m_text_editor->SetPosition(wxPoint(ux, uy));
        m_text_editor->SetSize(wxSize(fw + 40, row_h)); // Give it some extra width for typing
    }
    
    m_text_editor->SetValue(wxString::FromUTF8(current_text));
    m_text_editor->SetSelection(-1, -1); // Select all
    m_text_editor->Show();
    m_text_editor->SetFocus();
    
    m_is_editing_text = true;
}

void TrackerView::stop_text_edit(bool apply) {
    if (!m_is_editing_text || !m_text_editor) return;
    
    if (apply) {
        std::string new_text = m_text_editor->GetValue().ToStdString();
        auto& track = m_engine.track(m_cursor_track);
        auto inst = track.instrument();
        if (inst && inst->type() == InstrumentType::Voice) {
            VoiceInstrument* voice = static_cast<VoiceInstrument*>(inst);
            // Typing text on a note that has no phrase index assigns it the
            // lowest free phrase so the text is actually reachable.
            uint8_t idx = ensure_voice_phrase_index(m_cursor_track, m_cursor_row,
                                                    m_cursor_col, new_text);
            if (idx != VOICE_NO_PHRASE)
                voice->set_text(new_text, idx);
        }
    }
    
    m_text_editor->Hide();
    m_is_editing_text = false;
    SetFocus();
    Refresh();
}

void TrackerView::on_text_enter(wxCommandEvent& event) {
    stop_text_edit(true);
    // Move to next row after Enter
    m_cursor_row = std::min((int)m_pattern->row_count() - 1, m_cursor_row + (int)m_engine.step_size());
    ensure_cursor_visible();
    Refresh();
}

void TrackerView::on_text_kill_focus(wxFocusEvent& event) {
    stop_text_edit(true);
}

void TrackerView::OnRightClick(wxMouseEvent& event) {
    if (!m_pattern) return;
    SetFocus();

    // Translate mouse to pattern cell
    int mx, my;
    CalcUnscrolledPosition(event.GetX(), event.GetY(), &mx, &my);
    const bool over_gutter = event.GetX() < kRowGutterW;

    if (my >= 20) {
        int row_h = 18;
        int center_y = get_center_row_y();
        bool is_playing = m_engine.transport_state() != TransportState::Stopped;
        int center_row = is_playing ? (int)m_engine.current_row() : m_cursor_row;
        int row = center_row + (my - center_y) / row_h;
        row = std::max(0, std::min((int)m_pattern->row_count() - 1, row));
        m_cursor_row = row;

        if (!over_gutter) {
            for (size_t t = 0; t < m_track_ui.size(); ++t) {
                if (mx >= m_track_ui[t].x && mx < m_track_ui[t].x + m_track_ui[t].w) {
                    m_cursor_track = (int)t; break;
                }
            }
        }
        int field = over_gutter ? 0 : get_field_at(m_cursor_track, mx);
        int num_cols = (int)m_pattern->column_count(m_cursor_track);
        if (field < num_cols * 3) {
            m_cursor_col = field / 3;
            m_cursor_field = field % 3;
        } else {
            m_cursor_col = 0;
            m_cursor_field = 3 + (field - num_cols * 3);
        }
        sync_record_track();
        Refresh();
    }

    wxMenu menu;

    // Edit sub-menu: block clipboard ops (same actions as Ctrl+X/C/V,
    // Delete and Ctrl+A). Cut/Copy/Delete need an active selection,
    // Paste needs clipboard content.
    const bool has_sel = m_sel_active;
    const bool has_clip = !m_engine.clipboard().cells.empty();
    menu.Append(ID_EDIT_CUT, wxT("Cut\tCtrl+X"));
    menu.Append(ID_EDIT_COPY, wxT("Copy\tCtrl+C"));
    menu.Append(ID_EDIT_PASTE, wxT("Paste\tCtrl+V"));
    menu.Append(ID_EDIT_DELETE, wxT("Delete"));
    menu.Append(ID_EDIT_SELECT_ALL, wxT("Select All\tCtrl+A"));
    menu.Enable(ID_EDIT_CUT, has_sel);
    menu.Enable(ID_EDIT_COPY, has_sel);
    menu.Enable(ID_EDIT_PASTE, has_clip);
    menu.Enable(ID_EDIT_DELETE, has_sel);

    menu.AppendSeparator();

    // Transpose sub-menu — three sections: Selection / Pattern / Song
    wxMenu* trans_menu = new wxMenu;

    if (m_sel_active) {
        trans_menu->Append(ID_TRANSPOSE_UP1,    wxT("Selection +1 Semitone"));
        trans_menu->Append(ID_TRANSPOSE_DOWN1,  wxT("Selection -1 Semitone"));
        trans_menu->Append(ID_TRANSPOSE_UP12,   wxT("Selection +12 Semitones (Octave Up)"));
        trans_menu->Append(ID_TRANSPOSE_DOWN12, wxT("Selection -12 Semitones (Octave Down)"));
        trans_menu->AppendSeparator();
    }

    trans_menu->Append(ID_TRANS_PAT_UP1,    wxT("Pattern Track +1 Semitone"));
    trans_menu->Append(ID_TRANS_PAT_DOWN1,  wxT("Pattern Track -1 Semitone"));
    trans_menu->Append(ID_TRANS_PAT_UP12,   wxT("Pattern Track +12 Semitones (Octave Up)"));
    trans_menu->Append(ID_TRANS_PAT_DOWN12, wxT("Pattern Track -12 Semitones (Octave Down)"));
    trans_menu->AppendSeparator();

    trans_menu->Append(ID_TRANS_SONG_UP1,    wxT("Song Track +1 Semitone"));
    trans_menu->Append(ID_TRANS_SONG_DOWN1,  wxT("Song Track -1 Semitone"));
    trans_menu->Append(ID_TRANS_SONG_UP12,   wxT("Song Track +12 Semitones (Octave Up)"));
    trans_menu->Append(ID_TRANS_SONG_DOWN12, wxT("Song Track -12 Semitones (Octave Down)"));

    menu.AppendSubMenu(trans_menu, wxT("Transpose"));

    menu.AppendSeparator();

    // Selection sub-menu
    wxMenu* sel_menu = new wxMenu;
    sel_menu->Append(ID_SEL_SUBCOLUMN, wxT("Select this Sub-column"));
    sel_menu->Append(ID_SEL_TRACK,     wxT("Select Entire Track"));
    menu.AppendSubMenu(sel_menu, wxT("Select"));

    // Join sub-menu: merge this track's subtracks into a neighbour track
    wxMenu* join_menu = new wxMenu;
    join_menu->Append(ID_JOIN_PREV, wxT("Join to Previous Track"));
    join_menu->Append(ID_JOIN_NEXT, wxT("Join to Next Track"));
    join_menu->Enable(ID_JOIN_PREV, m_cursor_track > 0);
    join_menu->Enable(ID_JOIN_NEXT, (size_t)(m_cursor_track + 1) < m_engine.track_count());
    menu.AppendSubMenu(join_menu, wxT("Join Track"));

    // Bind handlers
    menu.Bind(wxEVT_MENU, [&](wxCommandEvent& ev) {
        int id = ev.GetId();

        // Block clipboard
        if (id == ID_EDIT_CUT) {
            handle_action(Action::Cut);
        } else if (id == ID_EDIT_COPY) {
            handle_action(Action::Copy);
        } else if (id == ID_EDIT_PASTE) {
            handle_action(Action::Paste);
        } else if (id == ID_EDIT_DELETE) {
            handle_action(Action::Clear);
        } else if (id == ID_EDIT_SELECT_ALL) {
            handle_action(Action::SelectAll);
        // Selection-scope transpose
        } else if (id == ID_TRANSPOSE_UP1 || id == ID_TRANSPOSE_DOWN1 ||
            id == ID_TRANSPOSE_UP12 || id == ID_TRANSPOSE_DOWN12) {
            int semitones = 0;
            if      (id == ID_TRANSPOSE_UP1)   semitones = +1;
            else if (id == ID_TRANSPOSE_DOWN1)  semitones = -1;
            else if (id == ID_TRANSPOSE_UP12)   semitones = +12;
            else if (id == ID_TRANSPOSE_DOWN12) semitones = -12;
            do_transpose(semitones);

        // Pattern-scope transpose (whole track in current pattern)
        } else if (id == ID_TRANS_PAT_UP1 || id == ID_TRANS_PAT_DOWN1 ||
                   id == ID_TRANS_PAT_UP12 || id == ID_TRANS_PAT_DOWN12) {
            int semitones = 0;
            if      (id == ID_TRANS_PAT_UP1)   semitones = +1;
            else if (id == ID_TRANS_PAT_DOWN1)  semitones = -1;
            else if (id == ID_TRANS_PAT_UP12)   semitones = +12;
            else if (id == ID_TRANS_PAT_DOWN12) semitones = -12;
            do_transpose_pattern(semitones);

        // Song-scope transpose (track across all patterns)
        } else if (id == ID_TRANS_SONG_UP1 || id == ID_TRANS_SONG_DOWN1 ||
                   id == ID_TRANS_SONG_UP12 || id == ID_TRANS_SONG_DOWN12) {
            int semitones = 0;
            if      (id == ID_TRANS_SONG_UP1)   semitones = +1;
            else if (id == ID_TRANS_SONG_DOWN1)  semitones = -1;
            else if (id == ID_TRANS_SONG_UP12)   semitones = +12;
            else if (id == ID_TRANS_SONG_DOWN12) semitones = -12;
            do_transpose_song(semitones);

        } else if (id == ID_SEL_SUBCOLUMN) {
            // Select all rows of the current sub-column (3 fields: note, sample, vol)
            int num_cols_sc = (int)m_pattern->column_count(m_cursor_track);
            int base_f = (m_cursor_field < 3)
                         ? (m_cursor_col * 3)
                         : (num_cols_sc * 3 + (m_cursor_field - 3));
            int end_f  = (m_cursor_field < 3)
                         ? (m_cursor_col * 3 + 2)
                         : (num_cols_sc * 3 + (m_cursor_field - 3));
            m_sel_start = {m_cursor_track, 0, base_f};
            m_sel_end   = {m_cursor_track, (int)m_pattern->row_count() - 1, end_f};
            m_sel_active = true;
            Refresh();
        } else if (id == ID_JOIN_PREV || id == ID_JOIN_NEXT) {
            do_join_track(id == ID_JOIN_PREV ? -1 : +1);
        } else if (ev.GetId() == ID_SEL_TRACK) {
            // Select all rows and all fields of the current track
            int num_cols_st = (int)m_pattern->column_count(m_cursor_track);
            int last_f = num_cols_st * 3 + 3; // includes 4 fx/param fields
            m_sel_start = {m_cursor_track, 0, 0};
            m_sel_end   = {m_cursor_track, (int)m_pattern->row_count() - 1, last_f};
            m_sel_active = true;
            Refresh();
        }
    });

    PopupMenu(&menu);
}

void TrackerView::do_transpose(int semitones) {
    if (!m_pattern) return;

    int row_count = (int)m_pattern->row_count();
    int r0, r1, t0, t1;

    if (m_sel_active) {
        t0 = std::min(m_sel_start.track, m_sel_end.track);
        t1 = std::max(m_sel_start.track, m_sel_end.track);
        r0 = std::min(m_sel_start.row,   m_sel_end.row);
        r1 = std::max(m_sel_start.row,   m_sel_end.row);
    } else {
        // Operate on the entire current track
        t0 = t1 = m_cursor_track;
        r0 = 0;
        r1 = row_count - 1;
    }

    std::vector<CmdEditBlock::CellEdit> edits;

    for (int t = t0; t <= t1; ++t) {
        int num_cols = (int)m_pattern->column_count(t);
        for (int r = r0; r <= r1; ++r) {
            for (int c = 0; c < num_cols; ++c) {
                int abs_f = c * 3 + 0; // note field
                uint8_t note = m_pattern->get_field(t, r, abs_f);
                if (note == NOTE_EMPTY_VALUE || note == NOTE_OFF_VALUE) continue; // empty or note-off

                int new_note = (int)note + semitones;
                new_note = note_clamp(new_note);
                if ((uint8_t)new_note != note)
                    edits.push_back({(size_t)t, (size_t)r, (size_t)abs_f, note, (uint8_t)new_note});
            }
        }
    }

    if (!edits.empty()) {
        m_engine.undo_stack().execute(std::make_unique<CmdEditBlock>(*m_pattern, edits));
        Refresh();
    }
}

void TrackerView::do_transpose_pattern(int semitones) {
    if (!m_pattern) return;
    int track = m_cursor_track;
    int num_cols = (int)m_pattern->column_count(track);
    int row_count = (int)m_pattern->row_count();

    std::vector<CmdEditBlock::CellEdit> edits;
    for (int r = 0; r < row_count; ++r) {
        for (int c = 0; c < num_cols; ++c) {
            int abs_f = c * 3;
            uint8_t note = m_pattern->get_field(track, r, abs_f);
            if (note == NOTE_EMPTY_VALUE || note == NOTE_OFF_VALUE) continue;
            int new_note = note_clamp((int)note + semitones);
            if ((uint8_t)new_note != note)
                edits.push_back({(size_t)track, (size_t)r, (size_t)abs_f, note, (uint8_t)new_note});
        }
    }
    if (!edits.empty()) {
        m_engine.undo_stack().execute(std::make_unique<CmdEditBlock>(*m_pattern, edits));
        Refresh();
    }
}

void TrackerView::do_transpose_song(int semitones) {
    int track = m_cursor_track;
    size_t pat_count = m_engine.pattern_count();

    // Collect edits per pattern (one undo step per pattern, batched together
    // by applying them sequentially; the current pattern refreshes the view)
    bool any = false;
    for (size_t pi = 0; pi < pat_count; ++pi) {
        Pattern& pat = m_engine.pattern(pi);
        if (track >= (int)pat.track_count()) continue;
        int num_cols = (int)pat.column_count(track);
        int row_count = (int)pat.row_count();

        std::vector<CmdEditBlock::CellEdit> edits;
        for (int r = 0; r < row_count; ++r) {
            for (int c = 0; c < num_cols; ++c) {
                int abs_f = c * 3;
                uint8_t note = pat.get_field(track, r, abs_f);
                if (note == NOTE_EMPTY_VALUE || note == NOTE_OFF_VALUE) continue;
                int new_note = note_clamp((int)note + semitones);
                if ((uint8_t)new_note != note)
                    edits.push_back({(size_t)track, (size_t)r, (size_t)abs_f, note, (uint8_t)new_note});
            }
        }
        if (!edits.empty()) {
            m_engine.undo_stack().execute(std::make_unique<CmdEditBlock>(pat, edits));
            any = true;
        }
    }
    if (any) Refresh();
}

void TrackerView::do_join_track(int direction) {
    if (!m_pattern) return;
    if (direction != -1 && direction != 1) return;

    int src_i = m_cursor_track;
    int dst_i = src_i + direction;
    size_t count = m_engine.track_count();
    if (src_i < 0 || (size_t)src_i >= count) return;
    if (dst_i < 0 || (size_t)dst_i >= count) return;

    std::string error;
    if (!m_engine.join_track((size_t)src_i, (size_t)dst_i, &error)) {
        wxMessageBox(wxString::FromUTF8(error.empty() ? "Could not join tracks." : error.c_str()),
                     "Join Track", wxOK | wxICON_WARNING);
        return;
    }

    // The merged track sits at `dst`, shifted down by one when the deleted
    // source was before it (joining to the next track).
    m_cursor_track = (direction > 0) ? src_i : dst_i;
    m_cursor_col = 0;
    m_cursor_field = 0;
    m_sel_active = false;
    clamp_cursor();
    sync_record_track();
    recalculate_size();
    ensure_cursor_visible();
    Refresh();

    if (auto* main_window = dynamic_cast<WxMainWindow*>(wxGetTopLevelParent(this))) {
        main_window->update_all_uis();
    }
}

} // namespace disgrace_ns

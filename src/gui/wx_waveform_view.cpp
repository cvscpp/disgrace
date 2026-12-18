#include "wx_waveform_view.h"
#include "theme.h"
#include "../core/engine.h"

#include <wx/dcbuffer.h>
#include <wx/dcclient.h>
#include <wx/dcmemory.h>
#include <algorithm>
#include <cmath>

namespace disgrace_ns {

namespace {
// Height of the top time-scale strip (px), shared with hit-testing.
constexpr int kTimeScaleHeight = 20;

// Combine two (single-channel) anchors into the inclusive channel range.
uint8_t channel_span(uint8_t a, uint8_t b) {
    if (a == CH_BOTH || b == CH_BOTH) return CH_BOTH;
    if (a == b) return a;
    return CH_BOTH;
}
} // namespace

wxBEGIN_EVENT_TABLE(WaveformView, wxPanel)
    EVT_PAINT(WaveformView::OnPaint)
    EVT_LEFT_DOWN(WaveformView::OnMouseDown)
    EVT_MOTION(WaveformView::OnMouseDrag)
    EVT_LEFT_UP(WaveformView::OnMouseUp)
    EVT_MOUSEWHEEL(WaveformView::OnMouseWheel)
wxEND_EVENT_TABLE()

WaveformView::WaveformView(wxWindow* parent, wxWindowID id, Engine& engine)
    : wxPanel(parent, id), m_engine(engine)
{
    SetBackgroundStyle(wxBG_STYLE_PAINT);
}

void WaveformView::set_sample(std::shared_ptr<SampleData> s) {
    set_sample(s, s ? s->left.size() : 0);
}

void WaveformView::set_sample(std::shared_ptr<SampleData> s, size_t visible_length) {
    const bool changed = m_sample != s;
    m_sample = s;
    m_visible_length = m_sample
        ? std::min(visible_length, m_sample->left.size())
        : 0;
    const size_t length = sample_length();

    if (changed) {
        m_sel_start = m_sel_end = 0;
        m_sel_channels = CH_BOTH;
        m_offset = 0;
        m_zoom = 1.0;
        m_playback_pos = -1;
    } else {
        m_sel_start = std::min(m_sel_start, length);
        m_sel_end = std::min(m_sel_end, length);
        if (length == 0) {
            m_offset = 0;
        } else if (m_offset >= length) {
            m_offset = length - 1;
        }
        if (m_playback_pos >= 0 && (size_t)m_playback_pos > length)
            m_playback_pos = -1;
    }
    Refresh(false);
}

size_t WaveformView::sample_length() const {
    return m_sample ? std::min(m_visible_length, m_sample->left.size()) : 0;
}

bool WaveformView::is_stereo() const {
    return m_sample && !m_sample->right.empty() &&
           std::min(m_sample->right.size(), sample_length()) > 0;
}

uint8_t WaveformView::channel_at_y(int y) const {
    if (!is_stereo()) return CH_LEFT;
    if (m_mode == ChannelMode::Left)  return CH_LEFT;
    if (m_mode == ChannelMode::Right) return CH_RIGHT;
    // Both-mode (stacked L over R): pick by vertical half.  A press inside the
    // ruler strip above the waveform selects all channels.
    const int H  = GetClientSize().GetHeight();
    const int WH = H - kTimeScaleHeight;
    if (WH <= 0 || y < kTimeScaleHeight) return CH_BOTH;
    return (y < kTimeScaleHeight + WH / 2) ? CH_LEFT : CH_RIGHT;
}

void WaveformView::get_view_range(size_t& start, size_t& end) {
    const size_t total = sample_length();
    if (total == 0) { start = end = 0; return; }
    m_offset = std::min(m_offset, total - 1);
    start = m_offset;
    size_t visible = (size_t)std::max(1.0, std::ceil(total / m_zoom));
    if (visible < 10) visible = 10;
    end = start + visible;
    if (end > total) {
        end = total;
        start = (end > visible) ? end - visible : 0;
        m_offset = start;
    }
}

int WaveformView::sample_to_x(size_t pos, size_t view_start, size_t view_end, int width) const {
    if (view_end <= view_start || width <= 0) return -1;
    if (pos < view_start) return 0;
    if (pos > view_end) return width;
    return (int)((double)(pos - view_start) / (view_end - view_start) * width);
}

void WaveformView::zoom_in()  { m_zoom *= 1.5; Refresh(); }
void WaveformView::zoom_out() {
    m_zoom /= 1.5;
    if (m_zoom < 1.0) { m_zoom = 1.0; m_offset = 0; }
    Refresh();
}
void WaveformView::view_all() { m_zoom = 1.0; m_offset = 0; Refresh(); }
void WaveformView::view_selection() {
    if (m_sample && m_sel_start != m_sel_end) {
        size_t s = std::min(m_sel_start, m_sel_end);
        size_t e = std::max(m_sel_start, m_sel_end);
        e = std::min(e, sample_length());
        s = std::min(s, e);
        if (e > s) {
            m_offset = s;
            m_zoom = std::max(1.0, (double)sample_length() / (e - s));
            Refresh();
        }
    }
}

void WaveformView::OnPaint(wxPaintEvent&) {
    wxAutoBufferedPaintDC dc(this);
    wxSize size = GetClientSize();
    const int W = size.GetWidth(), H = size.GetHeight();
    if (W <= 0 || H <= 0) return;

    float probe = 0.f;
    const void* sample_ptr = m_sample.get();
    size_t length = m_sample ? sample_length() : 0;
    if (m_sample && !m_sample->left.empty()) {
        const auto& left = m_sample->left;
        probe = left.front() + left[left.size() / 2] + left.back();
    }
    const bool cache_hit = m_wave_cache.IsOk()
        && m_cache_w == W && m_cache_h == H
        && m_cache_mode == (int)m_mode
        && m_cache_color == m_color
        && m_cache_bg == m_engine.m_tracker_bg
        && m_cache_zoom == m_zoom
        && m_cache_offset == m_offset
        && m_cache_length == length
        && m_cache_visible == m_visible_length
        && m_cache_sel_s == m_sel_start
        && m_cache_sel_e == m_sel_end
        && m_cache_sel_ch == m_sel_channels
        && m_cache_sample == sample_ptr
        && m_cache_probe == probe;
    if (!cache_hit) {
        m_wave_cache = wxBitmap(W, H);
        wxMemoryDC mdc(m_wave_cache);
        m_painting_cache = true;
        paint_wave(mdc);
        m_painting_cache = false;
        m_cache_w = W;
        m_cache_h = H;
        m_cache_mode = (int)m_mode;
        m_cache_color = m_color;
        m_cache_bg = m_engine.m_tracker_bg;
        m_cache_zoom = m_zoom;
        m_cache_offset = m_offset;
        m_cache_length = length;
        m_cache_visible = m_visible_length;
        m_cache_sel_s = m_sel_start;
        m_cache_sel_e = m_sel_end;
        m_cache_sel_ch = m_sel_channels;
        m_cache_sample = sample_ptr;
        m_cache_probe = probe;
    }
    dc.DrawBitmap(m_wave_cache, 0, 0, false);
    if (m_playback_pos >= 0 && m_sample && length > 0) {
        size_t vstart, vend;
        get_view_range(vstart, vend);
        int px = sample_to_x((size_t)m_playback_pos, vstart, vend, W);
        if (px >= 0 && px < W) {
            dc.SetPen(wxPen(wxColour(255, 220, 0), 2));
            dc.DrawLine(px, kTimeScaleHeight, px, H);
        }
    }
}

void WaveformView::paint_wave(wxDC& dc) {
    wxSize size = GetClientSize();
    const int W = size.GetWidth(), H = size.GetHeight();
    if (W <= 0 || H <= 0) return;

    const int TSH = kTimeScaleHeight; // time-scale strip height (top)
    const int WH  = H - TSH;

    // Background
    wxColour bg = ThemeManager::toWxColour(m_engine.m_tracker_bg);
    dc.SetBrush(wxBrush(bg));
    dc.SetPen(wxPen(bg));
    dc.DrawRectangle(0, 0, W, H);

    if (!m_sample || sample_length() == 0) return;

    size_t view_start, view_end;
    get_view_range(view_start, view_end);
    if (view_end <= view_start) return;

    double sample_rate = std::max(1, m_sample->sample_rate);
    double view_dur = (double)(view_end - view_start) / sample_rate;

    double interval = 10.0;
    if      (view_dur < 0.1)  interval = 0.01;
    else if (view_dur < 0.5)  interval = 0.05;
    else if (view_dur < 2.0)  interval = 0.2;
    else if (view_dur < 10.0) interval = 1.0;
    else if (view_dur < 30.0) interval = 5.0;

    // Separator between scale and wave
    wxColour grid_col = ThemeManager::toWxColour(m_engine.m_tracker_lpb_highlight);
    dc.SetPen(wxPen(grid_col));
    dc.DrawLine(0, TSH - 1, W, TSH - 1);

    // Time ticks — drawn only in scale strip (y=0..TSH) and grid lines only in wave area (y=TSH..H)
    dc.SetTextForeground(ThemeManager::toWxColour(m_engine.m_tracker_text));
    dc.SetFont(wxFont(7, wxFONTFAMILY_DEFAULT, wxFONTSTYLE_NORMAL, wxFONTWEIGHT_NORMAL));
    double first_tick = floor((double)view_start / sample_rate / interval) * interval;
    for (double t = first_tick; t <= (double)view_end / sample_rate + interval; t += interval) {
        int x = (int)((t * sample_rate - view_start) / (view_end - view_start) * W);
        if (x < 0 || x >= W) continue;
        dc.SetPen(wxPen(grid_col));
        // grid line only in wave area — does not overlap the scale text
        dc.DrawLine(x, TSH, x, H);
        // tick mark and label in scale strip
        dc.DrawLine(x, TSH - 5, x, TSH - 1);
        dc.DrawText(wxString::Format("%.2fs", t), x + 2, 2);
    }

    // Waveform drawing helper — clips to [0, y_off, W, h]
    double spp = (double)(view_end - view_start) / W; // samples per pixel
    auto draw_channel = [&](const std::vector<float>& data, int y_off, int h, const wxString& label) {
        const size_t data_size = std::min(data.size(), sample_length());
        if (data_size == 0) return;
        int mid_y = y_off + h / 2;
        // Zero line
        dc.SetPen(wxPen(grid_col));
        dc.DrawLine(0, mid_y, W, mid_y);
        // Channel label
        dc.SetTextForeground(ThemeManager::toWxColour(m_engine.m_tracker_text));
        dc.SetFont(wxFont(9, wxFONTFAMILY_DEFAULT, wxFONTSTYLE_NORMAL, wxFONTWEIGHT_BOLD));
        dc.DrawText(label, 2, y_off + 2);

        dc.SetPen(wxPen(ThemeManager::toWxColour(m_color)));
        const int y_top = y_off, y_bot = y_off + h;
        for (int i = 0; i < W; ++i) {
            size_t s = view_start + (size_t)(i * spp);
            size_t e = view_start + (size_t)((i + 1) * spp);
            if (e > data_size) e = data_size;
            if (s >= data_size) continue;

            float min_v = 1.0f, max_v = -1.0f;
            if (e > s) {
                for (size_t j = s; j < e; ++j) {
                    if (data[j] < min_v) min_v = data[j];
                    if (data[j] > max_v) max_v = data[j];
                }
            } else {
                min_v = max_v = data[s];
            }

            const int amplitude = std::max(1, h / 2 - 2);
            int y1 = mid_y - (int)(max_v * amplitude);
            int y2 = mid_y - (int)(min_v * amplitude);
            // Clamp to wave area — never draw into the scale strip
            y1 = std::clamp(y1, y_top, y_bot - 1);
            y2 = std::clamp(y2, y_top, y_bot - 1);
            if (y1 > y2) std::swap(y1, y2);
            if (y1 == y2) dc.DrawPoint(i, y1);
            else          dc.DrawLine(i, y1, i, y2);
        }
    };

    const bool stereo = is_stereo();
    const bool both   = (m_mode == ChannelMode::Both) && stereo;
    if (both) {
        draw_channel(m_sample->left,  TSH,          WH / 2, "L");
        draw_channel(m_sample->right, TSH + WH / 2, WH / 2, "R");
        dc.SetPen(wxPen(grid_col));
        dc.DrawLine(0, TSH + WH / 2, W, TSH + WH / 2);
    } else if (m_mode == ChannelMode::Right && stereo) {
        draw_channel(m_sample->right, TSH, WH, "R");
    } else {
        draw_channel(m_sample->left,  TSH, WH, stereo ? "L" : "M");
    }

    // Selection overlay — only in wave area, and only over the selected
    // channel(s) so that single-channel selections are visually distinct.
    if (m_sel_start != m_sel_end) {
        size_t s = std::min(m_sel_start, m_sel_end);
        size_t e = std::max(m_sel_start, m_sel_end);
        if (e > view_start && s < view_end) {
            int x1 = sample_to_x(std::max(s, view_start), view_start, view_end, W);
            int x2 = sample_to_x(std::min(e, view_end),   view_start, view_end, W);
            auto draw_sel_band = [&](int y, int h) {
                dc.SetBrush(wxBrush(wxColour(255, 255, 255, 60)));
                dc.SetPen(*wxTRANSPARENT_PEN);
                dc.DrawRectangle(x1, y, x2 - x1, h);
                // Edge handles
                dc.SetPen(wxPen(wxColour(255, 255, 180), 2));
                dc.DrawLine(x1, y, x1, y + h);
                dc.DrawLine(x2, y, x2, y + h);
            };
            if (both) {
                if (m_sel_channels & CH_LEFT)  draw_sel_band(TSH, WH / 2);
                if (m_sel_channels & CH_RIGHT) draw_sel_band(TSH + WH / 2, WH - WH / 2);
            } else {
                // Single-channel (or mono) view: the whole wave area is one channel.
                draw_sel_band(TSH, WH);
            }
        }
    }

    // Playback cursor is overlaid by OnPaint so scrubbing does not
    // rebuild the min/max scan.
    if (!m_painting_cache && m_playback_pos >= 0) {
        size_t vstart, vend;
        get_view_range(vstart, vend);
        int px = sample_to_x((size_t)m_playback_pos, vstart, vend, W);
        if (px >= 0 && px < W) {
            dc.SetPen(wxPen(wxColour(255, 220, 0), 2)); // bright yellow
            dc.DrawLine(px, TSH, px, H);
        }
    }
}

void WaveformView::OnMouseDown(wxMouseEvent& event) {
    SetFocus();
    if (!m_sample || m_sample->left.empty()) return;

    int x = event.GetX();
    size_t view_start, view_end;
    get_view_range(view_start, view_end);
    if (view_end <= view_start) return;

    int W = GetClientSize().GetWidth();
    if (W <= 0) return;
    x = std::clamp(x, 0, W);
    size_t pos = view_start + (size_t)((double)x / W * (view_end - view_start));

    // Track press origin so a press/release without movement can be detected
    // as a click (seek/preview) rather than a selection drag.
    m_press_pos = pos;
    m_press_x = event.GetX();
    m_press_y = event.GetY();
    m_drag_moved = false;

    // Check if we're near an existing selection edge
    if (m_sel_start != m_sel_end) {
        int xs = sample_to_x(std::min(m_sel_start, m_sel_end), view_start, view_end, W);
        int xe = sample_to_x(std::max(m_sel_start, m_sel_end), view_start, view_end, W);
        if (std::abs(x - xs) <= EDGE_THRESH) {
            m_drag_mode = DragMode::DragStart;
            // Ensure m_sel_start is the anchor-start so we drag the correct edge
            if (m_sel_start > m_sel_end) std::swap(m_sel_start, m_sel_end);
            CaptureMouse();
            return;
        }
        if (std::abs(x - xe) <= EDGE_THRESH) {
            m_drag_mode = DragMode::DragEnd;
            if (m_sel_start > m_sel_end) std::swap(m_sel_start, m_sel_end);
            CaptureMouse();
            return;
        }
    }

    // Start a new selection
    m_sel_start = m_sel_end = pos;
    m_sel_anchor_ch = channel_at_y(event.GetY());
    m_sel_channels  = m_sel_anchor_ch;
    m_drag_mode = DragMode::NewSel;
    CaptureMouse();
    Refresh();
}

void WaveformView::OnMouseDrag(wxMouseEvent& event) {
    // Cursor hint even when not dragging
    if (!event.LeftIsDown()) {
        if (m_sample && m_sel_start != m_sel_end) {
            size_t view_start, view_end;
            get_view_range(view_start, view_end);
            int W = GetClientSize().GetWidth();
            int x = event.GetX();
            int xs = sample_to_x(std::min(m_sel_start, m_sel_end), view_start, view_end, W);
            int xe = sample_to_x(std::max(m_sel_start, m_sel_end), view_start, view_end, W);
            if (std::abs(x - xs) <= EDGE_THRESH || std::abs(x - xe) <= EDGE_THRESH)
                SetCursor(wxCursor(wxCURSOR_SIZEWE));
            else
                SetCursor(wxCursor(wxCURSOR_IBEAM));
        } else {
            SetCursor(wxCursor(wxCURSOR_IBEAM));
        }
        return;
    }

    if (m_drag_mode == DragMode::None) return;

    if (std::abs(event.GetX() - m_press_x) > CLICK_SLOP ||
        std::abs(event.GetY() - m_press_y) > CLICK_SLOP) {
        m_drag_moved = true;
    }

    size_t view_start, view_end;
    get_view_range(view_start, view_end);
    if (view_end <= view_start) return;
    int W = GetClientSize().GetWidth();
    if (W <= 0) return;
    int x = std::clamp(event.GetX(), 0, W);
    size_t pos = view_start + (size_t)((double)x / W * (view_end - view_start));

    if      (m_drag_mode == DragMode::DragStart) m_sel_start = pos;
    else if (m_drag_mode == DragMode::DragEnd)   m_sel_end   = pos;
    else /* NewSel */ {
        m_sel_end = pos;
        // Dragging vertically across the channel boundary extends the
        // selection to cover the spanned channel(s).
        m_sel_channels = channel_span(m_sel_anchor_ch, channel_at_y(event.GetY()));
    }

    Refresh();
}

void WaveformView::OnMouseUp(wxMouseEvent& event) {
    if (m_drag_mode != DragMode::None) {
        const bool moved = m_drag_moved ||
            std::abs(event.GetX() - m_press_x) > CLICK_SLOP ||
            std::abs(event.GetY() - m_press_y) > CLICK_SLOP;
        const DragMode finished = m_drag_mode;
        if (HasCapture()) ReleaseMouse();
        m_drag_mode = DragMode::None;
        if (!moved) {
            // A plain click: collapse any jitter-sized new selection back to
            // the pressed frame and notify listeners so they can preview from
            // that position.
            if (finished == DragMode::NewSel) {
                m_sel_start = m_sel_end = m_press_pos;
                m_sel_channels = m_sel_anchor_ch;
            }
            if (m_on_click_pos) m_on_click_pos(m_press_pos);
        }
        Refresh();
    }
}

void WaveformView::OnMouseWheel(wxMouseEvent& event) {
    if (event.ControlDown()) {
        if (event.GetWheelRotation() < 0) zoom_out();
        else zoom_in();
    }
}

} // namespace disgrace_ns

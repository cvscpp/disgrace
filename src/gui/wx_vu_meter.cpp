#include "wx_vu_meter.h"
#include "theme.h"
#include "../core/engine.h"

#include <wx/dcbuffer.h>
#include <algorithm>
#include <cmath>

namespace disgrace_ns {

wxBEGIN_EVENT_TABLE(VUMeter, wxPanel)
    EVT_PAINT(VUMeter::OnPaint)
wxEND_EVENT_TABLE()

VUMeter::VUMeter(wxWindow* parent, wxWindowID id, Engine& engine, bool horizontal)
    : wxPanel(parent, id), m_engine(engine), m_horizontal(horizontal)
{
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    SetDoubleBuffered(true);
}

void VUMeter::level(float l) {
    l = std::clamp(l, 0.0f, 2.0f);
    // Treat inaudible residuals as silence so the meter can reach true zero.
    if (l < 1e-5f) l = 0.0f;

    // Time-based ballistics: the same meter must decay at the same rate
    // whether its caller polls at 60 Hz (transport bar) or lower (mixer).
    const auto now = std::chrono::steady_clock::now();
    float dt = 0.016f;
    if (m_has_last_update) {
        dt = std::chrono::duration<float>(now - m_last_update).count();
        dt = std::clamp(dt, 0.0f, 0.25f);
    }
    m_has_last_update = true;
    m_last_update = now;

    constexpr float kAttackTau  = 0.015f; // fast rise (~15 ms)
    constexpr float kReleaseTau = 0.20f;  // fall to -60 dB in ~1.4 s
    const float tau = (l > m_level) ? kAttackTau : kReleaseTau;
    const float coef = 1.0f - std::exp(-dt / tau);
    m_level += (l - m_level) * coef;
    if (m_level < 1e-5f) m_level = 0.0f;

    // Peak marker: hold for a moment, then fall with the release time.
    constexpr float kPeakHoldSeconds = 0.75f;
    if (m_level >= m_peak_hold) {
        m_peak_hold = m_level;
        m_peak_hold_seconds = kPeakHoldSeconds;
    } else if (m_peak_hold_seconds > 0.0f) {
        m_peak_hold_seconds = std::max(0.0f, m_peak_hold_seconds - dt);
    } else {
        m_peak_hold += (m_level - m_peak_hold) * (1.0f - std::exp(-dt / kReleaseTau));
        if (m_peak_hold < m_level) m_peak_hold = m_level;
        if (m_peak_hold < 1e-5f) m_peak_hold = 0.0f;
    }

    if (!IsShownOnScreen()) return;

    wxSize size = GetClientSize();
    int span = m_horizontal ? size.GetWidth() : size.GetHeight();
    if (span < 1) return;
    auto pixels = [span](float v) {
        float db = 20.0f * std::log10(v + 0.00001f);
        float norm = (db - -60.0f) / 60.0f;
        norm = std::max(0.0f, std::min(1.0f, norm));
        return (int)(norm * span);
    };
    int level_px = pixels(m_level);
    int peak_px = pixels(m_peak_hold);
    if (level_px == m_last_level_px && peak_px == m_last_peak_px) return;
    m_last_level_px = level_px;
    m_last_peak_px = peak_px;

    // wxClientDC does not show on wxGTK. Refresh only when the bar moves
    // a pixel so a desk of strips does not repaint every tick.
    Refresh(false);
}

void VUMeter::OnPaint(wxPaintEvent& event) {
    wxAutoBufferedPaintDC dc(this);
    paint_meter(dc);
}

void VUMeter::paint_meter(wxDC& dc) {
    wxSize size = GetClientSize();

    dc.SetBrush(wxBrush(ThemeManager::toWxColour(m_engine.m_tracker_bg)));
    dc.SetPen(wxPen(ThemeManager::toWxColour(m_engine.m_tracker_bg)));
    dc.DrawRectangle(0, 0, size.GetWidth(), size.GetHeight());

    float db = 20.0f * std::log10(m_level + 0.00001f);
    float db_max = 0.0f;
    float db_min = -60.0f;
    float level_norm = (db - db_min) / (db_max - db_min);
    level_norm = std::max(0.0f, std::min(1.0f, level_norm));

    float peak_norm = (20.0f * std::log10(m_peak_hold + 0.00001f) - db_min) / (db_max - db_min);
    peak_norm = std::max(0.0f, std::min(1.0f, peak_norm));

    wxColour green(0, 255, 0);
    wxColour yellow(255, 255, 0);
    wxColour red(255, 0, 0);

    int w = size.GetWidth();
    int h = size.GetHeight();
    int level_pixels = (int)(level_norm * (m_horizontal ? w : h));

    if (m_horizontal) {
        int green_end = (int)(0.7f * w);
        int yellow_end = (int)(0.9f * w);

        if (level_pixels > 0) {
            int g_pix = std::min(level_pixels, green_end);
            dc.SetBrush(wxBrush(green));
            dc.SetPen(wxPen(green));
            dc.DrawRectangle(0, 0, g_pix, h);

            if (level_pixels > green_end) {
                int y_pix = std::min(level_pixels, yellow_end) - green_end;
                dc.SetBrush(wxBrush(yellow));
                dc.SetPen(wxPen(yellow));
                dc.DrawRectangle(green_end, 0, y_pix, h);
            }

            if (level_pixels > yellow_end) {
                int r_pix = level_pixels - yellow_end;
                dc.SetBrush(wxBrush(red));
                dc.SetPen(wxPen(red));
                dc.DrawRectangle(yellow_end, 0, r_pix, h);
            }
        }

        if (peak_norm > 0.0f) {
            int peak_x = (int)(peak_norm * w);
            dc.SetBrush(wxBrush(wxColour(255, 255, 255)));
            dc.SetPen(wxPen(wxColour(255, 255, 255)));
            dc.DrawLine(peak_x, 0, peak_x, h);
        }
    } else {
        int green_end = (int)(0.7f * h);
        int yellow_end = (int)(0.9f * h);

        if (level_pixels > 0) {
            int g_pix = std::min(level_pixels, green_end);
            dc.SetBrush(wxBrush(green));
            dc.SetPen(wxPen(green));
            dc.DrawRectangle(0, h - g_pix, w, g_pix);

            if (level_pixels > green_end) {
                int y_pix = std::min(level_pixels, yellow_end) - green_end;
                dc.SetBrush(wxBrush(yellow));
                dc.SetPen(wxPen(yellow));
                dc.DrawRectangle(0, h - (green_end + y_pix), w, y_pix);
            }

            if (level_pixels > yellow_end) {
                int r_pix = level_pixels - yellow_end;
                dc.SetBrush(wxBrush(red));
                dc.SetPen(wxPen(red));
                dc.DrawRectangle(0, h - (yellow_end + r_pix), w, r_pix);
            }
        }

        if (peak_norm > 0.0f) {
            int peak_y = h - (int)(peak_norm * h);
            dc.SetBrush(wxBrush(wxColour(255, 255, 255)));
            dc.SetPen(wxPen(wxColour(255, 255, 255)));
            dc.DrawLine(0, peak_y, w, peak_y);
        }
    }
}

} // namespace disgrace_ns

#include "wx_analog_vu_meter.h"
#include "theme.h"
#include "../core/engine.h"

#include <wx/dcbuffer.h>
#include <wx/dcclient.h>
#include <wx/dcmemory.h>
#include <cmath>
#include <algorithm>

namespace disgrace_ns {

wxBEGIN_EVENT_TABLE(AnalogVUMeter, wxPanel)
    EVT_PAINT(AnalogVUMeter::OnPaint)
wxEND_EVENT_TABLE()

namespace {
// Shared with draw_needle(): map a linear level to the 0..1 needle deflection
// on the -40..+3 dB scale.
float needle_norm(float level) {
    const float db = 20.0f * std::log10(level + 1e-5f);
    const float norm = (db - -40.0f) / (3.0f - -40.0f);
    return std::max(0.0f, std::min(1.0f, norm));
}
} // namespace

AnalogVUMeter::AnalogVUMeter(wxWindow* parent, wxWindowID id, Engine& engine)
    : wxPanel(parent, id), m_engine(engine)
{
    SetBackgroundStyle(wxBG_STYLE_PAINT);
}

void AnalogVUMeter::level(float l) {
    l = std::clamp(l, 0.0f, 2.0f);
    if (l < 1e-5f) l = 0.0f;
    m_level = l;

    // Time-based VU ballistics so the needle moves at the same speed
    // regardless of the polling rate.
    const auto now = std::chrono::steady_clock::now();
    float dt = 0.016f;
    if (m_has_last_update) {
        dt = std::chrono::duration<float>(now - m_last_update).count();
        dt = std::clamp(dt, 0.0f, 0.25f);
    }
    m_has_last_update = true;
    m_last_update = now;

    constexpr float kRiseTau = 0.060f;
    constexpr float kFallTau = 0.200f;
    const float tau = (m_level > m_smooth_level) ? kRiseTau : kFallTau;
    m_smooth_level += (m_level - m_smooth_level) * (1.0f - std::exp(-dt / tau));
    if (m_smooth_level < 1e-5f) m_smooth_level = 0.0f;

    if (!IsShownOnScreen()) return;
    // Bucket by needle deflection (dB scale), not linear level, so the
    // needle actually repaints while moving near the bottom of the scale.
    int bucket = (int)(needle_norm(m_smooth_level) * 1000.0f);
    if (bucket == m_last_bucket && m_face.IsOk()) return;
    m_last_bucket = bucket;
    Refresh(false);
}

void AnalogVUMeter::OnPaint(wxPaintEvent& event) {
    wxAutoBufferedPaintDC dc(this);
    wxSize size = GetClientSize();
    int w = std::max(1, size.GetWidth());
    int h = std::max(1, size.GetHeight());
    if (!m_face.IsOk() || m_face.GetWidth() != w || m_face.GetHeight() != h) {
        m_face = wxBitmap(w, h);
        wxMemoryDC mdc(m_face);
        paint_face(mdc, w, h);
    }
    dc.DrawBitmap(m_face, 0, 0, false);
    draw_needle(dc, w, h);
}

void AnalogVUMeter::draw_needle(wxDC& dc, int w, int h) {
    float norm = needle_norm(m_smooth_level);
    int centerX = w / 2;
    int centerY = h * 1.3;
    int radius = centerY - 5;
    const float pi = 3.1415926535f;
    float angle = 135.0f - (norm * 90.0f);
    float rad = angle * pi / 180.0f;
    int needleX = centerX + (int)((radius - 2) * cos(rad));
    int needleY = centerY - (int)((radius - 2) * sin(rad));
    dc.SetPen(wxPen(wxColour(230, 40, 0), 2));
    dc.DrawLine(centerX, centerY, needleX, needleY);
    dc.SetBrush(*wxBLACK_BRUSH);
    dc.SetPen(*wxBLACK_PEN);
    dc.DrawCircle(centerX, centerY, 5);
}

void AnalogVUMeter::paint_face(wxDC& dc, int w, int h) {
    // Background: White
    dc.SetBrush(*wxWHITE_BRUSH);
    dc.SetPen(*wxTRANSPARENT_PEN);
    dc.DrawRectangle(0, 0, w, h);

    // Meter arc and scale - adjusted for very compact height
    int centerX = w / 2;
    int centerY = h * 1.3;
    int radius = centerY - 5;

    dc.SetPen(wxPen(*wxBLACK, 2));
    dc.DrawEllipticArc(centerX - radius, centerY - radius, radius * 2, radius * 2, 45, 135);

    const float pi = 3.1415926535f;
    const float db_max = 3.0f;
    const float db_min = -40.0f;

    // Tick marks and Labels
    float mark_dbs[] = { -40, -20, -10, -5, 0, 3 };
    for (float mdb : mark_dbs) {
        float m_norm = (mdb - db_min) / (db_max - db_min);
        float angle = 135.0f - (m_norm * 90.0f);
        float rad = angle * pi / 180.0f;
        
        int x1 = centerX + (int)(radius * cos(rad));
        int y1 = centerY - (int)(radius * sin(rad));
        int x2 = centerX + (int)((radius - 10) * cos(rad));
        int y2 = centerY - (int)((radius - 10) * sin(rad));
        
        if (mdb >= 0) dc.SetPen(wxPen(*wxRED, 2)); 
        else dc.SetPen(wxPen(*wxBLACK, 1));
        
        dc.DrawLine(x1, y1, x2, y2);
        
        // Labels for major marks (avoiding too much overlap)
        if (mdb == -40 || mdb == -10 || mdb == 0) {
            wxString lbl;
            if (mdb > 0) lbl.Printf("+%d", (int)mdb);
            else lbl.Printf("%d", (int)mdb);
            
            // Move labels further inside the arc
            int tx = centerX + (int)((radius - 22) * cos(rad));
            int ty = centerY - (int)((radius - 22) * sin(rad));
            
            dc.SetFont(wxFont(8, wxFONTFAMILY_DEFAULT, wxFONTSTYLE_NORMAL, wxFONTWEIGHT_BOLD));
            wxSize tsize = dc.GetTextExtent(lbl);
            dc.DrawText(lbl, tx - tsize.x/2, ty - tsize.y/2);
        }
    }

    // Minor ticks between major ones for more "analog" feel
    dc.SetPen(wxPen(*wxBLACK, 1));
    for (float db_tick = -40; db_tick <= 3; db_tick += 2.0f) {
        bool is_major = false;
        for (float mdb : mark_dbs) if (mdb == db_tick) is_major = true;
        if (is_major) continue;

        float t_norm = (db_tick - db_min) / (db_max - db_min);
        float angle = 135.0f - (t_norm * 90.0f);
        float rad = angle * pi / 180.0f;
        int x1 = centerX + (int)(radius * cos(rad));
        int y1 = centerY - (int)(radius * sin(rad));
        int x2 = centerX + (int)((radius - 6) * cos(rad));
        int y2 = centerY - (int)((radius - 6) * sin(rad));
        if (db_tick >= 0) dc.SetPen(wxPen(*wxRED, 1));
        else dc.SetPen(wxPen(*wxBLACK, 1));
        dc.DrawLine(x1, y1, x2, y2);
    }

    // "VU" text - repositioned
    dc.SetFont(wxFont(9, wxFONTFAMILY_DEFAULT, wxFONTSTYLE_NORMAL, wxFONTWEIGHT_BOLD));
    wxSize vu_size = dc.GetTextExtent("VU");
    dc.DrawText("VU", centerX - vu_size.x/2, 5);
}

} // namespace disgrace_ns

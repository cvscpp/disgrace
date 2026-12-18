#pragma once

#include <wx/wxprec.h>
#include <wx/panel.h>
#include <chrono>

namespace disgrace_ns {

class Engine;

class VUMeter : public wxPanel {
public:
    VUMeter(wxWindow* parent, wxWindowID id, Engine& engine, bool horizontal = false);

    void level(float l);
    float level() const { return m_level; }

    void OnPaint(wxPaintEvent& event);

private:
    void paint_meter(wxDC& dc);
    Engine& m_engine;
    float m_level = 0.0f;
    float m_peak_hold = 0.0f;
    // Remaining seconds the peak marker stays frozen before falling.
    float m_peak_hold_seconds = 0.0f;
    // Timestamp of the previous level() call for time-based ballistics.
    std::chrono::steady_clock::time_point m_last_update;
    bool m_has_last_update = false;
    bool m_horizontal = false;
    int m_last_level_px = -1;
    int m_last_peak_px = -1;

    DECLARE_EVENT_TABLE()
};

} // namespace disgrace_ns

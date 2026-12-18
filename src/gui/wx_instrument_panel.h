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

#pragma once

#include <wx/wxprec.h>
#include <wx/panel.h>
#include <wx/button.h>
#include <wx/choice.h>
#include <wx/slider.h>
#include <wx/checkbox.h>
#include <wx/listbox.h>
#include <wx/splitter.h>
#include <wx/stattext.h>
#include <wx/msgdlg.h>
#include <wx/filedlg.h>
#include <wx/spinctrl.h>
#include <wx/textctrl.h>
#include <wx/scrolwin.h>
#include <functional>
#include <wx/splitter.h>
#include <wx/timer.h>
#include <map>
#include <set>
#include <vector>

namespace disgrace_ns {

class Engine;

// Simple piano keyboard widget for mouse-triggered note preview
class PianoWidget : public wxPanel {
public:
    using NoteCallback = std::function<void(int note)>;

    PianoWidget(wxWindow* parent, wxWindowID id, NoteCallback on_note_on, NoteCallback on_note_off);

    void OnPaint(wxPaintEvent& event);
    void OnMouseDown(wxMouseEvent& event);
    void OnMouseUp(wxMouseEvent& event);
    void OnMotion(wxMouseEvent& event);

    void show_note_on(int note);
    void show_note_off(int note);

private:
    NoteCallback m_note_on_cb;
    NoteCallback m_note_off_cb;
    int m_note_from_x(int x) const;
    int m_x_from_note(int note) const;
    int m_base_note = 21;   // A0 = MIDI 21 (full piano starts here)
    int m_num_white_keys = 52; // A0 to C8 = 52 white keys
    int m_active_note = -1;
    std::vector<bool> m_notes_on;

    DECLARE_EVENT_TABLE()
};

class InstrumentPanel : public wxPanel {
public:
    InstrumentPanel(wxWindow* parent, Engine& engine);

    void update_instrument_list();
    void update_editor();
    void update_rec_inputs();
    void update_midi_input_choice();

    void cut();
    void copy();
    void paste();

    void preview_note_on(int note);
    void preview_note_off();

    struct PluginInfo {
        std::string name;
        std::string path;
        int index;
        bool is_lv2;
    };

private:
    Engine& m_engine;
    int m_tab_index = -1;
    int m_selected_instrument = -1;
    int m_selected_sample = -1;
    std::map<int, PluginInfo> m_plugin_map;

    void on_inst_select_idx(int idx);

    wxSplitterWindow* m_main_splitter;
    wxSplitterWindow* m_left_splitter;

    wxPanel* m_left_panel;
    wxPanel* m_right_panel;
    wxPanel* m_inst_list_pane;
    wxPanel* m_file_browser_pane;

    wxButton* m_new_btn;
    wxButton* m_load_btn;
    wxButton* m_save_btn;
    wxButton* m_delete_btn;
    wxFileCtrl* m_file_browser;

    wxScrolledWindow* m_inst_scroll;

    wxPanel* m_sampler_editor;
    wxPanel* m_sample_list_grp;
    wxScrolledWindow* m_sample_scroll;
    wxButton* m_add_sample_btn;
    wxButton* m_sample_play_btn;
    wxButton* m_sample_stop_btn;
    wxButton* m_rec_btn;
    wxChoice* m_rec_mode_ch;
    wxCheckBox* m_mono_btn;
    wxCheckBox* m_preview_fx_check = nullptr;
    wxCheckBox* m_preview_loop_check = nullptr;
    wxChoice* m_rec_input_ch;
    class VUMeter* m_input_vu_l = nullptr;
    class VUMeter* m_input_vu_r = nullptr;
    wxTimer* m_vu_timer = nullptr;
    wxStaticText* m_rec_status_lbl = nullptr;
    class WaveformView* m_waveform_view;
    wxStaticText* m_sample_name_label = nullptr;

    wxPanel* m_sfont_editor;
    wxButton* m_sfont_load_btn;
    wxListBox* m_sfont_browser;
    wxSlider* m_sfont_vol_slider;

    wxPanel*   m_sfz_editor     = nullptr;
    wxButton*  m_sfz_load_btn   = nullptr;
    wxListBox* m_sfz_browser    = nullptr;  // group list
    wxSlider*  m_sfz_vol_slider = nullptr;
    wxStaticText* m_sfz_path_label = nullptr;

    wxPanel*   m_xrni_editor     = nullptr;
    wxButton*  m_xrni_load_btn   = nullptr;
    wxListBox* m_xrni_browser    = nullptr;  // sample list
    wxSlider*  m_xrni_vol_slider = nullptr;
    wxStaticText* m_xrni_path_label = nullptr;

    wxPanel* m_plugin_editor;
    wxButton* m_plugin_scan_btn;
    wxListBox* m_plugin_browser;
    wxScrolledWindow* m_plugin_scroll;

    // ZynAddSubFX Editor members
    wxPanel* m_zyn_editor;
    wxChoice* m_zyn_bank_ch;
    wxListBox* m_zyn_preset_browser;
    wxButton* m_zyn_prev_btn;
    wxButton* m_zyn_next_btn;
    struct DssiProgramInfo {
        unsigned long bank = 0;
        unsigned long program = 0;
        std::string name;
    };
    std::vector<DssiProgramInfo> m_dssi_programs;
    bool m_dssi_program_mode = false;

    wxPanel* m_midi_editor;
    wxSpinCtrl* m_midi_channel;
    wxSpinCtrl* m_midi_program;
    wxChoice* m_midi_input_choice;

    wxPanel* m_voice_editor;
    wxChoice* m_voice_tts_mode_ch;
    wxPanel*    m_voice_piper_row;      // shown only in Piper mode
    wxTextCtrl* m_voice_piper_model_tc; // displays/edits the .onnx path
    wxChoice*   m_voice_language_ch;
    wxChoice*   m_voice_gender_ch;
    wxChoice*   m_voice_variant_ch;
    wxSlider* m_voice_speed_slider;
    wxSlider* m_voice_accent_slider;
    wxSpinCtrl* m_voice_phrase_idx;
    wxListBox* m_voice_phrase_list;
    wxTextCtrl* m_voice_phrase_text;
    wxButton* m_voice_process_btn;

    wxButton* m_zoom_in_btn;
    wxButton* m_zoom_out_btn;
    wxButton* m_view_all_btn;
    wxButton* m_view_sel_btn;
    wxChoice* m_view_mode_ch;
    wxChoice* m_sample_fmt_ch;

    wxButton* m_cut_btn;
    wxButton* m_copy_btn;
    wxButton* m_paste_btn;
    wxButton* m_silence_btn;
    wxButton* m_ins_sil_btn;
    wxButton* m_fade_in_lin_btn;
    wxButton* m_fade_in_log_btn;
    wxButton* m_fade_out_lin_btn;
    wxButton* m_fade_out_log_btn;
    wxButton* m_norm_btn;
    wxButton* m_vol_btn;
    wxButton* m_undo_btn;
    wxButton* m_redo_btn;
    wxSpinCtrlDouble* m_vol_input;

    wxButton* m_detach_btn;
    class DetachedFrame* m_detached_window = nullptr;

    void on_new(wxCommandEvent& event);
    void on_load(wxCommandEvent& event);
    void on_save(wxCommandEvent& event);
    void on_delete(wxCommandEvent& event);
    void on_inst_select(wxCommandEvent& event);
    void on_inst_name(wxCommandEvent& event);
    void on_inst_type(wxCommandEvent& event);
    void on_detach(wxCommandEvent& event);

    void on_add_sample(wxCommandEvent& event);
    void on_load_sample(wxCommandEvent& event);
    void on_remove_sample(wxCommandEvent& event);
    void on_move_sample_up(wxCommandEvent& event);
    void on_move_sample_down(wxCommandEvent& event);
    void on_save_sample(wxCommandEvent& event);
    void on_sample_play(wxCommandEvent& event);
    void on_sample_stop(wxCommandEvent& event);
    // Start a sampler preview at start_frame (sample frames). A non-zero
    // end_frame > start_frame limits playback to [start_frame, end_frame);
    // otherwise playback runs to the end of the sample.
    void preview_sampler_from(size_t start_frame, size_t end_frame, bool loop);
    void on_record_sample(wxCommandEvent& event);
    void on_mono_toggle(wxCommandEvent& event);

    void on_zoom_in(wxCommandEvent& event);
    void on_zoom_out(wxCommandEvent& event);
    void on_view_all(wxCommandEvent& event);
    void on_view_sel(wxCommandEvent& event);
    void on_view_mode(wxCommandEvent& event);
    void on_sample_fmt(wxCommandEvent& event);

    void on_silence(wxCommandEvent& event);
    void on_insert_silence(wxCommandEvent& event);
    void on_fade_in_lin(wxCommandEvent& event);
    void on_fade_in_log(wxCommandEvent& event);
    void on_fade_out_lin(wxCommandEvent& event);
    void on_fade_out_log(wxCommandEvent& event);
    void on_normalize(wxCommandEvent& event);
    void on_adjust_vol(wxCommandEvent& event);
    void on_undo(wxCommandEvent& event);
    void on_redo(wxCommandEvent& event);

    void on_plugin_scan(wxCommandEvent& event);
    void on_piper_browse(wxCommandEvent& event);
    void on_plugin_select(wxCommandEvent& event);
    void on_plugin_param(wxScrollEvent& event);

    void on_zyn_bank(wxCommandEvent& event);
    void on_zyn_preset(wxCommandEvent& event);
    void on_zyn_prev(wxCommandEvent& event);
    void on_zyn_next(wxCommandEvent& event);

    // Keyboard note preview
    void OnKeyDown(wxKeyEvent& event);
    void OnKeyUp(wxKeyEvent& event);
    void OnCharHook(wxKeyEvent& event);
    std::set<int> m_keys_pressed;
    bool m_preview_active = false;
    int m_preview_track = -1;
    int m_preview_note = -1;

    // Piano keyboard
    class PianoWidget* m_piano = nullptr;
    void on_piano_note_on(int note);
    void on_piano_note_off(int note);

public:
    void set_tab_index(int idx) { m_tab_index = idx; }
};

} // namespace disgrace_ns

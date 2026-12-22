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

#include "wx_tracker_panel.h"
#include "wx_tracker_view.h"
#include "wx_detached_frame.h"

#include <wx/artprov.h>
#include "../core/engine.h"
#include "../instrument/voice_instrument.h"

#include <wx/sizer.h>
#include <wx/textctrl.h>
#include <wx/dialog.h>
#include <wx/textdlg.h>
#include <wx/msgdlg.h>

namespace disgrace_ns {

wxBEGIN_EVENT_TABLE(TrackerPanel, wxPanel)
    EVT_BUTTON(ID_ADD_PATTERN, TrackerPanel::on_add_pattern)
    EVT_BUTTON(ID_REMOVE_PATTERN, TrackerPanel::on_remove_pattern)
    EVT_BUTTON(ID_COPY_PATTERN, TrackerPanel::on_copy_pattern)
    EVT_BUTTON(ID_INC_PATTERN, TrackerPanel::on_inc_pattern)
    EVT_BUTTON(ID_DEC_PATTERN, TrackerPanel::on_dec_pattern)
    EVT_TOGGLEBUTTON(ID_FOLLOW_PLAYBACK, TrackerPanel::on_follow_playback)
    EVT_BUTTON(ID_DETACH, TrackerPanel::on_detach)
wxEND_EVENT_TABLE()

TrackerPanel::TrackerPanel(wxWindow* parent, Engine& engine)
    : wxPanel(parent, wxID_ANY), m_engine(engine)
{
    wxBoxSizer* main_sizer = new wxBoxSizer(wxVERTICAL);

    const int BTN_H = 26;
    const int PAD   = 2;   // wxALL border per button
    const int M     = PAD * 2;  // total horizontal margin per button slot

    // ── Content row: [left column] [tracker view] ──────────────────────────
    wxBoxSizer* content_sizer = new wxBoxSizer(wxHORIZONTAL);

    // ── Left column: 3 button rows + pattern list ──────────────────────────
    wxBoxSizer* left_col = new wxBoxSizer(wxVERTICAL);

    // Pre-compute button widths so each row exactly matches pattern_list_width.
    //   Each slot = total / n_buttons; button pixel width = slot - M.
    const int PLW   = 120;      // pattern list width (matches wxSize below)
    const int B2W   = PLW / 3 - M;   // row-2: 3 equal buttons  → 36px
    const int B3W   = PLW / 2 - M;   // row-3: 2 equal buttons  → 56px
    const int B1FW  = PLW - (BTN_H + M) - M;  // row-1: follow fills rest → 86px

    // Row 1: Detach  |  Follow
    wxBoxSizer* row1 = new wxBoxSizer(wxHORIZONTAL);
    m_detach_btn = new wxButton(this, ID_DETACH, "", wxDefaultPosition, wxSize(BTN_H, BTN_H));
    m_detach_btn->SetMinSize(wxSize(BTN_H, BTN_H));
    m_detach_btn->SetBitmap(wxArtProvider::GetBitmap(wxART_FULL_SCREEN, wxART_BUTTON, wxSize(14, 14)));
    m_detach_btn->SetToolTip("Detach / re-attach tracker view");
    row1->Add(m_detach_btn, 0, wxALL, PAD);
    m_follow_btn = new wxToggleButton(this, ID_FOLLOW_PLAYBACK, wxString::FromUTF8("↻"), wxDefaultPosition, wxSize(B1FW, BTN_H));
    m_follow_btn->SetMinSize(wxSize(B1FW, BTN_H));
    m_follow_btn->SetValue(true);
    m_follow_playback = true;
    m_follow_btn->SetToolTip("Follow playback position");
    row1->Add(m_follow_btn, 0, wxALL, PAD);
    left_col->Add(row1, 0, wxEXPAND);

    // Row 2: Add  |  Remove  |  Copy
    wxBoxSizer* row2 = new wxBoxSizer(wxHORIZONTAL);
    m_add_pattern_btn = new wxButton(this, ID_ADD_PATTERN, "", wxDefaultPosition, wxSize(B2W, BTN_H));
    m_add_pattern_btn->SetMinSize(wxSize(B2W, BTN_H));
    m_add_pattern_btn->SetBitmap(wxArtProvider::GetBitmap(wxART_PLUS, wxART_BUTTON, wxSize(14, 14)));
    m_add_pattern_btn->SetToolTip("Add pattern to order");
    row2->Add(m_add_pattern_btn, 0, wxALL, PAD);
    m_remove_pattern_btn = new wxButton(this, ID_REMOVE_PATTERN, "", wxDefaultPosition, wxSize(B2W, BTN_H));
    m_remove_pattern_btn->SetMinSize(wxSize(B2W, BTN_H));
    m_remove_pattern_btn->SetBitmap(wxArtProvider::GetBitmap(wxART_MINUS, wxART_BUTTON, wxSize(14, 14)));
    m_remove_pattern_btn->SetToolTip("Remove pattern from order");
    row2->Add(m_remove_pattern_btn, 0, wxALL, PAD);
    m_copy_pattern_btn = new wxButton(this, ID_COPY_PATTERN, "", wxDefaultPosition, wxSize(B2W, BTN_H));
    m_copy_pattern_btn->SetMinSize(wxSize(B2W, BTN_H));
    m_copy_pattern_btn->SetBitmap(wxArtProvider::GetBitmap(wxART_COPY, wxART_BUTTON, wxSize(14, 14)));
    m_copy_pattern_btn->SetToolTip("Duplicate pattern in order");
    row2->Add(m_copy_pattern_btn, 0, wxALL, PAD);
    left_col->Add(row2, 0, wxEXPAND);

    // Row 3: Prev position  |  Next position
    wxBoxSizer* row3 = new wxBoxSizer(wxHORIZONTAL);
    m_dec_pattern_btn = new wxButton(this, ID_DEC_PATTERN, "", wxDefaultPosition, wxSize(B3W, BTN_H));
    m_dec_pattern_btn->SetMinSize(wxSize(B3W, BTN_H));
    m_dec_pattern_btn->SetBitmap(wxArtProvider::GetBitmap(wxART_GO_BACK, wxART_BUTTON, wxSize(14, 14)));
    m_dec_pattern_btn->SetToolTip("Decrement pattern index at current order position");
    row3->Add(m_dec_pattern_btn, 0, wxALL, PAD);
    m_inc_pattern_btn = new wxButton(this, ID_INC_PATTERN, "", wxDefaultPosition, wxSize(B3W, BTN_H));
    m_inc_pattern_btn->SetMinSize(wxSize(B3W, BTN_H));
    m_inc_pattern_btn->SetBitmap(wxArtProvider::GetBitmap(wxART_GO_FORWARD, wxART_BUTTON, wxSize(14, 14)));
    m_inc_pattern_btn->SetToolTip("Increment pattern index at current order position");
    row3->Add(m_inc_pattern_btn, 0, wxALL, PAD);
    left_col->Add(row3, 0, wxEXPAND);

    // Pattern list scroll (expands vertically to fill remaining space).
    // Wide enough for [POS button][pattern idx][length field] plus the
    // vertical scrollbar, so the length field is never clipped.
    int pattern_list_width = 148;
    m_pattern_scroll = new wxScrolledWindow(this, wxID_ANY, wxDefaultPosition,
                                            wxSize(pattern_list_width, -1), wxVSCROLL);
    m_pattern_scroll->SetScrollRate(0, 25);
    m_pattern_list_container = new wxPanel(m_pattern_scroll, wxID_ANY);
    left_col->Add(m_pattern_scroll, 1, wxEXPAND | wxALL, 2);

    content_sizer->Add(left_col, 0, wxEXPAND | wxALL, 0);

    // Tracker view (fills remaining horizontal space)
    m_tracker = new TrackerView(this, wxID_ANY, m_engine.pattern(), m_engine);
    content_sizer->Add(m_tracker, 1, wxEXPAND | wxALL, 2);

    main_sizer->Add(content_sizer, 1, wxEXPAND | wxALL, 0);

    // Voice text editor (shown only for Voice instrument tracks)
    wxBoxSizer* voice_sizer = new wxBoxSizer(wxHORIZONTAL);
    voice_sizer->Add(new wxStaticText(this, wxID_ANY, "Text:"), 0, wxALIGN_CENTER_VERTICAL | wxALL, 5);
    m_voice_text_field = new wxTextCtrl(this, wxID_ANY, "", wxDefaultPosition, wxSize(-1, 24));
    m_voice_text_field->Bind(wxEVT_TEXT, [this](wxCommandEvent& ev) {
        if (!m_voice_text_field || !m_tracker) return;
        // Ignore echo events from update_voice_text_field(); only user edits
        // should write text back into a phrase.
        if (m_voice_text_syncing) return;
        int t = m_tracker->get_cursor_track();
        if (t < 0 || (size_t)t >= m_engine.track_count()) return;
        auto* inst = m_engine.track((size_t)t).instrument();
        if (!inst || inst->type() != InstrumentType::Voice) return;
        VoiceInstrument* voice = static_cast<VoiceInstrument*>(inst);

        std::string text = m_voice_text_field->GetValue().ToStdString();
        // m_last_voice_idx == VOICE_NO_PHRASE means the current note has no
        // phrase index yet. Typing text assigns it the lowest free phrase so
        // the text becomes reachable; blank text keeps the note index-less.
        uint8_t idx = m_last_voice_idx;
        if (idx == VOICE_NO_PHRASE) {
            idx = m_tracker->ensure_voice_phrase_index(
                t, m_tracker->get_cursor_row(), m_tracker->get_cursor_col(), text);
            if (idx == VOICE_NO_PHRASE) return;
            m_last_voice_idx = idx;
            m_tracker->Refresh(false);
        }
        voice->set_text(text, idx);
        // Remember what the field now shows so the periodic cursor sync does
        // not treat it as stale and rewrite the control mid-edit.
        m_last_voice_text = wxString::FromUTF8(text);
    });
    m_voice_text_field->Hide();
    voice_sizer->Add(m_voice_text_field, 1, wxEXPAND | wxALL, 2);
    
    // Copy/Paste/Search buttons
    m_voice_copy_btn = new wxButton(this, wxID_ANY, "Copy", wxDefaultPosition, wxSize(50, 24));
    m_voice_copy_btn->SetBitmap(wxArtProvider::GetBitmap(wxART_COPY, wxART_BUTTON, wxSize(14, 14)));
    m_voice_copy_btn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        if (m_last_voice_idx != 255) {
            size_t current_track = m_engine.m_record_track;
            if (current_track < m_engine.track_count()) {
                auto* inst = m_engine.track(current_track).instrument();
                if (inst && inst->type() == InstrumentType::Voice) {
                    VoiceInstrument* voice = static_cast<VoiceInstrument*>(inst);
                    m_voice_clipboard = voice->get_text(m_last_voice_idx);
                }
            }
        }
    });
    m_voice_copy_btn->Hide();
    voice_sizer->Add(m_voice_copy_btn, 0, wxALL, 2);
    
    m_voice_paste_btn = new wxButton(this, wxID_ANY, "Paste", wxDefaultPosition, wxSize(55, 24));
    m_voice_paste_btn->SetBitmap(wxArtProvider::GetBitmap(wxART_PASTE, wxART_BUTTON, wxSize(14, 14)));
    m_voice_paste_btn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        if (m_voice_clipboard.empty() || !m_tracker) return;
        int t = m_tracker->get_cursor_track();
        if (t < 0 || (size_t)t >= m_engine.track_count()) return;
        auto* inst = m_engine.track((size_t)t).instrument();
        if (!inst || inst->type() != InstrumentType::Voice) return;
        auto* voice = static_cast<VoiceInstrument*>(inst);
        uint8_t idx = m_last_voice_idx;
        if (idx == VOICE_NO_PHRASE) {
            idx = m_tracker->ensure_voice_phrase_index(
                t, m_tracker->get_cursor_row(), m_tracker->get_cursor_col(),
                m_voice_clipboard);
            if (idx == VOICE_NO_PHRASE) return;
            m_last_voice_idx = idx;
            m_tracker->Refresh(false);
        }
        voice->set_text(m_voice_clipboard, idx);
        m_voice_text_syncing = true;
        m_voice_text_field->ChangeValue(wxString::FromUTF8(m_voice_clipboard));
        m_voice_text_syncing = false;
        m_last_voice_text = wxString::FromUTF8(m_voice_clipboard);
    });
    m_voice_paste_btn->Hide();
    voice_sizer->Add(m_voice_paste_btn, 0, wxALL, 2);
    
    m_voice_search_btn = new wxButton(this, wxID_ANY, "Find", wxDefaultPosition, wxSize(45, 24));
    m_voice_search_btn->SetBitmap(wxArtProvider::GetBitmap(wxART_FIND, wxART_BUTTON, wxSize(14, 14)));
    m_voice_search_btn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        wxString search = wxGetTextFromUser("Search for text:", "Find in Voice Instrument");
        if (!search.IsEmpty()) {
            m_voice_search_term = search.ToStdString();
            size_t current_track = m_engine.m_record_track;
            if (current_track < m_engine.track_count()) {
                auto* inst = m_engine.track(current_track).instrument();
                if (inst && inst->type() == InstrumentType::Voice) {
                    VoiceInstrument* voice = static_cast<VoiceInstrument*>(inst);
                    // Find next occurrence in phrases (00..FE; FF is reserved
                    // for "no index").
                    uint8_t start_idx = (m_last_voice_idx == VOICE_NO_PHRASE)
                                            ? 0
                                            : (uint8_t)((m_last_voice_idx + 1) % VOICE_NO_PHRASE);
                    for (int i = 0; i < (int)VOICE_NO_PHRASE; ++i) {
                        uint8_t idx = (uint8_t)((start_idx + i) % VOICE_NO_PHRASE);
                        std::string text = voice->get_text(idx);
                        if (text.find(m_voice_search_term) != std::string::npos) {
                            m_last_voice_idx = idx;
                            m_voice_text_syncing = true;
                            m_voice_text_field->ChangeValue(wxString::FromUTF8(text));
                            m_voice_text_syncing = false;
                            m_last_voice_text = wxString::FromUTF8(text);
                            wxMessageBox(wxString::Format("Found '%s' at phrase index %d", search, idx), "Found");
                            return;
                        }
                    }
                    wxMessageBox("Text not found", "Not Found");
                }
            }
        }
    });
    m_voice_search_btn->Hide();
    voice_sizer->Add(m_voice_search_btn, 0, wxALL, 2);
    
    main_sizer->Add(voice_sizer, 0, wxEXPAND | wxALL, 0);

    SetSizer(main_sizer);

    update_pattern_list();
}

void TrackerPanel::on_add_pattern(wxCommandEvent& event) {
    size_t new_pos = m_engine.add_pattern_to_order();
    m_selected_order_idx = (int)new_pos;
    m_engine.m_edit_order_pos.store(new_pos);
    m_engine.set_active_pattern(m_engine.order_list()[new_pos]);
    update_pattern_list();
}

void TrackerPanel::on_remove_pattern(wxCommandEvent& event) {
    const auto& order = m_engine.order_list();
    if (m_selected_order_idx >= 0 && (size_t)m_selected_order_idx < order.size()) {
        m_engine.remove_pattern_from_order((size_t)m_selected_order_idx);
        if (m_selected_order_idx >= (int)m_engine.order_list().size()) {
            m_selected_order_idx = (int)m_engine.order_list().size() - 1;
        }
        if (m_selected_order_idx < 0) m_selected_order_idx = 0;
        
        if (!m_engine.order_list().empty()) {
            m_engine.m_edit_order_pos.store((size_t)m_selected_order_idx);
            m_engine.set_active_pattern(m_engine.order_list()[m_selected_order_idx]);
        }
        update_pattern_list();
    }
}

void TrackerPanel::on_copy_pattern(wxCommandEvent& event) {
    const auto& order = m_engine.order_list();
    if (m_selected_order_idx >= 0 && (size_t)m_selected_order_idx < order.size()) {
        size_t new_pos = m_engine.copy_pattern_in_order((size_t)m_selected_order_idx);
        m_selected_order_idx = (int)new_pos;
        m_engine.m_edit_order_pos.store(new_pos);
        m_engine.set_active_pattern(m_engine.order_list()[new_pos]);
        update_pattern_list();
    }
}

void TrackerPanel::on_inc_pattern(wxCommandEvent& event) {
    size_t pos = m_selected_order_idx;
    auto order = m_engine.order_list();
    if (pos < order.size()) {
        if (order[pos] < m_engine.pattern_count() - 1) {
            order[pos]++;
            m_engine.set_order(order);
            m_engine.set_active_pattern(order[pos]);
            m_tracker->set_pattern(m_engine.pattern());
            update_pattern_list();
        }
    }
}

void TrackerPanel::on_dec_pattern(wxCommandEvent& event) {
    size_t pos = m_selected_order_idx;
    auto order = m_engine.order_list();
    if (pos < order.size()) {
        if (order[pos] > 0) {
            order[pos]--;
            m_engine.set_order(order);
            m_engine.set_active_pattern(order[pos]);
            m_tracker->set_pattern(m_engine.pattern());
            update_pattern_list();
        }
    }
}

void TrackerPanel::on_follow_playback(wxCommandEvent& event) {
    m_follow_playback = m_follow_btn->GetValue();
}

void TrackerPanel::on_detach(wxCommandEvent& event) {
    if (m_detached_frame) {
        return;
    }
    Hide();
    m_detached_frame = new DetachedFrame(this, "Tracker", GetParent(), m_tab_index);
    m_detached_frame->set_on_detach_callback([this]() { m_detached_frame = nullptr; });
}

void TrackerPanel::goto_order_pos(size_t pos) {
    if (m_engine.order_size() == 0) return;
    if (pos >= m_engine.order_size()) pos = m_engine.order_size() - 1;
    m_engine.m_edit_order_pos.store(pos);
    size_t entry = m_engine.order_entry(pos);
    if (m_engine.is_playing()) {
        // Navigating while playing seeks playback, like clicking the order
        // row does. Changing only the active pattern left the pattern that
        // was sounding swapped under the still-running order position.
        m_engine.set_play_position(pos, 0);
    } else if (entry != Engine::order_npos) {
        m_engine.set_active_pattern(entry);
    }
    m_selected_order_idx = (int)pos;
    update_pattern_list();
}

void TrackerPanel::update_pattern_list() {
    Freeze();
    m_tracker->set_pattern(m_engine.pattern());
    const size_t order_n = m_engine.order_size();
    m_last_order_size = order_n;
    m_last_pattern_count = m_engine.pattern_count();

    m_pattern_list_container->DestroyChildren();
    m_pattern_list_container->SetBackgroundColour(ThemeManager::toWxColour(m_engine.m_tracker_bg));
    
    m_order_buttons.clear();
    m_pattern_length_inputs.clear();

    // Sizer-based rows (no absolute positions): rows can never overlap or
    // run under the scrollbar, at any font/DPI setting.
    wxBoxSizer* list_sizer = new wxBoxSizer(wxVERTICAL);
    const int row_h = 25;

    for (size_t i = 0; i < order_n; ++i) {
        size_t pat_idx = m_engine.order_entry(i);
        if (pat_idx == Engine::order_npos || pat_idx >= m_engine.pattern_count()) continue;

        wxBoxSizer* row = new wxBoxSizer(wxHORIZONTAL);

        wxString pos_str;
        pos_str.Printf("%02zu:", i);
        wxButton* b = new wxButton(m_pattern_list_container, wxID_ANY, pos_str,
                                   wxDefaultPosition, wxSize(38, row_h));
        if (m_selected_order_idx == (int)i) {
            b->SetBackgroundColour(ThemeManager::toWxColour(m_engine.m_selection_color));
            b->SetForegroundColour(ThemeManager::contrastColor(m_engine.m_selection_color));
        } else {
            b->SetBackgroundColour(ThemeManager::toWxColour(m_engine.m_bg_color));
            b->SetForegroundColour(ThemeManager::toWxColour(m_engine.m_fg_color));
        }
        b->Bind(wxEVT_BUTTON, [this, i](wxCommandEvent& ev) {
            auto& eng = this->m_engine;
            if (i < eng.order_size()) {
                size_t entry = eng.order_entry(i);
                eng.m_edit_order_pos.store(i);
                this->m_selected_order_idx = (int)i;
                if (eng.is_playing()) {
                    eng.set_play_position(i, 0);
                } else if (entry != Engine::order_npos) {
                    eng.set_active_pattern(entry);
                }
                this->m_tracker->set_pattern(eng.pattern());
                this->update_pattern_list();
            }
        });
        m_order_buttons[i] = b;
        row->Add(b, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 2);

        wxString pat_str;
        pat_str.Printf("%02zu", pat_idx);
        wxStaticText* p = new wxStaticText(m_pattern_list_container, wxID_ANY, pat_str,
                                           wxDefaultPosition, wxSize(28, -1));
        p->SetForegroundColour(ThemeManager::toWxColour(m_engine.m_tracker_note));
        row->Add(p, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 2);

        size_t len = m_engine.pattern(pat_idx).row_count();
        wxString len_str;
        len_str.Printf("%zu", len);
        wxTextCtrl* len_inp = new wxTextCtrl(m_pattern_list_container, wxID_ANY, len_str,
                                            wxDefaultPosition, wxSize(44, -1),
                                            wxTE_PROCESS_ENTER);
        len_inp->SetBackgroundColour(ThemeManager::toWxColour(m_engine.m_tracker_bg));
        len_inp->SetForegroundColour(ThemeManager::toWxColour(m_engine.m_tracker_text));
        
        len_inp->Bind(wxEVT_TEXT_ENTER, [this, pat_idx](wxCommandEvent& ev) {
            wxTextCtrl* inp = dynamic_cast<wxTextCtrl*>(ev.GetEventObject());
            if (inp) {
                long new_len = 0;
                if (inp->GetValue().ToLong(&new_len) && new_len > 0 &&
                    (size_t)new_len <= MAX_ROWS) {
                    this->m_engine.resize_pattern(pat_idx, (size_t)new_len);
                    // Rebuild async so every order row showing this pattern
                    // (it may appear several times) displays the new length;
                    // updating only this field left the duplicates stale.
                    this->CallAfter([this]() {
                        this->update_pattern_list();
                        this->m_tracker->recalculate_size();
                        this->m_tracker->Refresh();
                    });
                }
            }
        });
        len_inp->Bind(wxEVT_KILL_FOCUS, [this, pat_idx, len_inp](wxFocusEvent& ev) {
            ev.Skip();
            long new_len = 0;
            if (len_inp->GetValue().ToLong(&new_len) && new_len > 0 &&
                (size_t)new_len <= MAX_ROWS &&
                (size_t)new_len != this->m_engine.pattern(pat_idx).row_count()) {
                this->m_engine.resize_pattern(pat_idx, (size_t)new_len);
                this->CallAfter([this]() {
                    this->update_pattern_list();
                    this->m_tracker->recalculate_size();
                    this->m_tracker->Refresh();
                });
            }
        });
        m_pattern_length_inputs[pat_idx] = len_inp;
        row->Add(len_inp, 0, wxALIGN_CENTER_VERTICAL);
        list_sizer->Add(row, 0, wxEXPAND | wxBOTTOM, 1);
    }

    m_pattern_list_container->SetSizer(list_sizer);
    list_sizer->SetSizeHints(m_pattern_list_container);
    m_pattern_list_container->Layout();
    m_pattern_scroll->FitInside();
    m_pattern_scroll->Refresh();
    Thaw();
}

void TrackerPanel::update() {
    if (m_tracker) {
        bool is_playing = m_engine.transport_state() != TransportState::Stopped;
        bool tracker_changed = false;
        bool order_changed = false;
        bool row_changed = false;

        if (m_follow_playback) {
            size_t engine_order_pos = m_engine.m_order_pos.load();
            if (m_engine.m_edit_order_pos.load() != engine_order_pos) {
                m_engine.m_edit_order_pos.store(engine_order_pos);
                tracker_changed = true;
            }
            // The engine owns the active pattern (all play modes and song
            // playback set it); mirror it into the view without writing it
            // back. Setting m_active_pattern from here used to drag playback
            // to the stale order entry's pattern, so "Play Pattern" kept
            // playing the previous pattern.
            if (m_tracker->get_pattern() != &m_engine.pattern()) {
                m_tracker->set_pattern(m_engine.pattern());
                tracker_changed = true;
            }

            if (is_playing) {
                int play_row = (int)m_engine.current_row();
                if (m_tracker->get_cursor_row() != play_row) {
                    m_tracker->set_current_row(play_row);
                    tracker_changed = true;
                    row_changed = true;
                }
            }
        }

        size_t current_edit_pos = m_engine.m_edit_order_pos.load();
        size_t current_order_size = m_engine.order_size();
        size_t current_pattern_count = m_engine.pattern_count();

        if ((int)current_edit_pos != m_selected_order_idx ||
            current_order_size != m_last_order_size ||
            current_pattern_count != m_last_pattern_count) {

            // Never destroy the list while a length field is being edited:
            // the rebuild would wipe the half-typed value (and its focus),
            // scrambling the edit. Defer to a later tick instead.
            wxWindow* focus = wxWindow::FindFocus();
            bool editing_length = focus && m_pattern_list_container &&
                                  m_pattern_list_container->IsDescendant(focus);
            if (!editing_length) {
                m_selected_order_idx = (int)current_edit_pos;
                update_pattern_list();
                tracker_changed = true;
                order_changed = true;
            }
        }

        if (is_playing && tracker_changed) {
            m_tracker->ensure_cursor_visible();
        }
        if (tracker_changed && !order_changed && !row_changed) {
            m_tracker->Refresh(false);
        }
        // Follow used to get a free repaint from the voice-field Layout()
        // every tick. Without that, refresh when the play row actually moves
        // so the highlight scrolls even if the cursor did not.
        if (is_playing) {
            int play_row = (int)m_engine.current_row();
            if (play_row != m_last_play_row) {
                m_last_play_row = play_row;
                if (!row_changed)
                    m_tracker->Refresh(false);
            }
        } else {
            m_last_play_row = -1;
        }
        if (tracker_changed || is_playing) {
            update_voice_text_field();
        }
    }
}

void TrackerPanel::grab_focus() {
    if (m_tracker) {
        m_tracker->SetFocus();
    }
}

int TrackerPanel::get_cursor_row() const {
    if (m_tracker) return m_tracker->get_cursor_row();
    return 0;
}

void TrackerPanel::handle_note_action(Action action) {
    if (m_tracker) {
        m_tracker->handle_action(action);
    }
}

void TrackerPanel::update_voice_text_field() {
    if (!m_tracker || !m_voice_text_field) return;

    auto hide_voice = [this]() {
        if (!m_voice_widgets_shown) return;
        m_voice_text_field->Hide();
        m_voice_copy_btn->Hide();
        m_voice_paste_btn->Hide();
        m_voice_search_btn->Hide();
        m_last_voice_idx = 255;
        m_last_voice_text.clear();
        m_voice_widgets_shown = false;
        m_voice_text_field->GetParent()->Layout();
    };

    size_t current_track = m_tracker->get_cursor_track();
    int cursor_row = m_tracker->get_cursor_row();
    int cursor_col = m_tracker->get_cursor_col();

    if (current_track < m_engine.track_count()) {
        auto* inst = m_engine.track(current_track).instrument();
        if (inst && inst->type() == InstrumentType::Voice) {
            VoiceInstrument* voice = static_cast<VoiceInstrument*>(inst);
            const auto& ev = m_engine.pattern().event(current_track, cursor_row, cursor_col);
            uint8_t phrase_idx = ev.sample_idx;
            // VOICE_NO_PHRASE means the note has no phrase index yet: show an
            // empty editor (typing there will assign a phrase).
            wxString text = (phrase_idx == VOICE_NO_PHRASE)
                                ? wxString()
                                : wxString::FromUTF8(voice->get_text(phrase_idx));
            // Update the tracked index BEFORE touching the control: the sync
            // below must never write the displayed text into a stale phrase.
            m_last_voice_idx = phrase_idx;
            if (text != m_last_voice_text) {
                if (m_voice_text_field->GetValue() != text) {
                    // ChangeValue (not SetValue) so no wxEVT_TEXT is emitted;
                    // otherwise the handler would feed this text back into the
                    // phrase, erasing another phrase's text as the cursor moves.
                    m_voice_text_syncing = true;
                    m_voice_text_field->ChangeValue(text);
                    m_voice_text_syncing = false;
                }
                m_last_voice_text = text;
            }
            if (!m_voice_widgets_shown) {
                m_voice_text_field->Show();
                m_voice_copy_btn->Show();
                m_voice_paste_btn->Show();
                m_voice_search_btn->Show();
                m_voice_widgets_shown = true;
                m_voice_text_field->GetParent()->Layout();
            }
            return;
        }
    }

    hide_voice();
}

} // namespace disgrace_ns

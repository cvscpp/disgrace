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

#include "engine.h"
#include "config_manager.h"
#include "../gui/theme.h"
#include "../audio/audio_backend.h"
#include "../audio/jack_backend.h"
#include "../audio/oss_backend.h"
#include "../audio/null_backend.h"
#include "../sequencer/timing.h"
#include "../sequencer/pattern.h"
#include "../mixer/track.h"
#include "../instrument/sample_instrument.h"
#include "../instrument/soundfont_instrument.h"
#include "../instrument/sfz_instrument.h"
#include "../instrument/xrni_instrument.h"
#include "../instrument/dssi_instrument.h"
#include "../instrument/lv2_instrument.h"
#include "../instrument/midi_instrument.h"
#include "../instrument/voice_instrument.h"
#include "../analysis/onset_detector.h"
#include "../analysis/pitch_detector.h"
#include <algorithm>
#include <iostream>
#include <fstream>
#include <thread>
#include <chrono>
#include <filesystem>
#include <cmath>
#if defined(__SSE__) || defined(__x86_64__) || defined(__i386__)
#include <pmmintrin.h>
#endif

namespace fs = std::filesystem;

namespace disgrace_ns {

namespace {

// Denormal (subnormal) floats can make SSE FP arithmetic ~100x slower, and
// feedback loops (reverb combs/allpasses, filters, long effect tails) are
// where denormals breed. Enable Flush-To-Zero + Denormals-Are-Zero once per
// calling thread: silent tails stay exact zero, normal audio is
// bit-identical, only denormal inputs/results are flushed. Thread-local
// guard because JACK/OSS own the realtime thread and offline export runs on
// another one; every audio path funnels through render_block_multi().
inline void enable_flush_denormals_to_zero() {
#if defined(__SSE__) || defined(__x86_64__) || defined(__i386__)
    thread_local bool done = false;
    if (done) return;
    done = true;
    _MM_SET_FLUSH_ZERO_MODE(_MM_FLUSH_ZERO_ON);
    _MM_SET_DENORMALS_ZERO_MODE(_MM_DENORMALS_ZERO_ON);
#endif
}

std::unique_ptr<AudioBackend> make_audio_backend(Engine *engine, AudioBackendType type,
                                                 uint32_t num_ins, uint32_t num_outs,
                                                 uint32_t num_midi_ins, uint32_t num_midi_outs,
                                                 uint32_t sample_rate)
{
    switch (type) {
        case AudioBackendType::Jack:
            // JACK's server rate is authoritative; sample_rate is ignored.
            return std::make_unique<JackBackend>(engine, num_ins, num_outs, num_midi_ins, num_midi_outs);
        case AudioBackendType::Oss:
            return std::make_unique<OssBackend>(engine, num_ins, num_outs, num_midi_ins, num_midi_outs, sample_rate);
        case AudioBackendType::Null:
            break;
    }
    return std::make_unique<NullBackend>(sample_rate);
}

std::unique_ptr<Instrument> make_instrument_for_type(Engine* engine, InstrumentType type, uint32_t sample_rate,
                                                     uint32_t block_size)
{
    std::unique_ptr<Instrument> inst;
    switch (type) {
        case InstrumentType::Sampler:   inst = std::make_unique<SampleInstrument>((double)sample_rate); break;
        case InstrumentType::SoundFont: inst = std::make_unique<SoundFontInstrument>((double)sample_rate); break;
        case InstrumentType::SFZ:       inst = std::make_unique<SfzInstrument>((double)sample_rate); break;
        case InstrumentType::XRNI:      inst = std::make_unique<XrniInstrument>((double)sample_rate); break;
        case InstrumentType::Plugin:    inst = std::make_unique<DSSIInstrument>((double)sample_rate); break;
        case InstrumentType::Midi:      inst = std::make_unique<MidiInstrument>(engine); break;
        case InstrumentType::Voice:     inst = std::make_unique<VoiceInstrument>(engine); break;
        default:                        inst = std::make_unique<NoneInstrument>(); break;
    }
    if (inst) inst->set_block_size(block_size);
    return inst;
}

bool is_notation_instrument_type(InstrumentType type)
{
    return type == InstrumentType::SoundFont ||
           type == InstrumentType::SFZ ||
           type == InstrumentType::Plugin;
}

} // namespace

Engine::Engine() : m_initialized(false), m_timing(44100) {
    m_transport = std::make_unique<Transport>(*this);
    // Backend is created in initialize() once the config is loaded.
    m_export_progress.store(0.0f);
    m_is_exporting.store(false);
}

Engine::~Engine() {
    shutdown();
}

bool Engine::initialize() {
    if (m_initialized) return true;
    
    ConfigManager::instance().load();
    const auto& conf = ConfigManager::instance().config();
    m_audio_backend_type = conf.audio_backend;
    m_num_ins = conf.num_audio_ins;
    m_num_outs = conf.num_audio_outs;
    m_num_midi_ins = conf.num_midi_ins;
    m_num_midi_outs = conf.num_midi_outs;
    m_gui_button_height = conf.gui_button_height;
    m_gui_font_size = conf.gui_font_size;
    m_gui_theme = conf.gui_theme;
    m_waveform_color = conf.waveform_color;
    m_bg_color = conf.bg_color;
    m_fg_color = conf.fg_color;
    m_button_color = conf.button_color;
    m_boxtype = conf.boxtype;
    m_btn_boxtype = conf.btn_boxtype;
    m_label_boxtype = conf.label_boxtype;

    m_tracker_bg = conf.tracker_bg;
    m_tracker_text = conf.tracker_text;
    m_tracker_cursor = conf.tracker_cursor;
    m_tracker_row_highlight = conf.tracker_row_highlight;
    m_tracker_lpb_highlight = conf.tracker_lpb_highlight;
    m_tracker_note = conf.tracker_note;
    m_tracker_sample = conf.tracker_sample;
    m_tracker_volume = conf.tracker_volume;
    m_tracker_effect = conf.tracker_effect;

    m_project_sample_rate = conf.sample_rate;

    m_key_bindings.set_layout((KeyboardLayout)conf.keyboard_layout);
    ThemeManager::apply_theme_and_settings(*this);
    set_worker_threads(conf.num_worker_threads);

    // Create the backend with the configured port counts and project rate.
    m_backend = make_audio_backend(this, m_audio_backend_type, m_num_ins, m_num_outs,
                                   m_num_midi_ins, m_num_midi_outs, m_project_sample_rate);
    new_project();
    if (!m_backend->start()) {
        std::cerr << "Failed to start " << audio_backend_type_label(m_audio_backend_type)
                  << " backend, falling back to null backend." << std::endl;
        m_backend = std::make_unique<NullBackend>(m_project_sample_rate);
        m_backend->start();
    }
    propagate_sample_rate(m_backend->sample_rate());
    m_initialized = true;
    return true;
}

void Engine::load_config() {
    const auto& conf = ConfigManager::instance().config();
    m_audio_backend_type = conf.audio_backend;
    m_num_ins = conf.num_audio_ins;
    m_num_outs = conf.num_audio_outs;
    m_num_midi_ins = conf.num_midi_ins;
    m_num_midi_outs = conf.num_midi_outs;
    m_gui_button_height = conf.gui_button_height;
    m_gui_font_size = conf.gui_font_size;
    m_gui_theme = conf.gui_theme;
    m_waveform_color = conf.waveform_color;
    m_bg_color = conf.bg_color;
    m_fg_color = conf.fg_color;
    m_button_color = conf.button_color;
    m_boxtype = conf.boxtype;
    m_btn_boxtype = conf.btn_boxtype;
    m_label_boxtype = conf.label_boxtype;

    m_tracker_bg = conf.tracker_bg;
    m_tracker_text = conf.tracker_text;
    m_tracker_cursor = conf.tracker_cursor;
    m_tracker_row_highlight = conf.tracker_row_highlight;
    m_tracker_lpb_highlight = conf.tracker_lpb_highlight;
    m_tracker_note = conf.tracker_note;
    m_tracker_sample = conf.tracker_sample;
    m_tracker_volume = conf.tracker_volume;
    m_tracker_effect = conf.tracker_effect;

    m_project_sample_rate = conf.sample_rate;

    m_key_bindings.set_layout((KeyboardLayout)conf.keyboard_layout);

    // Re-apply theme-derived accent colors
    ThemeManager::apply_theme_and_settings(*this);

    // Rate-configurable backends follow the loaded project rate immediately.
    if (m_backend && (m_backend->type() == AudioBackendType::Oss ||
                      m_backend->type() == AudioBackendType::Null) &&
        m_backend->sample_rate() != m_project_sample_rate) {
        reinitialize_audio(m_num_ins, m_num_outs, m_num_midi_ins, m_num_midi_outs);
    }
}

void Engine::save_config() {
    auto& conf = ConfigManager::instance().config();
    conf.audio_backend = m_audio_backend_type;
    conf.sample_rate = m_project_sample_rate;
    conf.num_audio_ins = m_num_ins;
    conf.num_audio_outs = m_num_outs;
    conf.num_midi_ins = m_num_midi_ins;
    conf.num_midi_outs = m_num_midi_outs;
    conf.gui_button_height = m_gui_button_height;
    conf.gui_font_size = m_gui_font_size;
    conf.gui_theme = m_gui_theme;
    conf.waveform_color = m_waveform_color;
    conf.bg_color = m_bg_color;
    conf.fg_color = m_fg_color;
    conf.button_color = m_button_color;
    conf.boxtype = m_boxtype;
    conf.btn_boxtype = m_btn_boxtype;
    conf.label_boxtype = m_label_boxtype;

    conf.tracker_bg = m_tracker_bg;
    conf.tracker_text = m_tracker_text;
    conf.tracker_cursor = m_tracker_cursor;
    conf.tracker_row_highlight = m_tracker_row_highlight;
    conf.tracker_lpb_highlight = m_tracker_lpb_highlight;
    conf.tracker_note = m_tracker_note;
    conf.tracker_sample = m_tracker_sample;
    conf.tracker_volume = m_tracker_volume;
    conf.tracker_effect = m_tracker_effect;

    conf.keyboard_layout = (int)m_key_bindings.get_layout();
    ConfigManager::instance().save();
}

void Engine::shutdown() {
    if (!m_initialized) return;
    save_config();
    m_backend->stop();
    m_initialized = false;
    if (!m_project_temp_dir.empty() && fs::exists(m_project_temp_dir)) {
        try { fs::remove_all(m_project_temp_dir); } catch (...) {}
    }
}

void Engine::new_project() {
    if (!m_project_temp_dir.empty() && fs::exists(m_project_temp_dir)) {
        try { fs::remove_all(m_project_temp_dir); } catch (...) {}
    }
    m_project_temp_dir = "";
    m_master.reset((float)m_sample_rate);

    m_tracks.clear();
    m_buses.clear();
    m_instruments.clear();
    m_patterns.clear();
    m_order.clear();
    
    // Add master bus as the first bus (index 0) - permanent, not removable
    m_buses.emplace_back();
    m_buses[0].set_name("Master");
    
    // Add one default instrument
    add_instrument();
    
    // Add one default track using the default instrument, so the pools
    // start 1:1 with no orphan entry. Otherwise the unused default
    // instrument lingers through later joins/deletions and the instrument
    // list ends up one longer than necessary.
    add_track();
    if (!m_tracks.empty() && !m_instruments.empty()) {
        m_tracks.back().set_instrument(m_instruments.back().get());
    }
    
    // Add one default pattern
    create_pattern();
    
    // Initialize order
    m_order.push_back(0);
    m_order_start.store(0);
    m_order_end.store(0);
    
    m_active_pattern.store(0);
    m_current_row = 0;
    m_current_tick = 0;
    m_edit_order_pos.store(0);
    m_order_pos.store(0);

    m_project_title = "Untitled Project";
    m_project_artist = "Unknown Artist";
    m_project_album = "";
    m_project_year = "";
    m_project_path = "";
}

std::string Engine::project_display_name() const {
    if (!m_project_title.empty() && m_project_title != "Untitled Project")
        return m_project_title;
    if (!m_project_path.empty()) {
        try {
            std::string stem = fs::path(m_project_path).stem().string();
            if (!stem.empty()) return stem;
        } catch (...) {}
    }
    return "Untitled";
}

void Engine::reinitialize_audio(uint32_t num_ins, uint32_t num_outs, uint32_t num_midi_ins, uint32_t num_midi_outs) {
    m_backend->stop();
    m_num_ins = num_ins; m_num_outs = num_outs;
    m_num_midi_ins = num_midi_ins; m_num_midi_outs = num_midi_outs;
    
    m_backend = make_audio_backend(this, m_audio_backend_type, num_ins, num_outs,
                                   num_midi_ins, num_midi_outs, m_project_sample_rate);
    if (!m_backend->start()) {
        std::cerr << "Failed to restart " << audio_backend_type_label(m_audio_backend_type)
                  << " backend, falling back to null backend." << std::endl;
        m_backend = std::make_unique<NullBackend>(m_project_sample_rate);
        m_backend->start();
    }
    propagate_sample_rate(m_backend->sample_rate());
}

void Engine::set_project_sample_rate(uint32_t sr) {
    if (sr < 8000 || sr > 192000) return;

    // JACK's server owns the sample rate; a project cannot override it.
    if (m_backend && m_backend->type() == AudioBackendType::Jack) {
        const uint32_t actual = m_backend->sample_rate();
        if (actual != 0 && actual != sr) {
            std::cerr << "[Engine] JACK runs at " << actual
                      << " Hz; project sample rate " << sr
                      << " Hz cannot be applied while using JACK.\n";
        }
        return;
    }

    m_project_sample_rate = sr;
    if (m_backend &&
        (m_backend->type() == AudioBackendType::Oss ||
         m_backend->type() == AudioBackendType::Null)) {
        if (m_backend->sample_rate() != sr) {
            if (transport().is_playing()) stop();
            reinitialize_audio(m_num_ins, m_num_outs, m_num_midi_ins, m_num_midi_outs);
        }
    }
}

bool Engine::audio_active() const {
    return m_backend && m_backend->is_active() && m_backend->type() != AudioBackendType::Null;
}

AudioBackendType Engine::active_audio_backend_type() const
{
    return m_backend ? m_backend->type() : AudioBackendType::Null;
}

bool Engine::is_playing() const { return transport().is_playing(); }

void Engine::set_worker_threads(uint32_t n) {
    size_t count = 0;
    if (n == 255) {
        // Auto: use hardware_concurrency minus one (for the audio thread itself).
        unsigned hw = std::thread::hardware_concurrency();
        count = (hw > 1) ? hw - 1 : 0;
    } else {
        count = n;
    }

    if (!m_thread_pool) {
        m_thread_pool = std::make_unique<AudioThreadPool>(count);
    } else {
        m_thread_pool->resize(count);
    }
    ConfigManager::instance().config().num_worker_threads = n;
}

void Engine::propagate_sample_rate(uint32_t sr) {
    if (sr == 0) sr = 44100;
    m_sample_rate = sr;
    // Keep the displayed project rate in sync with what the backend actually
    // runs at (JACK may ignore a requested rate, OSS may negotiate another).
    m_project_sample_rate = sr;
    m_timing.set_sample_rate(sr);
    m_metronome.set_sample_rate((double)sr);
    for (auto& track : m_tracks) track.chain().set_sample_rate((float)sr);
    for (auto& bus : m_buses) bus.chain().set_sample_rate((float)sr);
    m_master.set_sample_rate((float)sr);
    const uint32_t block = m_backend ? m_backend->buffer_size() : 0;
    for (auto& inst : m_instruments) {
        inst->set_sample_rate((double)sr);
        inst->set_block_size(block);
    }
}

void Engine::start() { 
    transport().play();
    EngineCommand cmd;
    cmd.type = EngineCommandType::Play;
    m_cmd_queue.push(cmd);
}
void Engine::stop() { 
    transport().stop();
    // Invalidate any tick the audio thread may still be executing for the
    // previous playback before the caller rewinds the sequencer state.
    m_play_epoch.fetch_add(1, std::memory_order_acq_rel);
    EngineCommand cmd;
    cmd.type = EngineCommandType::Stop;
    m_cmd_queue.push(cmd);
    panic();
}

void Engine::panic() {
    for (auto& track : m_tracks) {
        track.panic();
    }
    // All notes are silenced; drop the held-note/subtrack assignments so a
    // lost note-off cannot keep a column reserved forever.
    for (auto& slot : m_live_input) slot = LiveInputNote{};
}
void Engine::play() {
    play(m_current_row.load());
}

void Engine::play(size_t row) {
    // Starting playback (Space / Play button) operates on the navigated
    // edit position, not on wherever playback last stopped: without this,
    // moving to pattern m while stopped and pressing Play would resume the
    // stale order position n. Already-playing: leave everything alone.
    const bool was_playing = transport().is_playing();
    if (!was_playing && !m_order.empty()) {
        size_t pos = m_edit_order_pos.load();
        if (pos >= m_order.size()) pos = m_order.size() - 1;
        m_edit_order_pos.store(pos);
        set_play_position(pos, row);
        // set_play_position -> stop() enqueues Stop. A bare transport().play()
        // is undone on the next audio callback. start() enqueues Play after
        // that Stop so the command queue ends in the playing state.
    }
    if (!was_playing)
        start();
}

void Engine::play_song() {
    stop();
    m_order_pos.store(0);
    // Keep the editor position and the play position in step so follow-
    // playback does not have to drag the tracker back from a stale entry.
    m_edit_order_pos.store(0);
    if (!m_order.empty()) {
        set_active_pattern(m_order[0]);
    }
    m_current_row = 0;
    m_current_tick = 0;
    m_samples_until_next_tick.store(0);
    set_loop(false);
    auto_seek();
    start();
}

void Engine::play_pattern() {
    stop();
    // The pattern being looped is the one currently selected in the editor.
    // Pin the order position to it: otherwise the order position still points
    // at the previously played entry, which used to make follow-playback
    // switch the tracker (and the active pattern) to that previous pattern.
    if (!m_order.empty()) {
        const size_t pat_idx = m_active_pattern.load();
        size_t pos = m_edit_order_pos.load();
        if (pos >= m_order.size() || m_order[pos] != pat_idx) {
            pos = order_npos;
            for (size_t i = 0; i < m_order.size(); ++i) {
                if (m_order[i] == pat_idx) { pos = i; break; }
            }
        }
        if (pos != order_npos) {
            m_edit_order_pos.store(pos);
            m_order_pos.store(pos);
        }
    }
    m_current_row = 0;
    m_current_tick = 0;
    m_samples_until_next_tick.store(0);
    set_loop(true);
    auto_seek();
    start();
}

void Engine::play_from_position(size_t row) {
    stop();
    if (!m_order.empty()) {
        size_t pos = m_edit_order_pos.load();
        if (pos >= m_order.size()) pos = m_order.size() - 1;
        m_edit_order_pos.store(pos);
        m_order_pos.store(pos);
        set_active_pattern(m_order[pos]);
    }
    // Clamp like set_play_position: the cursor row may be stale after a
    // pattern change or resize.
    if (!m_patterns.empty()) {
        const size_t rows = pattern().row_count();
        if (rows == 0) row = 0;
        else if (row >= rows) row = rows - 1;
    }
    m_current_row = row;
    m_current_tick = 0;
    m_samples_until_next_tick.store(0);
    set_loop(true);
    auto_seek();
    start();
}

void Engine::set_play_position(size_t order_pos, size_t row) {
    bool was_playing = is_playing();
    bool was_looping = transport().m_loop_pattern.load();
    stop();
    if (order_pos < m_order.size()) {
        m_order_pos.store(order_pos);
        set_active_pattern(m_order[order_pos]);
    }
    // Clamp the row to the (possibly newly selected) pattern: order
    // entries can have different lengths, and a stale cursor row would
    // otherwise start past the end.
    if (!m_patterns.empty()) {
        size_t rows = pattern().row_count();
        if (rows == 0) row = 0;
        else if (row >= rows) row = rows - 1;
    }
    m_current_row = row;
    m_current_tick = 0;
    m_samples_until_next_tick.store(0);
    // Resume notes/samples that were triggered earlier than the new start
    // position (the "follow the sample" behaviour). This runs for Play from
    // stopped as well, not only when seeking during playback.
    auto_seek();
    if (was_playing) {
        transport().set_loop(was_looping);
        start();
    }
}

void Engine::auto_seek() {
    const size_t pat_idx = m_active_pattern.load();
    if (pat_idx >= m_patterns.size()) return;

    const Pattern& pat = *m_patterns[pat_idx];
    const size_t target_row = m_current_row.load();
    const size_t cur_order = m_order_pos.load();
    // Only walk earlier order entries when the active pattern really is the
    // one at the play position; otherwise the row math would be bogus.
    const bool order_matches =
        cur_order < m_order.size() && m_order[cur_order] == pat_idx;

    for (size_t t = 0; t < m_tracks.size() && t < pat.track_count(); ++t) {
        const size_t num_cols = pat.column_count(t);
        for (size_t c = 0; c < num_cols; ++c) {
            int found_row = -1;
            uint8_t found_note = 255;
            uint8_t found_vol = 255;
            uint8_t found_sample = 0;
            size_t elapsed_rows = 0;

            // Scan backwards in the active pattern first.
            for (int r = (int)target_row - 1; r >= 0; --r) {
                const auto& ev = pat.event(t, (size_t)r, c);
                if (ev.note == 254) break;
                if (ev.note != 255) {
                    found_row = r;
                    found_note = ev.note;
                    found_vol = ev.volume;
                    found_sample = ev.sample_idx;
                    elapsed_rows = target_row - (size_t)r;
                    break;
                }
            }

            // Nothing here: if the note was triggered in an earlier order
            // entry and no note-off intervened, follow it across the pattern
            // boundary (matters when seeking into a later song section).
            if (found_row == -1 && order_matches) {
                size_t rows_before = target_row;
                bool cut = false;
                for (size_t q = cur_order; q-- > 0; ) {
                    const size_t pidx = m_order[q];
                    if (pidx >= m_patterns.size()) break;
                    const Pattern& pp = *m_patterns[pidx];
                    const size_t prow = pp.row_count();
                    if (c < pp.column_count(t)) {
                        for (int r = (int)prow - 1; r >= 0; --r) {
                            const auto& ev = pp.event(t, (size_t)r, c);
                            if (ev.note == 254) { cut = true; break; }
                            if (ev.note != 255) {
                                found_row = r;
                                found_note = ev.note;
                                found_vol = ev.volume;
                                found_sample = ev.sample_idx;
                                elapsed_rows = rows_before + (prow - (size_t)r);
                                break;
                            }
                        }
                    }
                    if (found_row != -1 || cut) break;
                    rows_before += prow;
                }
            }

            if (found_row != -1 && found_note != 255 && found_note != 254) {
                // elapsed_rows is in tracker rows; offset_samples is elapsed
                // *engine* samples, which the voices convert to their own
                // sample position (SampleVoice applies its playback rate).
                const size_t offset_samples = elapsed_rows * m_timing.samples_per_row();
                m_tracks[t].note_on(found_note, found_vol == 255 ? 100 : found_vol,
                                    c, offset_samples, found_sample);
            }
        }
    }
}

void Engine::drain_preview_events() {
    PreviewEvent ev;
    while (m_preview_queue.pop(ev)) {
        if (ev.track >= m_tracks.size()) continue;
        if (ev.note == 255 || ev.note == 254)
            m_tracks[ev.track].note_off(ev.column);
        else
            m_tracks[ev.track].note_on(ev.note, 100, ev.column);
    }
}

void Engine::preview_note(size_t t, uint8_t note, size_t column) {
    if (t >= m_tracks.size()) return;
    if (!audio_active()) {
        if (note == 254) m_tracks[t].note_off(column);
        else m_tracks[t].note_on(note, 100, column);
        return;
    }
    PreviewEvent ev;
    ev.track = (uint16_t)t;
    ev.column = (uint16_t)column;
    ev.note = note;
    m_preview_queue.push(ev);
}

void Engine::stop_preview(size_t t, size_t column) {
    if (t >= m_tracks.size()) return;
    if (!audio_active()) {
        m_tracks[t].note_off(column);
        return;
    }
    PreviewEvent ev;
    ev.track = (uint16_t)t;
    ev.column = (uint16_t)column;
    ev.note = 255;
    m_preview_queue.push(ev);
}

void Engine::start_sample_preview(std::shared_ptr<SampleData> data, int via_track,
                                    size_t sel_start, size_t sel_end, bool loop) {
    std::lock_guard<std::mutex> lock(m_preview_mutex);
    m_preview_via_track = via_track;
    if (via_track >= 0) {
        m_preview_voice.reset();
        m_preview_playback_pos.store(-1);
    } else {
        m_preview_voice = std::make_unique<SampleVoice>(data, m_sample_rate);
        size_t data_size = data ? data->left.size() : 0;
        size_t end = (sel_end > sel_start && sel_end <= data_size) ? sel_end : 0;
        m_preview_voice->set_region(end, loop, sel_start);
        // sel_start is a sample-frame position (bypass time conversion).
        m_preview_voice->start_at_frame(69, 100, 440.0f, (double)sel_start);
    }
}

void Engine::stop_sample_preview() {
    std::lock_guard<std::mutex> lock(m_preview_mutex);
    if (m_preview_voice) {
        m_preview_voice->panic();
        m_preview_voice.reset();
    }
    m_preview_playback_pos.store(-1);
    m_preview_via_track = -1;
}

size_t Engine::allocate_live_column(size_t track, uint8_t note, bool allow_add)
{
    if (m_patterns.empty() || track >= m_tracks.size()) return 0;
    const size_t cols = pattern().column_count(track);
    if (cols == 0) return 0;

    // Columns already occupied by other held notes on this track.
    bool used[MAX_COLS] = {};
    for (size_t n = 0; n < 128; ++n) {
        if (n == note) continue;
        const LiveInputNote& s = m_live_input[n];
        if (s.active && s.play_track == track && s.play_column < MAX_COLS)
            used[s.play_column] = true;
    }
    for (size_t c = 0; c < cols && c < MAX_COLS; ++c) {
        if (!used[c]) return c;
    }
    if (allow_add && cols < MAX_COLS) {
        // Grow the track by one subtrack to host the extra chord voice.
        // Subtrack counts are global per track, so this is applied to every
        // pattern (columns are preallocated, no RT reallocation happens).
        set_track_columns(track, cols + 1);
        return cols;
    }
    return 0;
}

size_t Engine::allocate_record_column(size_t track, uint8_t note, bool allow_add)
{
    if (m_patterns.empty() || track >= m_tracks.size()) return 0;
    const size_t cols = pattern().column_count(track);
    if (cols == 0) return 0;

    bool used[MAX_COLS] = {};
    for (size_t n = 0; n < 128; ++n) {
        if (n == note) continue;
        const LiveInputNote& s = m_live_input[n];
        if (s.recording && s.rec_track == track && s.rec_column < MAX_COLS)
            used[s.rec_column] = true;
    }
    for (size_t c = 0; c < cols && c < MAX_COLS; ++c) {
        if (!used[c]) return c;
    }
    if (allow_add && cols < MAX_COLS) {
        set_track_columns(track, cols + 1);
        return cols;
    }
    return 0;
}

void Engine::record_note(uint8_t note, size_t column)
{
    size_t row = current_row();
    Pattern& current_pattern = pattern();
    const size_t rec_track = m_record_track.load(std::memory_order_relaxed);
    if (rec_track < current_pattern.track_count()) {
        TrackEvent& ev = current_pattern.event(rec_track, row, column);
        const bool was_empty = (ev.note == 255);
        ev.note = note;
        // Freshly recorded notes on a voice track default to "no phrase
        // index" so they inherit the currently playing phrase instead of
        // implicitly selecting phrase 00.
        if (was_empty && ev.sample_idx == 0 && rec_track < m_tracks.size()) {
            auto* inst = m_tracks[rec_track].instrument();
            if (inst && inst->type() == InstrumentType::Voice)
                ev.sample_idx = VOICE_NO_PHRASE;
        }
    }
}

void Engine::record_note_off(size_t column)
{
    size_t row = current_row();
    Pattern& current_pattern = pattern();
    const size_t rec_track = m_record_track.load(std::memory_order_relaxed);
    if (rec_track < current_pattern.track_count()) {
        current_pattern.event(rec_track, row, column).note = 254;
    }
}

void Engine::process_tick() 
{ 
    // The GUI thread can stop/rewind/restart playback while this tick runs
    // on the audio thread. Capture the playback epoch and only commit the
    // tick's results if it did not change: otherwise a tick belonging to the
    // previous pattern/song would overwrite the freshly selected state (the
    // "Play Pattern" played the previous pattern symptom).
    if (!transport().is_playing()) return;
    const uint32_t epoch = m_play_epoch.load(std::memory_order_acquire);
    size_t pat_idx = m_active_pattern.load();
    if (pat_idx >= m_patterns.size()) return;
    Pattern& pat = *m_patterns[pat_idx];

    const int  tick_in = m_current_tick;
    size_t     row     = m_current_row.load(std::memory_order_relaxed);

    if (tick_in == 0) {
        if (epoch != m_play_epoch.load(std::memory_order_acquire)) return;
        for (size_t t = 0; t < m_tracks.size() && t < pat.track_count(); ++t) {
            // Row-scoped tracker effects should not leak into later rows.
            m_tracks[t].m_fx_state.retrig_ticks = 0;
            m_tracks[t].m_fx_state.retrig_counter = 0;
            m_tracks[t].m_fx_state.note_cut_tick = -1;

            size_t num_cols = pat.column_count(t);
            for (size_t c = 0; c < num_cols; ++c) {
                TrackEvent& ev = pat.event(t, row, c);
                if (ev.note == 254) {
                    m_tracks[t].note_off(c);
                } else if (ev.note != 255) {
                    m_tracks[t].schedule_note_on(ev.note, ev.volume == 255 ? 100 : ev.volume,
                                                 c, ev.sample_idx,
                                                 m_timing.samples_per_row());
                }
                if (c == 0) handle_effect_row_start(t, ev);
            }
        }
    }

    for (size_t t = 0; t < m_tracks.size(); ++t) {
        m_tracks[t].process_tick(tick_in);
    }

    int  tick = tick_in + 1;
    size_t order_pos = m_order_pos.load(std::memory_order_relaxed);
    size_t next_pat_idx = pat_idx;
    bool song_end = false;
    if (tick >= m_timing.speed()) {
        tick = 0;
        row++;
        if (row >= pat.row_count()) {
            row = 0;
            if (!transport().m_loop_pattern.load()) {
                size_t next_order_pos = order_pos + 1;
                size_t end_pos = m_order_end.load();
                if (end_pos == 0 && !m_order.empty()) end_pos = m_order.size() - 1;

                if (next_order_pos > end_pos) {
                    song_end = true;
                } else if (next_order_pos < m_order.size()) {
                    order_pos = next_order_pos;
                    next_pat_idx = m_order[next_order_pos];
                }
            }
        }
    }

    if (epoch != m_play_epoch.load(std::memory_order_acquire)) {
        // Playback was stopped/rewound while this tick was running; drop the
        // results instead of clobbering the new playback state.
        return;
    }

    if (song_end) {
        m_current_tick = 0;
        m_current_row.store(0, std::memory_order_relaxed);
        transport().stop();
        panic();
        return;
    }

    m_current_tick = tick;
    m_current_row.store(row, std::memory_order_relaxed);
    if (order_pos != m_order_pos.load(std::memory_order_relaxed)) {
        m_order_pos.store(order_pos, std::memory_order_relaxed);
        set_active_pattern(next_pat_idx);
    }
}

void Engine::handle_effect_row_start(size_t t, const TrackEvent& ev)
{
    auto& track = m_tracks[t];
    auto process_fx = [&](uint8_t fx, uint8_t param) {
        if (fx == 0) return;
        switch (fx) {
            case 0x0F: if (param < 32) m_timing.set_speed(param); else m_timing.set_bpm(param); break;
            case 0x0C: track.set_volume(param / 64.f); break;
            case 0x0A: track.m_fx_state.vol_slide_up = (param >> 4); track.m_fx_state.vol_slide_down = (param & 0x0F); break;
            case 0x03: track.m_fx_state.porta_speed = param * 0.0005f; track.m_fx_state.porta_active = true; break;
            case 0x0E: { uint8_t sub = param >> 4; uint8_t val = param & 0x0F; if (sub == 0x9) { track.m_fx_state.retrig_ticks = val; track.m_fx_state.retrig_counter = 0; } else if (sub == 0xC) track.m_fx_state.note_cut_tick = val; break; }
        }
    };
    process_fx(ev.effect1, ev.param1);
    process_fx(ev.effect2, ev.param2);
}

void Engine::process_audio(const float* const* in_bufs, uint32_t num_ins, float** out_bufs, uint32_t num_outs, size_t nframes)
{
    // During offline (non-realtime) export, the export thread owns all engine state
    // (tick advancement, voice rendering). The JACK callback must not interfere.
    if (m_is_exporting.load() && !m_master.m_export_mute.load()) {
        for (uint32_t j = 0; j < num_outs; ++j)
            if (out_bufs[j]) std::fill(out_bufs[j], out_bufs[j] + nframes, 0.f);
        return;
    }

    MidiMessage msg;
    while (m_midi_queue.pop(msg)) {
        if (m_tracks.empty()) break;
        uint8_t status = msg.status & 0xF0;

        // Playback target: the selected (cursor) track, i.e. its instrument.
        // When the Instrument tab is active, audition the instrument selected
        // there instead (which may live on a different track). Recording always
        // lands on the selected track (record_note uses m_record_track).
        size_t target_track = m_record_track.load(std::memory_order_relaxed);
        if (target_track >= m_tracks.size()) target_track = m_tracks.size() - 1;
        if (m_instrument_tab_active.load()) {
            int fi = m_focused_instrument.load();
            if (fi >= 0) {
                int t = find_track_for_instrument((size_t)fi);
                if (t >= 0) target_track = (size_t)t;
            }
        }

        if (status == 0x90 && msg.data2 != 0) {
            const uint8_t note = msg.data1 & 0x7F;
            const bool playing = transport().is_playing();
            const bool recording = m_record_enabled && playing;
            size_t rec_track = m_record_track.load(std::memory_order_relaxed);
            if (rec_track >= m_tracks.size()) rec_track = target_track;
            const bool record_here = recording && rec_track == target_track;

            // Give every held note its own subtrack. When recording into this
            // same track, grow it as needed so the chord fits; plain audition
            // only reuses columns that already exist.
            const size_t play_col = allocate_live_column(target_track, note, record_here);
            m_tracks[target_track].note_on(note, msg.data2, play_col);

            LiveInputNote& slot = m_live_input[note];
            slot.active      = true;
            slot.play_track  = target_track;
            slot.play_column = play_col;
            slot.recording   = false;

            if (recording) {
                size_t rec_col;
                if (rec_track == target_track) {
                    rec_col = play_col;
                } else {
                    rec_col = allocate_record_column(rec_track, note, true);
                }
                slot.recording  = true;
                slot.rec_track  = rec_track;
                slot.rec_column = rec_col;
                record_note(note, rec_col);
            }
        } else if (status == 0x80 || (status == 0x90 && msg.data2 == 0)) {
            const uint8_t note = msg.data1 & 0x7F;
            LiveInputNote& slot = m_live_input[note];
            if (slot.active) {
                const size_t off_track =
                    slot.play_track < m_tracks.size() ? slot.play_track : target_track;
                m_tracks[off_track].note_off(slot.play_column);
                if (slot.recording) record_note_off(slot.rec_column);
                slot = LiveInputNote{};
            } else {
                // Note began before this bookkeeping existed (or before
                // recording armed); fall back to column 0.
                m_tracks[target_track].note_off();
                if (m_record_enabled && transport().is_playing()) record_note_off();
            }
        }
    }

    drain_preview_events();
    process_commands();

    size_t processed = 0;
    while (processed < nframes) {
        // Snapshot the transport state once per iteration. The GUI thread can
        // start/stop playback at any moment (Transport::play()/stop() are plain
        // atomic stores), and process_tick() itself stops the transport at the
        // song end. When the state was read again after rendering, a Play
        // pressed while this block was rendering made `block` (the full period,
        // not clamped to the tick phase because the transport was still stopped
        // at the top) exceed m_samples_until_next_tick, so the subtraction at
        // the bottom underflowed it to ~SIZE_MAX. From then on no tick ever
        // fired — playback stayed "playing" but silent — and the transport
        // clock computed samples_per_tick - ~SIZE_MAX, i.e. a huge negative
        // time (formats as "-2147483648:...").
        const bool playing = transport().is_playing();
        const uint32_t epoch = m_play_epoch.load(std::memory_order_acquire);
        size_t block = nframes - processed;
        if (playing) {
            if (m_samples_until_next_tick == 0) {
                process_tick();
                // Only hand out a fresh tick budget if the tick did not
                // notice a stop/rewind in the meantime; a rewind already set
                // the phase to 0 so the new playback starts on the next pass.
                if (epoch == m_play_epoch.load(std::memory_order_acquire) &&
                    transport().is_playing())
                    m_samples_until_next_tick = m_timing.samples_per_tick();
            }
            block = std::max<size_t>(1, std::min(block, m_samples_until_next_tick.load()));
        }
        block = std::min(block, MAX_BLOCK);

        const float* offset_in_bufs[64];
        for (uint32_t i = 0; i < num_ins && i < 64; ++i)
            offset_in_bufs[i] = in_bufs ? in_bufs[i] + processed : nullptr;

        float* offset_out_bufs[64];
        for (uint32_t i = 0; i < num_outs && i < 64; ++i)
            offset_out_bufs[i] = out_bufs[i] + processed;

        render_block_multi(offset_out_bufs, num_outs, block, in_bufs ? offset_in_bufs : nullptr, num_ins);
        processed += block;
        if (playing && epoch == m_play_epoch.load(std::memory_order_acquire)) {
            // Saturating: never let the tick phase underflow.
            const size_t phase = m_samples_until_next_tick.load(std::memory_order_relaxed);
            m_samples_until_next_tick.store(phase > block ? phase - block : 0,
                                            std::memory_order_relaxed);
        }
    }

    // Master bus processing on hardware outputs 1-2 (out_bufs[0] and out_bufs[1])
    if (num_outs >= 2 && out_bufs[0] && out_bufs[1]) {
        m_master.process(out_bufs[0], out_bufs[1], nframes);
    }

    if (m_is_exporting.load()) {
        for (uint32_t j = 0; j < num_outs; ++j) {
            if (out_bufs[j]) {
                for (size_t i = 0; i < nframes; ++i) { out_bufs[j][i] = 0.f; }
            }
        }
    }

    if (num_outs >= 2 && out_bufs[0] && out_bufs[1]) {
        for (size_t i = 0; i < nframes; ++i) m_spectral_rb.push((out_bufs[0][i] + out_bufs[1][i]) * 0.5f);
    }

    if (m_metronome_enabled && transport().state() != TransportState::Stopped && !m_is_exporting.load()) {
        if (num_outs >= 2 && out_bufs[0] && out_bufs[1]) {
            float met_l[MAX_BLOCK], met_r[MAX_BLOCK];
            size_t block = std::min(nframes, MAX_BLOCK);
            for(size_t i=0; i<block; ++i) { met_l[i] = 0.f; met_r[i] = 0.f; }
            m_metronome.process(met_l, met_r, block, m_samples_until_next_beat, m_timing.samples_per_beat());
            for(size_t i=0; i<block; ++i) { out_bufs[0][i] += met_l[i]; out_bufs[1][i] += met_r[i]; }
        }
    }
}

void Engine::process_audio(const float* const* in_bufs, uint32_t num_ins, float* out_l, float* out_r, size_t nframes)
{
    float* out_bufs[2] = { out_l, out_r };
    process_audio(in_bufs, num_ins, out_bufs, 2, nframes);
}

void Engine::process_block(float* l, float* r, size_t nframes, const float* const* in_bufs) {
    size_t processed = 0;
    while (processed < nframes) {
        if (m_samples_until_next_tick == 0) {
            process_tick();
            m_samples_until_next_tick = m_timing.samples_per_tick();
        }
        size_t block = std::min(m_samples_until_next_tick.load(), nframes - processed);
        block = std::min(block, MAX_BLOCK);
        
        const float* offset_in_bufs[64];
        for(uint32_t i = 0; i < m_num_ins && i < 64; ++i) {
            offset_in_bufs[i] = in_bufs ? in_bufs[i] + processed : nullptr;
        }

        render_block(l + processed, r + processed, block, in_bufs ? offset_in_bufs : nullptr);
        processed += block; m_samples_until_next_tick -= block;
    }
    m_master.process(l, r, nframes);
}

void Engine::render_block_multi(float** out_bufs, uint32_t num_outs, size_t frames,
                                const float* const* in_bufs, uint32_t num_ins) {
    enable_flush_denormals_to_zero();
    if (m_is_recording_sample.load()) {
        bool should_record = false;
        if (m_recording_sample_mode.load() == SampleRecordMode::Free) {
            should_record = true;
        } else {
            // Detect pattern start: tick 0 of row 0, at the very first sample of that tick.
            if (m_current_row == 0 && m_current_tick == 0 && m_samples_until_next_tick == m_timing.samples_per_tick()) {
                if (!m_recording_synced_active.load()) {
                    // First pattern start: begin recording
                    m_recording_synced_active.store(true);
                    m_recording_loop_count.store(0);
                } else {
                    // Subsequent pattern starts: count a new loop
                    m_recording_loop_count.fetch_add(1);
                }
            }
            if (m_recording_synced_active.load()) {
                should_record = true;
            }
        }

        // Always expose the current row so the GUI can show progress/countdown.
        m_recording_synced_row.store(m_current_row);
        m_recording_synced_tick.store((size_t)m_current_tick);

        if (should_record && in_bufs) {
            SampleData* sd = m_recording_sample_ptr.load(std::memory_order_acquire);
            if (sd) {
                size_t wp = m_recording_write_pos.load(std::memory_order_relaxed);
                size_t cap = sd->left.size();
                uint32_t ch = m_recording_input_channel;

                if (m_recording_is_mono) {
                    if (ch < m_num_ins && in_bufs[ch] && wp < cap) {
                        size_t to_write = std::min(frames, cap - wp);
                        for (size_t i = 0; i < to_write; ++i)
                            sd->left[wp + i] = in_bufs[ch][i];
                        m_recording_write_pos.fetch_add(to_write, std::memory_order_release);
                    }
                } else {
                    if (ch < m_num_ins - 1 && in_bufs[ch] && in_bufs[ch+1] && wp < cap) {
                        size_t to_write = std::min(frames, cap - wp);
                        for (size_t i = 0; i < to_write; ++i) {
                            sd->left[wp + i] = in_bufs[ch][i];
                            sd->right[wp + i] = in_bufs[ch+1][i];
                        }
                        m_recording_write_pos.fetch_add(to_write, std::memory_order_release);
                    } else if (ch < m_num_ins && in_bufs[ch] && wp < cap) {
                        size_t to_write = std::min(frames, cap - wp);
                        for (size_t i = 0; i < to_write; ++i) {
                            sd->left[wp + i] = in_bufs[ch][i];
                            sd->right[wp + i] = in_bufs[ch][i];
                        }
                        m_recording_write_pos.fetch_add(to_write, std::memory_order_release);
                    }
                }
            }
        }
    }

    // Update per-channel input peak levels for GUI meters. The fall is
    // time-based (~0.25 s time constant) so it does not depend on the
    // buffer size and the meter drops to zero promptly once the input goes
    // silent. Decay is applied even when in_bufs is null so a stale level
    // can never remain frozen.
    {
        const float block_seconds =
            (float)frames / (float)std::max(1u, m_sample_rate);
        const float decay = std::max(0.0f, 1.0f - block_seconds / 0.25f);
        for (uint32_t ch = 0; ch < m_num_ins && ch < MAX_INS; ++ch) {
            float peak = 0.0f;
            if (in_bufs && in_bufs[ch]) {
                for (size_t i = 0; i < frames; ++i)
                    peak = std::max(peak, std::abs(in_bufs[ch][i]));
            }
            float prev = m_input_levels[ch].load(std::memory_order_relaxed);
            float next = (peak > prev) ? peak : prev * decay;
            if (next < 1e-5f) next = 0.0f;
            m_input_levels[ch].store(next, std::memory_order_relaxed);
        }
    }

    // Initialize hardware outputs
    for (uint32_t j = 0; j < num_outs; ++j) {
        if (out_bufs[j]) std::fill(out_bufs[j], out_bufs[j] + frames, 0.f);
    }
    
    // Initialize bus buffers
    for (size_t b = 0; b < m_buses.size() && b < MAX_BUSES_INTERNAL; ++b) {
        std::fill(m_bus_l[b], m_bus_l[b] + frames, 0.f);
        std::fill(m_bus_r[b], m_bus_r[b] + frames, 0.f);
    }

    bool any_solo = false;
    for (size_t t = 0; t < m_tracks.size(); ++t) {
        if (m_tracks[t].solo()) { any_solo = true; break; }
    }

    // Cap to the number of pre-allocated per-track buffers.
    const size_t num_tracks = std::min(m_tracks.size(), MAX_TRACKS_INTERNAL);

    // Pass 1: fire notes and render all tracks. Track buffers (m_track_l/r[t])
    // are independent — parallelised when a thread pool is available.
    // Muted (or non-solo) tracks skip audio rendering to save CPU, but still
    // drain their pending note queue so events don't back up.
    auto process_track = [&](size_t t) {
        if (m_tracks[t].has_pending_notes())
            m_tracks[t].fire_pending_notes(frames);
        bool audible = any_solo ? m_tracks[t].solo() : !m_tracks[t].muted();
        if (audible) {
            m_tracks[t].process(m_track_l[t], m_track_r[t], frames, in_bufs, num_ins);
        } else {
            std::fill(m_track_l[t], m_track_l[t] + frames, 0.f);
            std::fill(m_track_r[t], m_track_r[t] + frames, 0.f);
        }
    };

    if (m_thread_pool && m_thread_pool->size() > 0) {
        m_thread_pool->parallel_for(num_tracks, process_track);
    } else {
        for (size_t t = 0; t < num_tracks; ++t)
            process_track(t);
    }

    // Pass 1b: accumulate rendered track audio into buses (must be serial).
    for (size_t t = 0; t < num_tracks; ++t) {
        bool should_play = true;
        if (any_solo) {
            if (!m_tracks[t].solo()) should_play = false;
        } else {
            if (m_tracks[t].muted()) should_play = false;
        }

        if (should_play) {
            int out_idx = m_tracks[t].output_bus();
            if (out_idx >= 0 && (size_t)out_idx < m_buses.size() && (size_t)out_idx < MAX_BUSES_INTERNAL) {
                for (size_t i = 0; i < frames; ++i) {
                    m_bus_l[out_idx][i] += m_track_l[t][i];
                    m_bus_r[out_idx][i] += m_track_r[t][i];
                }
            } else if (out_idx == MixerBus::ROUTE_MASTER) {
                // To Master output (Hardware 1-2)
                if (num_outs >= 2 && out_bufs[0] && out_bufs[1]) {
                    for (size_t i = 0; i < frames; ++i) {
                        out_bufs[0][i] += m_track_l[t][i];
                        out_bufs[1][i] += m_track_r[t][i];
                    }
                }
            } else if (out_idx <= MixerBus::ROUTE_HW_STEREO_BASE && out_idx > MixerBus::ROUTE_HW_MONO_BASE) {
                int pair = MixerBus::ROUTE_HW_STEREO_BASE - out_idx;
                uint32_t ch_l = pair * 2;
                uint32_t ch_r = pair * 2 + 1;
                if (ch_r < num_outs && out_bufs[ch_l] && out_bufs[ch_r]) {
                    for (size_t i = 0; i < frames; ++i) {
                        out_bufs[ch_l][i] += m_track_l[t][i];
                        out_bufs[ch_r][i] += m_track_r[t][i];
                    }
                }
            } else if (out_idx <= MixerBus::ROUTE_HW_MONO_BASE) {
                uint32_t ch = MixerBus::ROUTE_HW_MONO_BASE - out_idx;
                if (ch < num_outs && out_bufs[ch]) {
                    for (size_t i = 0; i < frames; ++i) {
                        out_bufs[ch][i] += (m_track_l[t][i] + m_track_r[t][i]) * 0.5f;
                    }
                }
            }
        }
    }

    // Pass 2: Buses to other Buses or Hardware
    // We process buses in reverse order to allow simple hierarchical routing (higher index buses to lower index buses)
    // Bus 0 is Master Bus, but it's used as a regular bus in this loop if needed.
    for (int b = (int)m_buses.size() - 1; b >= 0; --b) {
        m_buses[b].process(m_bus_l[b], m_bus_r[b], frames);
        
        int out_idx = m_buses[b].output_bus();
        if (out_idx >= 0 && out_idx < b && out_idx < MAX_BUSES_INTERNAL) {
            // Route to a lower-indexed bus
            for (size_t i = 0; i < frames; ++i) {
                m_bus_l[out_idx][i] += m_bus_l[b][i];
                m_bus_r[out_idx][i] += m_bus_r[b][i];
            }
        } else if (out_idx == MixerBus::ROUTE_MASTER) {
            // Route to Master output (Hardware 1-2)
            if (num_outs >= 2 && out_bufs[0] && out_bufs[1]) {
                for (size_t i = 0; i < frames; ++i) {
                    out_bufs[0][i] += m_bus_l[b][i];
                    out_bufs[1][i] += m_bus_r[b][i];
                }
            }
        } else if (out_idx <= MixerBus::ROUTE_HW_STEREO_BASE && out_idx > MixerBus::ROUTE_HW_MONO_BASE) {
            int pair = MixerBus::ROUTE_HW_STEREO_BASE - out_idx;
            uint32_t ch_l = pair * 2;
            uint32_t ch_r = pair * 2 + 1;
            if (ch_r < num_outs && out_bufs[ch_l] && out_bufs[ch_r]) {
                for (size_t i = 0; i < frames; ++i) {
                    out_bufs[ch_l][i] += m_bus_l[b][i];
                    out_bufs[ch_r][i] += m_bus_r[b][i];
                }
            }
        } else if (out_idx <= MixerBus::ROUTE_HW_MONO_BASE) {
            uint32_t ch = MixerBus::ROUTE_HW_MONO_BASE - out_idx;
            if (ch < num_outs && out_bufs[ch]) {
                for (size_t i = 0; i < frames; ++i) {
                    out_bufs[ch][i] += (m_bus_l[b][i] + m_bus_r[b][i]) * 0.5f;
                }
            }
        } else if (out_idx >= b) {
            // Potential feedback loop, route to master instead or just drop
            if (num_outs >= 2 && out_bufs[0] && out_bufs[1]) {
                for (size_t i = 0; i < frames; ++i) {
                    out_bufs[0][i] += m_bus_l[b][i];
                    out_bufs[1][i] += m_bus_r[b][i];
                }
            }
        }
    }

    // Standalone preview voice (bypasses track/DSP)
    {
        std::unique_lock<std::mutex> lock(m_preview_mutex, std::try_to_lock);
        if (lock.owns_lock()) {
            if (m_preview_voice && m_preview_voice->active()) {
                float pv_l[MAX_BLOCK] = {}, pv_r[MAX_BLOCK] = {};
                m_preview_voice->process(pv_l, pv_r, frames);
                m_preview_playback_pos.store((int64_t)m_preview_voice->position());
                if (num_outs >= 2 && out_bufs[0] && out_bufs[1]) {
                    for (size_t i = 0; i < frames; ++i) {
                        out_bufs[0][i] += pv_l[i];
                        out_bufs[1][i] += pv_r[i];
                    }
                }
            } else if (m_preview_voice && !m_preview_voice->active()) {
                m_preview_playback_pos.store(-1);
            } else if (m_preview_via_track >= 0 && m_preview_via_track < (int)m_tracks.size()) {
                auto* inst = m_tracks[m_preview_via_track].instrument();
                if (inst && inst->type() == InstrumentType::Sampler) {
                    double pos = static_cast<SampleInstrument*>(inst)->voice_position();
                    m_preview_playback_pos.store(pos >= 0 ? (int64_t)pos : -1);
                }
            }
        }
    }
}

void Engine::render_block(float* out_l, float* out_r, size_t frames, const float* const* in_bufs) {
    float* out_bufs[2] = { out_l, out_r };
    render_block_multi(out_bufs, 2, frames, in_bufs);
}

void Engine::handle_midi(uint8_t* data, size_t size) {
    if (size < 3) return;
    MidiMessage msg; msg.status = data[0]; msg.data1 = data[1]; msg.data2 = data[2];
    m_midi_queue.push(msg);
}

void Engine::set_instrument_type(size_t index, InstrumentType type) {
    if (index >= m_instruments.size()) return;
    if (m_instruments[index]->type() == type) return;
    std::string name = m_instruments[index]->name();
    std::unique_ptr<Instrument> new_inst = make_instrument_for_type(
        this, type, m_sample_rate, m_backend ? m_backend->buffer_size() : 0);
    new_inst->set_name(name); new_inst->set_type(type);
    for (auto& track : m_tracks) if (track.instrument() == m_instruments[index].get()) track.set_instrument(new_inst.get());
    m_instruments[index] = std::move(new_inst);
}

size_t Engine::add_track_with_instrument(InstrumentType type, const std::string& base_name) {
    std::string name = base_name.empty() ? "New Track" : base_name;
    auto inst = make_instrument_for_type(this, type, m_sample_rate,
                                        m_backend ? m_backend->buffer_size() : 0);
    inst->set_type(type);
    inst->set_name(name);

    add_instrument(std::move(inst));
    size_t inst_index = m_instruments.size() - 1;
    add_track();
    size_t track_index = m_tracks.size() - 1;
    m_tracks[track_index].set_instrument(m_instruments[inst_index].get());
    m_tracks[track_index].set_name(name);
    mark_dirty();
    return track_index;
}

bool Engine::render_track_audio_to_sample(size_t track_index, SampleData& out, std::string* error) {
    if (track_index >= m_tracks.size()) {
        if (error) *error = "Invalid source track.";
        return false;
    }
    if (m_order.empty()) {
        if (error) *error = "The song has no order list to convert.";
        return false;
    }

    bool was_playing = transport().is_playing();
    size_t old_order_pos = m_order_pos.load();
    size_t old_row = m_current_row;
    size_t old_tick = m_current_tick;
    bool old_loop = transport().m_loop_pattern.load();
    size_t old_order_start = m_order_start.load();
    size_t old_order_end = m_order_end.load();

    std::vector<bool> old_mute(m_tracks.size(), false);
    std::vector<bool> old_solo(m_tracks.size(), false);
    for (size_t t = 0; t < m_tracks.size(); ++t) {
        old_mute[t] = m_tracks[t].muted();
        old_solo[t] = m_tracks[t].solo();
        m_tracks[t].set_solo(false);
    }
    m_tracks[track_index].set_mute(false);

    auto restore_state = [&]() {
        stop();
        m_order_start.store(old_order_start);
        m_order_end.store(old_order_end);
        m_order_pos.store(old_order_pos);
        if (!m_order.empty() && old_order_pos < m_order.size()) set_active_pattern(m_order[old_order_pos]);
        m_current_row = old_row;
        m_current_tick = (int)old_tick;
        transport().set_loop(old_loop);
        for (size_t t = 0; t < m_tracks.size() && t < old_mute.size(); ++t) {
            m_tracks[t].set_mute(old_mute[t]);
            m_tracks[t].set_solo(old_solo[t]);
        }
        if (was_playing) start();
    };

    stop();
    m_order_start.store(0);
    m_order_end.store(0);
    m_order_pos.store(0);
    set_active_pattern(m_order[0]);
    m_current_row = 0;
    m_current_tick = 0;
    m_samples_until_next_tick = 0;
    transport().set_loop(false);

    const size_t total_frames = total_song_samples();
    out.left.clear();
    out.right.clear();
    out.sample_rate = (int)m_sample_rate;

    if (total_frames == 0) {
        restore_state();
        if (error) *error = "The song is empty.";
        return false;
    }

    const size_t block_size = 512;
    float bl[block_size], br[block_size];
    size_t rendered = 0;
    transport().play();

    while (rendered < total_frames && transport().is_playing()) {
        size_t to_render = std::min(block_size, total_frames - rendered);
        process_block(bl, br, to_render, nullptr);
        for (size_t i = 0; i < to_render; ++i) {
            out.left.push_back(m_track_l[track_index][i]);
            out.right.push_back(m_track_r[track_index][i]);
        }
        rendered += to_render;
        if (m_order_pos.load() >= m_order.size() ||
            (m_order_pos.load() == m_order.size() - 1 && m_current_row >= pattern().row_count())) {
            break;
        }
    }

    restore_state();

    if (out.left.empty()) {
        if (error) *error = "The source track rendered no audio.";
        return false;
    }
    return true;
}

bool Engine::convert_sampler_track_to_notation_track(size_t source_track, InstrumentType dest_type,
                                                     const TrackConversionOptions& options,
                                                     size_t* new_track_index,
                                                     std::string* error) {
    if (source_track >= m_tracks.size()) {
        if (error) *error = "Invalid source track.";
        return false;
    }
    if (!is_notation_instrument_type(dest_type)) {
        if (error) *error = "Destination type must be SoundFont, SFZ, or Plugin.";
        return false;
    }

    auto& src_track = m_tracks[source_track];
    auto* sampler = dynamic_cast<SampleInstrument*>(src_track.instrument());
    if (!sampler || sampler->sample_count() == 0) {
        if (error) *error = "Source track must use a Sampler instrument with audio loaded.";
        return false;
    }

    bool has_audio = false;
    for (size_t i = 0; i < sampler->sample_count(); ++i) {
        const auto& sample = sampler->get_sample(i);
        if (sample.data && !sample.data->left.empty()) {
            has_audio = true;
            break;
        }
    }
    if (!has_audio) {
        if (error) *error = "The sampler instrument has no audio to convert.";
        return false;
    }

    SampleData rendered;
    if (!render_track_audio_to_sample(source_track, rendered, error))
        return false;

    std::vector<float> mono(rendered.left.size(), 0.0f);
    float global_peak = 0.0f;
    for (size_t i = 0; i < rendered.left.size(); ++i) {
        float s = rendered.left[i];
        if (!rendered.right.empty() && i < rendered.right.size())
            s = 0.5f * (s + rendered.right[i]);
        mono[i] = s;
        global_peak = std::max(global_peak, std::fabs(s));
    }

    if (global_peak < 1e-4f) {
        if (error) *error = "The source track is effectively silent.";
        return false;
    }

    OnsetDetector onset_detector(options.onset_threshold, std::max(30.0f, options.min_note_ms * 0.5f));
    auto onsets = onset_detector.detect(rendered);

    std::vector<size_t> boundaries;
    boundaries.reserve(onsets.size() + 2);
    boundaries.push_back(0);
    for (const auto& onset : onsets) {
        if (onset.sample_pos > 0 && (size_t)onset.sample_pos < mono.size())
            boundaries.push_back((size_t)onset.sample_pos);
    }
    if (boundaries.back() != mono.size())
        boundaries.push_back(mono.size());
    std::sort(boundaries.begin(), boundaries.end());
    boundaries.erase(std::unique(boundaries.begin(), boundaries.end()), boundaries.end());

    const float silence_threshold = std::max(0.005f, global_peak * 0.04f);
    const size_t min_note_samples = std::max<size_t>(1, (size_t)((options.min_note_ms / 1000.0f) * rendered.sample_rate));
    PitchDetector pitch_detector;

    struct DetectedNote {
        size_t start_sample = 0;
        size_t end_sample = 0;
        uint8_t note = 0;
        uint8_t velocity = 100;
    };
    std::vector<DetectedNote> detected_notes;

    for (size_t i = 0; i + 1 < boundaries.size(); ++i) {
        size_t seg_start = boundaries[i];
        size_t seg_end = boundaries[i + 1];
        if (seg_end <= seg_start)
            continue;

        while (seg_start < seg_end && std::fabs(mono[seg_start]) < silence_threshold) ++seg_start;
        while (seg_end > seg_start && std::fabs(mono[seg_end - 1]) < silence_threshold) --seg_end;
        if (seg_end <= seg_start || seg_end - seg_start < min_note_samples)
            continue;

        float sum_sq = 0.0f;
        float peak = 0.0f;
        for (size_t s = seg_start; s < seg_end; ++s) {
            float v = mono[s];
            sum_sq += v * v;
            peak = std::max(peak, std::fabs(v));
        }
        float rms = std::sqrt(sum_sq / (float)(seg_end - seg_start));
        if (rms < options.min_note_rms || peak < silence_threshold)
            continue;

        auto pitch = pitch_detector.estimate_midi_note(mono, rendered.sample_rate, seg_start, seg_end);
        if (!pitch.valid)
            continue;

        uint8_t velocity = (uint8_t)std::max(20, std::min(127, (int)std::lround(std::max(rms, peak * 0.7f) * 160.0f)));
        detected_notes.push_back({seg_start, seg_end, pitch.midi_note, velocity});
    }

    if (detected_notes.empty()) {
        if (error) *error = "No confident pitched notes were detected on the source track.";
        return false;
    }

    const double samples_per_row = m_timing.samples_per_row();
    if (samples_per_row <= 0.0) {
        if (error) *error = "Invalid timing state for note conversion.";
        return false;
    }

    size_t total_rows = 0;
    for (size_t pat_idx : m_order) {
        if (pat_idx < m_patterns.size())
            total_rows += m_patterns[pat_idx]->row_count();
    }
    if (total_rows == 0) {
        if (error) *error = "The song has no pattern rows to write notes into.";
        return false;
    }

    struct NotePlacement {
        size_t start_row = 0;
        size_t end_row = 0;
        size_t column = 0;
        uint8_t note = 0;
        uint8_t velocity = 100;
    };
    std::vector<NotePlacement> placements;
    std::vector<size_t> column_busy_until;

    for (const auto& note : detected_notes) {
        size_t start_row = (size_t)std::llround((double)note.start_sample / samples_per_row);
        size_t end_row = (size_t)std::ceil((double)note.end_sample / samples_per_row);
        if (end_row <= start_row) end_row = start_row + 1;
        if (start_row >= total_rows)
            continue;
        end_row = std::min(end_row, total_rows);

        size_t column = 0;
        while (column < column_busy_until.size() && start_row < column_busy_until[column]) ++column;
        if (column == column_busy_until.size())
            column_busy_until.push_back(0);
        if (column >= MAX_COLS)
            continue;

        column_busy_until[column] = end_row;
        placements.push_back({start_row, end_row, column, note.note, note.velocity});
    }

    if (placements.empty()) {
        if (error) *error = "Detected notes could not be placed into tracker rows.";
        return false;
    }

    std::string base_name = src_track.name().empty() ? "Notation Track" : (src_track.name() + " Notation");
    std::string inst_name = src_track.name().empty() ? "Notes" : (src_track.name() + " Notes");
    size_t dest_track = add_track_with_instrument(dest_type, base_name);
    Track& dst_track = m_tracks[dest_track];
    dst_track.set_name(base_name);
    dst_track.instrument()->set_name(inst_name);
    dst_track.set_notation(options.notation);
    dst_track.set_output_bus(src_track.output_bus());

    size_t max_columns = 1;
    for (const auto& placement : placements)
        max_columns = std::max(max_columns, placement.column + 1);
    for (auto& pat : m_patterns)
        pat->set_column_count(dest_track, max_columns);

    auto set_event_at_row = [&](size_t global_row, size_t column, uint8_t note_value, uint8_t velocity_value) -> bool {
        size_t row_cursor = global_row;
        for (size_t order_idx = 0; order_idx < m_order.size(); ++order_idx) {
            size_t pat_idx = m_order[order_idx];
            if (pat_idx >= m_patterns.size())
                continue;
            Pattern& pat = *m_patterns[pat_idx];
            if (row_cursor < pat.row_count()) {
                auto& ev = pat.event(dest_track, row_cursor, column);
                ev.note = note_value;
                if (note_value != 254) {
                    ev.volume = velocity_value;
                    ev.sample_idx = 0;
                }
                return true;
            }
            row_cursor -= pat.row_count();
        }
        return false;
    };

    std::sort(placements.begin(), placements.end(), [](const NotePlacement& a, const NotePlacement& b) {
        if (a.column != b.column) return a.column < b.column;
        return a.start_row < b.start_row;
    });

    for (size_t i = 0; i < placements.size(); ++i) {
        const auto& placement = placements[i];
        set_event_at_row(placement.start_row, placement.column, placement.note, placement.velocity);

        bool has_next_same_column = false;
        if (i + 1 < placements.size() && placements[i + 1].column == placement.column &&
            placements[i + 1].start_row == placement.end_row) {
            has_next_same_column = true;
        }
        if (!has_next_same_column && placement.end_row < total_rows) {
            set_event_at_row(placement.end_row, placement.column, 254, 255);
        }
    }

    mark_dirty();
    if (new_track_index) *new_track_index = dest_track;
    return true;
}

void Engine::add_track() { 
    m_tracks.emplace_back(); 
    for (auto& pat : m_patterns) {
        pat->resize_tracks(m_tracks.size());
    }
    mark_dirty();
}
void Engine::remove_track(size_t index) {
    if (index >= m_tracks.size()) return;
    Instrument* orphan = m_tracks[index].instrument();
    m_tracks.erase(m_tracks.begin() + index);
    for (auto& pat : m_patterns) {
        if (pat) pat->remove_track(index);
    }
    remove_instrument_if_unused(orphan);
    mark_dirty();
}
void Engine::remove_instrument_if_unused(Instrument* inst) {
    if (!inst) return;
    for (auto& track : m_tracks) {
        if (track.instrument() == inst) return; // still referenced: keep it
    }
    int idx = get_instrument_index(inst);
    if (idx >= 0) m_instruments.erase(m_instruments.begin() + idx);
}
bool Engine::join_track(size_t src, size_t dst, std::string* error) {
    if (src >= m_tracks.size() || dst >= m_tracks.size() || src == dst ||
        (dst + 1 != src && dst != src + 1)) {
        if (error) *error = "Join needs a track with a previous or next neighbour.";
        return false;
    }
    // Columns are appended when joining to the previous track and prepended
    // when joining to the next track, preserving the left-to-right order.
    const bool prepend = (dst > src);

    // Validation pass: bail out before touching anything when any pattern
    // would exceed the per-track column limit.
    for (size_t p = 0; p < m_patterns.size(); ++p) {
        const Pattern* pat = m_patterns[p].get();
        if (!pat) continue;
        if (src >= pat->track_count() || dst >= pat->track_count()) {
            if (error) *error = "Track data is missing in pattern " + std::to_string(p + 1) + ".";
            return false;
        }
        if (pat->column_count(dst) + pat->column_count(src) > MAX_COLS) {
            if (error) *error = "Join would exceed the 16 subtrack limit in pattern " +
                                std::to_string(p + 1) + ".";
            return false;
        }
    }

    for (auto& pat_ptr : m_patterns) {
        if (!pat_ptr) continue;
        Pattern& pat = *pat_ptr;
        const size_t dst_cols = pat.column_count(dst);
        const size_t src_cols = pat.column_count(src);
        const size_t rows = pat.row_count();

        for (size_t r = 0; r < rows; ++r) {
            // Track-row effects live in the column-0 event; remember both so
            // the merged track keeps the target's effects (falling back to
            // the source's when the target row has none).
            const TrackEvent dst_fx = pat.event(dst, r, 0);
            const TrackEvent src_fx = pat.event(src, r, 0);

            if (prepend) {
                for (size_t c = dst_cols; c > 0; --c) {
                    pat.event(dst, r, c + src_cols - 1) = pat.event(dst, r, c - 1);
                }
                for (size_t c = 0; c < src_cols; ++c) {
                    pat.event(dst, r, c) = pat.event(src, r, c);
                }
            } else {
                for (size_t c = 0; c < src_cols; ++c) {
                    pat.event(dst, r, dst_cols + c) = pat.event(src, r, c);
                }
            }

            const bool keep_dst_fx = (dst_fx.effect1 != 0 || dst_fx.effect2 != 0) ||
                                 (src_fx.effect1 == 0 && src_fx.effect2 == 0);
            const TrackEvent& fx = keep_dst_fx ? dst_fx : src_fx;
            TrackEvent& merged = pat.event(dst, r, 0);
            merged.effect1 = fx.effect1;
            merged.param1 = fx.param1;
            merged.effect2 = fx.effect2;
            merged.param2 = fx.param2;
        }
        pat.set_column_count(dst, dst_cols + src_cols);
    }

    // The merged notes play through the target track: hand over the source
    // instrument when the target has none, so joined notes stay audible
    // instead of going silent. Afterwards remove_track() garbage-collects
    // the source instrument when nothing references it anymore.
    if (!m_tracks[dst].instrument() && m_tracks[src].instrument()) {
        m_tracks[dst].set_instrument(m_tracks[src].instrument());
    }

    remove_track(src);
    return true;
}
void Engine::move_track(size_t from, size_t to) {
    if (from < m_tracks.size() && to < m_tracks.size()) { std::swap(m_tracks[from], m_tracks[to]); mark_dirty(); }
}
size_t Engine::bus_count() const { return m_buses.size(); }
MixerBus& Engine::bus(size_t index) { return m_buses[index]; }
const MixerBus& Engine::bus(size_t index) const { return m_buses[index]; }
void Engine::add_bus() { m_buses.emplace_back(); mark_dirty(); }
void Engine::remove_bus(size_t index) { 
    // Prevent removal of master bus (index 0)
    if (index > 0 && index < m_buses.size()) {
        m_buses.erase(m_buses.begin() + index);
        mark_dirty();
    }
}
void Engine::move_bus(size_t from, size_t to) {
    // Prevent moving master bus (index 0)
    if (from > 0 && to > 0 && from < m_buses.size() && to < m_buses.size()) {
        std::swap(m_buses[from], m_buses[to]);
    }
}

size_t Engine::track_count() const { return m_tracks.size(); }
Track& Engine::track(size_t index) { return m_tracks[index]; }
const Track& Engine::track(size_t index) const { return m_tracks[index]; }

size_t Engine::track_columns(size_t track) const {
    if (m_patterns.empty() || track >= m_tracks.size()) return 1;
    return pattern(m_active_pattern.load()).column_count(track);
}

void Engine::set_track_columns(size_t track, size_t cols) {
    if (cols < 1) cols = 1;
    if (cols > MAX_COLS) cols = MAX_COLS;
    for (auto& p : m_patterns) p->set_column_count(track, cols);
}

void Engine::sync_track_columns() {
    for (size_t t = 0; t < m_tracks.size(); ++t) {
        size_t cols = 1;
        for (auto& p : m_patterns)
            cols = std::max(cols, p->column_count(t));
        for (auto& p : m_patterns) p->set_column_count(t, cols);
    }
}

void Engine::add_instrument() { m_instruments.push_back(std::make_unique<NoneInstrument>()); mark_dirty(); }
void Engine::add_instrument(::std::unique_ptr<disgrace_ns::Instrument> inst) {
    // Instruments that render through a helper process need the backend
    // period; set it here as well so every construction path (project load,
    // XRNS import, ...) gets it without having to remember.
    if (inst) inst->set_block_size(m_backend ? m_backend->buffer_size() : 0);
    m_instruments.push_back(std::move(inst));
    mark_dirty();
}
void Engine::remove_instrument(size_t index) { if (index < m_instruments.size()) { m_instruments.erase(m_instruments.begin() + index); mark_dirty(); } }
Instrument& Engine::instrument(size_t index) { return *m_instruments[index]; }
const Instrument& Engine::instrument(size_t index) const { return *m_instruments[index]; }
size_t Engine::instrument_count() const { return m_instruments.size(); }
int Engine::get_instrument_index(const Instrument* inst) const {
    for (size_t i = 0; i < m_instruments.size(); ++i) if (m_instruments[i].get() == inst) return (int)i;
    return -1;
}

size_t Engine::current_row() const { return m_current_row.load(std::memory_order_relaxed); }
void Engine::set_active_pattern(size_t index) { if (index < m_patterns.size()) m_active_pattern.store(index); }
size_t Engine::active_pattern() const { return m_active_pattern.load(); }
Pattern& Engine::pattern() { return *m_patterns[m_active_pattern.load()]; }
Pattern& Engine::pattern(size_t index) { return *m_patterns[index]; }
const Pattern& Engine::pattern(size_t index) const { return *m_patterns[index]; }
size_t Engine::pattern_count() const { return m_patterns.size(); }

size_t Engine::create_pattern() {
    size_t rows = 64;
    size_t src = m_active_pattern.load();
    if (!m_patterns.empty()) rows = pattern().row_count();
    m_patterns.push_back(std::make_unique<Pattern>(rows, m_tracks.size()));
    Pattern& p = *m_patterns.back();
    // Subtrack counts are global per track: inherit them from the
    // previously active pattern instead of resetting to one column.
    if (src < m_patterns.size() - 1) {
        for (size_t i = 0; i < m_tracks.size(); ++i) {
            p.set_column_count(i, m_patterns[src]->column_count(i));
        }
    }
    return m_patterns.size() - 1;
}

size_t Engine::copy_pattern(size_t index) {
    if (index >= m_patterns.size()) return create_pattern();
    m_patterns.push_back(std::make_unique<Pattern>(*m_patterns[index]));
    return m_patterns.size() - 1;
}

void Engine::resize_pattern(size_t index, size_t new_rows) {
    // Apply directly instead of routing through m_cmd_queue. Draining the
    // queue here made the GUI a second consumer of a single-consumer ring
    // buffer (the audio thread is the other), so Play/Stop commands could be
    // popped twice or executed out of order — leaving the transport in the
    // wrong state. Pattern row counts are a plain size_t and the sample data
    // is not reallocated, so applying this on the GUI thread is safe.
    if (index >= m_patterns.size()) return;
    m_patterns[index]->resize_rows(new_rows);
    if (m_active_pattern.load() == index &&
        m_current_row.load() >= m_patterns[index]->row_count())
        m_current_row = 0;
}

void Engine::process_commands() {
    EngineCommand cmd;
    while (m_cmd_queue.pop(cmd)) {
        switch (cmd.type) {
            case EngineCommandType::Play: transport().play(); break;
            case EngineCommandType::Stop: transport().stop(); break;
            case EngineCommandType::SetTempo: m_timing.set_bpm((int)cmd.value); break;
            case EngineCommandType::PlayPattern:
                m_current_row = 0;
                m_current_tick = 0;
                transport().set_loop(true);
                // No auto_seek() here: at row 0 the backward scan is a proven
                // no-op, and process_commands() runs in the RT thread where
                // the O(tracks*cols*rows) scan + note_on burst doesn't belong.
                transport().play();
                break;
            case EngineCommandType::ResizePattern:
                if (cmd.index < m_patterns.size()) {
                    m_patterns[cmd.index]->resize_rows((size_t)cmd.value);
                    if (m_active_pattern.load() == cmd.index) {
                        if (m_current_row >= m_patterns[cmd.index]->row_count()) {
                            m_current_row = 0;
                        }
                    }
                }
                break;
        }
    }
}

std::vector<size_t> Engine::order_list() const {
    return m_order;
}
void Engine::set_order(const std::vector<size_t>& o) {
    m_order = o;
    mark_dirty();
}
size_t Engine::add_pattern_to_order() { 
    size_t new_pat = create_pattern();
    m_order.push_back(new_pat);
    mark_dirty();
    return m_order.size() - 1; 
}
void Engine::remove_pattern_from_order(size_t pos) { if (pos < m_order.size()) { m_order.erase(m_order.begin() + pos); mark_dirty(); } }
size_t Engine::copy_pattern_in_order(size_t pos) {
    if (pos < m_order.size()) { 
        size_t new_pat = copy_pattern(m_order[pos]);
        m_order.insert(m_order.begin() + pos + 1, new_pat); 
        return pos + 1; 
    }
    return pos;
}

double Engine::tempo() const { return m_timing.tempo(); }
void Engine::set_tempo(double bpm) { m_timing.set_bpm((int)bpm); mark_dirty(); }
uint32_t Engine::lpb() const { return m_timing.lpb(); }
void Engine::set_lpb(uint32_t l) { m_timing.set_lpb(l); mark_dirty(); }

void Engine::toggle_metronome() { m_metronome_enabled = !m_metronome_enabled; }
void Engine::set_metronome_enabled(bool e) { m_metronome_enabled = e; }
void Engine::enable_record(bool e) { m_record_enabled = e; }
TransportState Engine::transport_state() const { return transport().state(); }
size_t Engine::current_order_pos() const { return m_order_pos.load(); }
void Engine::set_loop(bool e) { transport().set_loop(e); }

void Engine::set_current_instrument(int index) {
    m_focused_instrument.store(index);
}

void Engine::set_record_track(size_t t) {
    if (m_tracks.empty()) {
        m_record_track.store(0, std::memory_order_relaxed);
        return;
    }
    m_record_track.store(std::min(t, m_tracks.size() - 1), std::memory_order_relaxed);
}

int Engine::find_track_for_instrument(size_t inst_index) const {
    if (inst_index >= m_instruments.size()) return -1;
    Instrument* target = m_instruments[inst_index].get();
    for (size_t i = 0; i < m_tracks.size(); ++i) {
        if (m_tracks[i].instrument() == target) return (int)i;
    }
    return -1;
}

void Engine::set_master_gain(float g) { m_master.set_gain(g); }
float Engine::master_gain() const { return m_master.gain(); }
float Engine::master_meter_l() const { return m_master.meter_l(); }
float Engine::master_meter_r() const { return m_master.meter_r(); }

float Engine::input_level(uint32_t ch) const {
    if (ch < MAX_INS) return m_input_levels[ch].load(std::memory_order_relaxed);
    return 0.0f;
}
Transport& Engine::transport() { return *m_transport; }
const Transport& Engine::transport() const { return *m_transport; }

size_t Engine::total_song_samples() const { 
    size_t total_rows = 0;
    for (uint8_t pat_idx : m_order) {
        if (pat_idx < m_patterns.size()) {
            total_rows += m_patterns[pat_idx]->row_count();
        }
    }
    // BPM/Speed might change during playback, but this is a base estimate
    return total_rows * m_timing.samples_per_row(); 
}

bool Engine::render_to_wav(const std::string& path, const ExportOptions& opts) {
    if (m_order.empty()) return false;

    // Save current state
    bool was_playing = transport().is_playing();
    size_t old_order_pos = m_order_pos.load();
    size_t old_row = m_current_row;
    size_t old_tick = m_current_tick;
    bool old_loop = transport().m_loop_pattern.load();
    uint32_t old_sr = m_sample_rate;
    size_t old_order_start = m_order_start.load();
    size_t old_order_end   = m_order_end.load();

    m_is_exporting.store(true);
    m_export_progress.store(0.0f);
    // export_mute is only needed for the realtime path where JACK is active;
    // for offline rendering JACK is stopped, so muting would only zero our own capture buffers.
    m_master.m_export_mute.store(opts.realtime);

    // Prepare for rendering
    stop();
    m_sample_rate = opts.sample_rate;
    m_timing.set_sample_rate(opts.sample_rate);
    for (auto& inst : m_instruments)
        inst->set_sample_rate((double)opts.sample_rate);

    // Export always covers the full song, ignoring any loop range
    m_order_start.store(0);
    m_order_end.store(0); // 0 = "end of order list" sentinel

    m_order_pos.store(0);
    set_active_pattern(m_order[0]);
    m_current_row = 0;
    m_current_tick = 0;
    m_samples_until_next_tick = 0;
    transport().set_loop(false);

    // Estimate length
    size_t total_frames = total_song_samples();
    if (total_frames == 0) {
        m_order_start.store(old_order_start);
        m_order_end.store(old_order_end);
        m_sample_rate = old_sr;
        m_timing.set_sample_rate(old_sr);
        for (auto& inst : m_instruments)
            inst->set_sample_rate((double)old_sr);
        m_order_pos.store(old_order_pos);
        if (old_order_pos < m_order.size()) set_active_pattern(m_order[old_order_pos]);
        m_current_row = old_row;
        m_current_tick = (int)old_tick;
        transport().set_loop(old_loop);
        if (was_playing) start();
        m_is_exporting.store(false);
        m_master.m_export_mute.store(false);
        return false;
    }

    // Buffers for export
    std::vector<float> final_l, final_r;
    std::vector<std::vector<float>> tracks_l, tracks_r;
    
    if (opts.separate_tracks) {
        tracks_l.resize(m_tracks.size());
        tracks_r.resize(m_tracks.size());
    }

    size_t rendered = 0;
    const size_t block_size = 512;
    float bl[block_size], br[block_size];

    transport().play();

    while (rendered < total_frames && transport().is_playing()) {
        size_t to_render = std::min(block_size, total_frames - rendered);
        
        if (opts.realtime) {
            // Realtime export: let JACK drive the audio thread; stop when
            // transport halts (song-end sets it via tick-advance) or when
            // we've recorded at least total_frames samples as a safety cap.
            m_master.m_recorded_l.clear();
            m_master.m_recorded_r.clear();
            m_master.m_recorded_l.resize(total_frames);
            m_master.m_recorded_r.resize(total_frames);
            m_master.m_recorded_write_pos.store(0);
            m_master.m_is_recording.store(true);

            start();
            while (transport().is_playing() &&
                   m_master.m_recorded_write_pos.load() < total_frames) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            m_master.m_is_recording.store(false);
            stop();

            size_t final_recorded = m_master.m_recorded_write_pos.load();
            m_master.m_recorded_l.resize(final_recorded);
            m_master.m_recorded_r.resize(final_recorded);
            final_l = std::move(m_master.m_recorded_l);
            final_r = std::move(m_master.m_recorded_r);
            break;
        }

        process_block(bl, br, to_render, nullptr);
        
        for (size_t i = 0; i < to_render; ++i) {
            final_l.push_back(bl[i]);
            final_r.push_back(br[i]);
        }

        if (opts.separate_tracks) {
            for (size_t t = 0; t < m_tracks.size(); ++t) {
                for (size_t i = 0; i < to_render; ++i) {
                    tracks_l[t].push_back(m_track_l[t][i]);
                    tracks_r[t].push_back(m_track_r[t][i]);
                }
            }
        }

        rendered += to_render;
        m_export_progress.store((float)rendered / (float)total_frames);
        
        if (m_order_pos.load() >= m_order.size() || (m_order_pos.load() == m_order.size()-1 && m_current_row >= pattern().row_count())) {
             break;
        }
    }

    // Save to WAV
    bool success = write_wav(path, final_l, final_r, final_l.size(), opts.sample_rate);

    if (success && opts.separate_tracks) {
        fs::path p(path);
        std::string stem = p.stem().string();
        std::string ext = p.extension().string();
        fs::path parent = p.parent_path();
        
        for (size_t t = 0; t < m_tracks.size(); ++t) {
            std::string tname = track(t).name();
            for (auto& c : tname) { if (!std::isalnum((unsigned char)c) && c != '_') c = '_'; }
            if (tname.empty()) tname = std::to_string(t);
            std::string filename = stem + "_" + tname + ext;
            fs::path track_path = parent / filename;
            write_wav(track_path.string(), tracks_l[t], tracks_r[t], tracks_l[t].size(), opts.sample_rate);
        }
    }

    // Restore state
    stop();
    m_sample_rate = old_sr;
    m_timing.set_sample_rate(old_sr);
    for (auto& inst : m_instruments)
        inst->set_sample_rate((double)old_sr);
    m_order_start.store(old_order_start);
    m_order_end.store(old_order_end);
    m_order_pos.store(old_order_pos);
    set_active_pattern(m_order[old_order_pos]);
    m_current_row = old_row;
    m_current_tick = (int)old_tick;
    transport().set_loop(old_loop);
    if (was_playing) start();

    m_is_exporting.store(false);
    m_master.m_export_mute.store(false);
    m_export_progress.store(1.0f);

    return success;
}
inline float Engine::soft_clip(float x) { const float limit = 0.95f; if (x > limit) return limit; if (x < -limit) return -limit; return x; }
UndoStack& Engine::undo_stack() { return m_undo; }
BlockClipboard& Engine::clipboard() { return m_clipboard; }

void Engine::start_recording_sample(SampleRecordMode mode, uint32_t channel, bool mono) {
    if (m_is_recording_sample.load(std::memory_order_acquire))
        return;

    m_recording_sample_mode.store(mode);
    m_recording_input_channel = channel;
    m_recording_is_mono = mono;
    auto sd = std::make_shared<SampleData>();
    sd->sample_rate = (int)m_sample_rate;
    // Pre-reserve 10 minutes of audio to avoid RT-thread reallocations.
    // 48000 * 60 * 10 = 28.8M samples (~115MB per channel)
    size_t reserve_frames = (size_t)m_sample_rate * 60 * 10;
    sd->left.resize(reserve_frames);
    if (!mono) sd->right.resize(reserve_frames);
    m_recording_sample_data = sd;
    m_recording_synced_active.store(false);
    m_recording_synced_row.store(0);
    m_recording_synced_tick.store(0);
    m_recording_loop_count.store(0);
    m_recording_write_pos.store(0);
    // Publish raw pointer BEFORE setting the recording flag so the RT thread
    // always sees a valid pointer when m_is_recording_sample is true.
    m_recording_sample_ptr.store(sd.get(), std::memory_order_release);
    m_is_recording_sample.store(true, std::memory_order_release);
    if (mode == SampleRecordMode::Synced && !is_playing())
        play_pattern();
}

void Engine::stop_recording_sample() {
    // Clear the flag first so the RT thread stops appending.
    m_is_recording_sample.store(false, std::memory_order_release);
    m_recording_synced_active.store(false);
    
    // Resize the vectors to the actual recorded number of samples.
    size_t recorded = m_recording_write_pos.load(std::memory_order_acquire);
    if (m_recording_sample_data) {
        m_recording_sample_data->left.resize(recorded);
        if (!m_recording_is_mono) {
            m_recording_sample_data->right.resize(recorded);
        }
    }
    
    // Null the raw pointer after stopping so there's no dangling access.
    m_recording_sample_ptr.store(nullptr, std::memory_order_release);
}

bool Engine::write_wav(const std::string& path, const std::vector<float>& l, const std::vector<float>& r, size_t frames, uint32_t sample_rate) {
    std::ofstream f(path, std::ios::binary);
    if (!f.is_open()) return false;

    struct {
        char chunkID[4]; uint32_t chunkSize; char format[4];
        char subchunk1ID[4]; uint32_t subchunk1Size; uint16_t audioFormat;
        uint16_t numChannels; uint32_t sampleRate; uint32_t byteRate;
        uint16_t blockAlign; uint16_t bitsPerSample;
        char subchunk2ID[4]; uint32_t subchunk2Size;
    } h;
    
    memcpy(h.chunkID, "RIFF", 4);
    h.chunkSize = 36 + (uint32_t)(frames * 2 * 2);
    memcpy(h.format, "WAVE", 4);
    memcpy(h.subchunk1ID, "fmt ", 4);
    h.subchunk1Size = 16; h.audioFormat = 1; h.numChannels = 2;
    h.sampleRate = sample_rate; h.byteRate = sample_rate * 2 * 2;
    h.blockAlign = 4; h.bitsPerSample = 16;
    memcpy(h.subchunk2ID, "data", 4);
    h.subchunk2Size = (uint32_t)(frames * 2 * 2);

    f.write(reinterpret_cast<char*>(&h), sizeof(h));

    for (size_t i = 0; i < frames; ++i) {
        float sl_f = std::max(-1.f, std::min(1.f, l[i]));
        float sr_f = std::max(-1.f, std::min(1.f, r[i]));
        int16_t sl = static_cast<int16_t>(sl_f * 32767.f);
        int16_t sr = static_cast<int16_t>(sr_f * 32767.f);
        f.write(reinterpret_cast<char*>(&sl), 2);
        f.write(reinterpret_cast<char*>(&sr), 2);
    }
    return true;
}

double Engine::get_current_time_seconds() const {
    // Always report the absolute song position, counted from the first order
    // entry. The loop flag only controls whether playback advances to the next
    // order entry; it must not make the clock restart from the beginning of
    // the current pattern.
    size_t total_rows = 0;
    const size_t order_pos = m_order_pos.load();
    for (size_t i = 0; i < order_pos && i < m_order.size(); ++i) {
        size_t pat_idx = m_order[i];
        if (pat_idx < m_patterns.size()) {
            total_rows += m_patterns[pat_idx]->row_count();
        }
    }
    total_rows += m_current_row;
    
    double samples = (double)total_rows * m_timing.samples_per_row();
    samples += (double)m_current_tick * m_timing.samples_per_tick();

    // Add sub-tick progress if playing. m_samples_until_next_tick is owned by
    // the RT thread: if it is ever stale, torn or out of range, ignore it
    // instead of converting the clock into a huge negative time (the transport
    // bar used to show e.g. "-2147483648:-418293516410639.688").
    if (transport().is_playing()) {
        const double tick = (double)m_timing.samples_per_tick();
        const double remaining = (double)m_samples_until_next_tick;
        if (remaining <= tick)
            samples += tick - remaining;
    }

    const double seconds = samples / (double)m_sample_rate;
    // Also maps NaN to 0 so the clock never renders garbage.
    return seconds > 0.0 ? seconds : 0.0;
}

double Engine::get_time_at_row(size_t row) const {
    size_t total_rows = 0;

    // The tracker cursor can be left beyond the end of the active pattern
    // (e.g. after the pattern length was shortened), and a negative cursor row
    // arrives here as a huge size_t. Clamp to the pattern so the clock cannot
    // show a nonsensical duration.
    if (!m_patterns.empty()) {
        const size_t rows = m_patterns[m_active_pattern.load()]->row_count();
        if (rows > 0 && row >= rows)
            row = rows - 1;
        else if (rows == 0)
            row = 0;
    }
    
    // Use edit order pos for calculation when not playing
    size_t edit_pos = m_edit_order_pos.load();
    for (size_t i = 0; i < edit_pos && i < m_order.size(); ++i) {
        size_t pat_idx = m_order[i];
        if (pat_idx < m_patterns.size()) {
            total_rows += m_patterns[pat_idx]->row_count();
        }
    }
    total_rows += row;
    
    double samples = (double)total_rows * m_timing.samples_per_row();
    const double seconds = samples / (double)m_sample_rate;
    return seconds > 0.0 ? seconds : 0.0;
}

} // namespace disgrace_ns

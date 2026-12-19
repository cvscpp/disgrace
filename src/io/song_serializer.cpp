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

#include "song_serializer.h"
#include "../core/engine.h"
#include "../sequencer/sequencer.h"
#include "../sequencer/pattern.h"
#include "../mixer/track.h"
#include "../instrument/sample_instrument.h"
#include "../instrument/soundfont_instrument.h"
#include "../instrument/sfz_instrument.h"
#include "../instrument/xrni_instrument.h"
#include "../instrument/midi_instrument.h"
#include "../instrument/voice_instrument.h"
#include "../instrument/dssi_instrument.h"
#include "../instrument/lv2_instrument.h"
#include "audio_file.h"

#include <fstream>
#include <iostream>
#include <filesystem>
#include <nlohmann/json.hpp>

using json = nlohmann::json;
namespace fs = std::filesystem;

namespace disgrace_ns
{

    bool SongSerializer::save(const Engine& engine, const ::std::string& folder)
    {
        fs::path base_path(folder);
        if (!fs::exists(base_path)) {
            fs::create_directories(base_path);
        }

        fs::path samples_dir = base_path / "samples";
        fs::path soundfonts_dir = base_path / "soundfonts";
        fs::create_directories(samples_dir);
        fs::create_directories(soundfonts_dir);

        json j;
        j["tempo"] = engine.tempo();
        j["lpb"]   = engine.lpb();
        j["order"] = engine.order_list();
        j["sample_rate"] = engine.project_sample_rate();

        json jmeta;
        jmeta["title"]  = engine.project_title();
        jmeta["artist"] = engine.project_artist();
        jmeta["album"]  = engine.project_album();
        jmeta["year"]   = engine.project_year();
        j["metadata"] = jmeta;

        json jmaster;
        jmaster["gain"] = engine.master_gain();
        jmaster["pan"] = engine.m_master.pan();
        jmaster["muted"] = engine.m_master.muted();
        json jmaster_chain;
        engine.m_master.chain().to_json(&jmaster_chain);
        jmaster["chain"] = jmaster_chain;
        jmaster["filter"] = engine.m_master.mastering_filter().get_state();
        jmaster["styles"] = engine.m_master.mastering_styles().get_state();
        jmaster["reference_matcher"] = engine.m_master.reference_matcher().get_state();
        j["master"] = jmaster;

        j["instruments"] = json::array();
        for (size_t i = 0; i < engine.instrument_count(); ++i) {
            const Instrument& inst = engine.instrument(i);
            json jinst;
            jinst["name"] = inst.name();
            jinst["type"] = (int)inst.type();

            if (inst.type() == InstrumentType::Sampler) {
                const auto& sampler = static_cast<const SampleInstrument&>(inst);
                jinst["selected_sample"] = sampler.selected_sample();
                jinst["volume"] = sampler.volume();
                json jsamples = json::array();
                for (size_t s = 0; s < sampler.sample_count(); ++s) {
                    const auto& sample = sampler.get_sample(s);
                    std::string sample_filename = "inst_" + std::to_string(i) + "_s" + std::to_string(s) + ".wav";
                    fs::path sample_path = samples_dir / sample_filename;
                    
                    if (sample.data) {
                        AudioFile::save_wav(sample_path.string(), sample.data->left, sample.data->right, sample.data->sample_rate);
                        json js;
                        js["name"] = sample.name;
                        js["file"] = "samples/" + sample_filename;
                        js["root"] = sample.root_note;
                        js["transpose_cents"] = sample.transpose_cents;
                        jsamples.push_back(js);
                    }
                }
                jinst["samples"] = jsamples;
            } else if (inst.type() == InstrumentType::SoundFont) {
                const auto& sf = static_cast<const SoundFontInstrument&>(inst);
                if (!sf.path().empty()) {
                    fs::path sf_src(sf.path());
                    std::string sf_filename = sf_src.filename().string();
                    fs::path sf_dest = soundfonts_dir / sf_filename;
                    
                    try {
                        if (fs::exists(sf_src) && sf_src != sf_dest) {
                            fs::copy_file(sf_src, sf_dest, fs::copy_options::overwrite_existing);
                        }
                        jinst["soundfont"] = "soundfonts/" + sf_filename;
                    } catch (...) {
                        // Fallback: still save the relative path if it was already in soundfonts/
                        if (sf.path().find("soundfonts/") != std::string::npos) {
                             jinst["soundfont"] = sf.path();
                        }
                    }
                }
                jinst["preset"] = sf.current_preset();
            } else if (inst.type() == InstrumentType::SFZ) {
                // SFZ: save only the absolute path — sample files are NOT copied into the project
                const auto& sfz = static_cast<const SfzInstrument&>(inst);
                if (!sfz.path().empty()) {
                    jinst["sfz_path"] = sfz.path();
                    jinst["sfz_group"] = sfz.current_group();
                    jinst["sfz_volume"] = sfz.get_volume();
                }
            } else if (inst.type() == InstrumentType::XRNI) {
                // XRNI: save only the absolute path — samples are inside the XRNI archive
                const auto& xrni = static_cast<const XrniInstrument&>(inst);
                if (!xrni.path().empty()) {
                    jinst["xrni_path"]   = xrni.path();
                    jinst["xrni_volume"] = xrni.get_volume();
                }
            } else if (inst.type() == InstrumentType::Midi) {
                const auto& midi = static_cast<const MidiInstrument&>(inst);
                jinst["channel"] = midi.channel();
                jinst["program"] = midi.program();
                // Audio input routing
                int in_l, in_r;
                midi.get_audio_input(in_l, in_r);
                jinst["audio_input_l"] = in_l;
                jinst["audio_input_r"] = in_r;
            } else if (inst.type() == InstrumentType::Voice) {
                const auto& voice = static_cast<const VoiceInstrument&>(inst);
                jinst["tts_mode"] = (int)voice.tts_mode();
                jinst["voice_language"] = voice.get_language();
                jinst["voice_gender"]   = voice.get_gender();
                jinst["voice_variant"]  = voice.get_variant();
                jinst["voice_speed"] = voice.get_speed();
                jinst["voice_pitch_accent"] = voice.get_pitch_accent();
                if (!voice.get_piper_model().empty()) {
                    jinst["piper_model"] = voice.get_piper_model();
                }
                // Store voice texts for each phrase index (0-255)
                json jvoice_texts = json::object();
                for (size_t i = 0; i < 256; ++i) {
                    std::string text = voice.get_text((uint8_t)i);
                    if (!text.empty()) {
                        jvoice_texts[std::to_string(i)] = text;
                    }
                }
                if (!jvoice_texts.empty()) {
                    jinst["voice_texts"] = jvoice_texts;
                }
                } else if (inst.type() == InstrumentType::Plugin) {
                    try {
                        const auto& dssi = static_cast<const DSSIInstrument&>(inst);
                        jinst["plugin_path"] = dssi.path();
                        jinst["plugin_name"] = dssi.plugin_name();
                        jinst["plugin_index"] = dssi.index();
                        jinst["plugin_volume"] = dssi.volume();
                        jinst["bank"] = dssi.bank();
                        jinst["program"] = dssi.program();
                    
                    json jparams = json::array();
                    for (size_t p = 0; p < dssi.parameter_count(); ++p) {
                        jparams.push_back(dssi.get_parameter(p).value);
                    }
                    jinst["parameters"] = jparams;
                } catch (...) {}
            }
            j["instruments"].push_back(jinst);
        }

        j["tracks"] = json::array();
        for (size_t t = 0; t < engine.track_count(); ++t) {
            json jt;
            jt["name"] = engine.track(t).name();
            jt["instrument_index"] = engine.get_instrument_index(engine.track(t).instrument());
            jt["volume"] = engine.track(t).volume();
            jt["pan"] = engine.track(t).get_pan();
            jt["output_bus"] = engine.track(t).output_bus();
            jt["muted"] = engine.track(t).muted();
            jt["solo"] = engine.track(t).solo();
            jt["notation"] = (int)engine.track(t).notation();
            jt["minimized"] = engine.track(t).is_minimized();
            
            int in_l, in_r;
            engine.track(t).get_audio_input(in_l, in_r);
            jt["audio_input_l"] = in_l;
            jt["audio_input_r"] = in_r;
            jt["input_delay_ms"] = engine.track(t).input_delay();
            jt["humanize_vel"]    = engine.track(t).humanize_vel();
            jt["humanize_timing"] = engine.track(t).humanize_timing();
            
            json jchain;
            engine.track(t).chain().to_json(&jchain);
            jt["dsp_chain"] = jchain;

            j["tracks"].push_back(jt);
        }

        j["buses"] = json::array();
        // Skip master bus (index 0) when saving - only save user buses
        for (size_t b = 1; b < engine.bus_count(); ++b) {
            json jb;
            jb["name"] = engine.bus(b).name();
            jb["volume"] = engine.bus(b).volume();
            jb["pan"] = engine.bus(b).pan();
            jb["muted"] = engine.bus(b).muted();

            json jchain;
            engine.bus(b).chain().to_json(&jchain);
            jb["dsp_chain"] = jchain;

            j["buses"].push_back(jb);
        }

        j["patterns"] = json::array();
        for (size_t p = 0; p < engine.pattern_count(); ++p)
        {
            const Pattern& pat = engine.pattern(p);
            j["patterns"].push_back(pat.to_json());
        }

        ::std::ofstream file(base_path / "song.json");
        if (!file) return false;
        file << j.dump(2);
        return true;
    }

    bool SongSerializer::load(Engine& engine, const ::std::string& folder)
    {
        fs::path base_path(folder);
        ::std::ifstream file(base_path / "song.json");
        if (!file) return false;

        json j;
        file >> j;

        engine.new_project(); 

        // Apply the saved project rate before instruments are constructed so
        // DSSI/plugin instances are instantiated at the right rate.
        const uint32_t saved_sr = j.value("sample_rate", engine.project_sample_rate());
        if (saved_sr >= 8000u && saved_sr <= 192000u)
            engine.set_project_sample_rate(saved_sr);

        engine.set_tempo(j["tempo"]);
        engine.set_lpb(j["lpb"]);
        engine.set_order(j["order"].get<::std::vector<size_t>>());

        if (j.contains("metadata")) {
            auto& jm = j["metadata"];
            engine.set_project_title(jm.value("title", "Untitled Project"));
            engine.set_project_artist(jm.value("artist", "Unknown Artist"));
            engine.set_project_album(jm.value("album", ""));
            engine.set_project_year(jm.value("year", ""));
        }

        if (j.contains("master")) {
            engine.set_master_gain(j["master"].value("gain", 1.0f));
            engine.m_master.set_pan(j["master"].value("pan", 0.0f));
            engine.m_master.set_mute(j["master"].value("muted", false));
            if (j["master"].contains("chain")) {
                engine.m_master.chain().from_json(&j["master"]["chain"]);
            }
            if (j["master"].contains("filter")) {
                engine.m_master.mastering_filter().set_state(j["master"]["filter"]);
            }
            if (j["master"].contains("styles")) {
                engine.m_master.mastering_styles().set_state(j["master"]["styles"]);
            }
            if (j["master"].contains("reference_matcher")) {
                engine.m_master.reference_matcher().set_state(j["master"]["reference_matcher"]);
            }
        }

        if (j.contains("instruments")) {
            engine.m_instruments.clear();
            for (auto& ji : j["instruments"]) {
                InstrumentType type = (InstrumentType)ji["type"];
                engine.add_instrument();
                size_t idx = engine.instrument_count() - 1;
                engine.set_instrument_type(idx, type);
                Instrument& inst = engine.instrument(idx);
                inst.set_name(ji["name"]);

                if (type == InstrumentType::Sampler) {
                    SampleInstrument& sampler = static_cast<SampleInstrument&>(inst);
                    if (ji.contains("samples")) {
                        for (auto& js : ji["samples"]) {
                            std::shared_ptr<SampleData> sd = std::make_shared<SampleData>();
                            fs::path sample_path = base_path / js["file"].get<std::string>();
                            uint32_t rate;
                            if (AudioFile::load_audio(sample_path.string(), sd->left, sd->right, rate)) {
                                sd->sample_rate = rate;
                                // Absent in pre-root project files → 69/0 keeps
                                // their exact historical playback.
                                sampler.add_sample(js["name"], sd,
                                    (uint8_t)js.value("root", 69),
                                    js.value("transpose_cents", 0));
                            }
                        }
                    }
                    sampler.set_selected_sample(ji.value("selected_sample", 0u));
                    sampler.set_volume(ji.value("volume", 1.0f));
                } else if (type == InstrumentType::SoundFont && ji.contains("soundfont")) {
                    SoundFontInstrument& sf = static_cast<SoundFontInstrument&>(inst);
                    fs::path sf_path = base_path / ji["soundfont"].get<std::string>();
                    if (sf.load_soundfont(sf_path.string())) {
                        sf.set_preset(ji.value("preset", 0));
                    }
                } else if (type == InstrumentType::SFZ && ji.contains("sfz_path")) {
                    SfzInstrument& sfz = static_cast<SfzInstrument&>(inst);
                    // SFZ path is stored as absolute — load directly
                    if (sfz.load_sfz(ji["sfz_path"].get<std::string>())) {
                        sfz.set_group(ji.value("sfz_group", -1));
                        sfz.set_volume(ji.value("sfz_volume", 1.0f));
                    }
                } else if (type == InstrumentType::XRNI && ji.contains("xrni_path")) {
                    XrniInstrument& xrni = static_cast<XrniInstrument&>(inst);
                    if (xrni.load_xrni(ji["xrni_path"].get<std::string>())) {
                        xrni.set_volume(ji.value("xrni_volume", 1.0f));
                    }
                } else if (type == InstrumentType::Midi) {
                    MidiInstrument& midi = static_cast<MidiInstrument&>(inst);
                    midi.set_channel(ji.value("channel", 0));
                    midi.set_program(ji.value("program", 0));
                    // Audio input routing
                    midi.set_audio_input(
                        ji.value("audio_input_l", -1),
                        ji.value("audio_input_r", -1)
                    );
                } else if (type == InstrumentType::Voice) {
                    VoiceInstrument& voice = static_cast<VoiceInstrument&>(inst);
                    voice.set_tts_mode((TTSMode)ji.value("tts_mode", 0));
                    voice.set_language(ji.value("voice_language", std::string("en")));
                    voice.set_gender(ji.value("voice_gender", 0));
                    voice.set_variant(ji.value("voice_variant", 0));
                    voice.set_speed(ji.value("voice_speed", 1.0f));
                    voice.set_pitch_accent(ji.value("voice_pitch_accent", 0.5f));
                    voice.set_piper_model(ji.value("piper_model", std::string("")));
                    // Load voice texts
                    if (ji.contains("voice_texts")) {
                        auto& jvoice_texts = ji["voice_texts"];
                        for (auto& [key, val] : jvoice_texts.items()) {
                            uint8_t phrase_idx = (uint8_t)std::stoul(key);
                            voice.set_text(val.get<std::string>(), phrase_idx);
                        }
                    }
                } else if (type == InstrumentType::Plugin && (ji.contains("plugin_path") || ji.contains("plugin_name"))) {
                    DSSIInstrument& dssi = static_cast<DSSIInstrument&>(inst);
                    std::string path = ji.value("plugin_path", "");
                    if (path.empty()) path = ji.value("plugin_name", ""); // Fallback
                    
                    if (!path.empty()) {
                        if (dssi.load_plugin(path, ji.value("plugin_index", 0))) {
                            dssi.set_volume(ji.value("plugin_volume", 0.25f));
                            dssi.load_program(ji.value("bank", 0), ji.value("program", 0));
                            if (ji.contains("parameters")) {
                                auto& jparams = ji["parameters"];
                                for (size_t p = 0; p < jparams.size() && p < dssi.parameter_count(); ++p) {
                                    dssi.set_parameter(p, jparams[p]);
                                }
                            }
                        } else {
                            // Instrument stays silent but is flagged LoadFailed;
                            // keep going so the rest of the project loads.
                            std::cerr << "Warning: could not load plugin '" << path
                                      << "': " << dssi.last_error() << std::endl;
                        }
                    }
                }
            }
        }

        if (j.contains("buses")) {
            // Don't clear buses - master bus (index 0) must be preserved
            // Only remove user buses (1+)
            while (engine.bus_count() > 1) {
                engine.remove_bus(engine.bus_count() - 1);
            }
            
            for (auto& jb : j["buses"]) {
                engine.add_bus();
                MixerBus& bus = engine.bus(engine.bus_count() - 1);
                bus.set_name(jb["name"]);
                bus.set_volume(jb["volume"]);
                bus.set_pan(jb["pan"]);
                // Don't load output_bus - buses always output to master
                bus.set_mute(jb.value("muted", false));
                if (jb.contains("dsp_chain")) {
                    bus.chain().from_json(&jb["dsp_chain"]);
                }
            }
        }

        if (j.contains("tracks")) {
            engine.m_tracks.clear();
            for (auto& jt : j["tracks"]) {
                engine.add_track();
                Track& track = engine.track(engine.track_count() - 1);
                track.set_name(jt["name"]);
                track.set_volume(jt["volume"]);
                track.set_pan(jt["pan"]);
                track.set_output_bus(jt.value("output_bus", -1));
                track.set_mute(jt.value("muted", false));
                track.set_solo(jt.value("solo", false));
                track.set_notation((NotationType)jt.value("notation", 0));
                track.set_minimized(jt.value("minimized", false));
                track.set_audio_input(jt.value("audio_input_l", -1), jt.value("audio_input_r", -1));
                track.set_input_delay(jt.value("input_delay_ms", 0.0f), engine.sample_rate());
                track.set_humanize_vel   (jt.value("humanize_vel",    (int)0));
                track.set_humanize_timing(jt.value("humanize_timing", (int)0));

                if (jt.contains("dsp_chain")) {
                    track.chain().from_json(&jt["dsp_chain"]);
                }
                int inst_idx = jt["instrument_index"];
                if (inst_idx >= 0 && inst_idx < (int)engine.instrument_count()) {
                    track.set_instrument(&engine.instrument(inst_idx));
                }
            }
        }

        auto& patterns = j["patterns"];
        engine.m_patterns.clear();
        for (size_t p = 0; p < patterns.size(); ++p)
        {
            size_t rows = patterns[p]["rows"];
            engine.m_patterns.push_back(std::make_unique<Pattern>(rows, engine.track_count()));
            Pattern& pat = *engine.m_patterns.back();

            auto& jtracks = patterns[p]["tracks"];
            for (size_t t = 0; t < jtracks.size() && t < pat.track_count(); ++t)
            {
                size_t cols = jtracks[t]["cols"];
                pat.set_column_count(t, cols);
                auto& jdata = jtracks[t]["data"];
                
                for (size_t r = 0; r < jdata.size() && r < pat.row_count(); ++r)
                {
                    auto& jrow = jdata[r];
                    for (size_t c = 0; c < jrow.size() && c < pat.column_count(t); ++c) {
                        auto& jev = jrow[c];
                        auto& ev = pat.event(t, r, c);
                        ev.note       = jev["note"];
                        ev.sample_idx = jev["sample"];
                        ev.volume     = jev["volume"];
                        ev.effect1    = jev["fx1"];
                        ev.param1     = jev["p1"];
                        ev.effect2    = jev["fx2"];
                        ev.param2     = jev["p2"];
                    }
                }
            }
        }
        // Legacy files may have per-pattern column counts that disagree;
        // subtrack counts are global per track now.
        engine.sync_track_columns();
        return true;
    }

} // namespace disgrace_ns

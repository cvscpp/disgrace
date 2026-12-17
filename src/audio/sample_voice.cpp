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

#include "sample_voice.h"
#include <algorithm>
#include <cmath>

namespace disgrace_ns
{

    disgrace_ns::SampleVoice::SampleVoice(std::shared_ptr<disgrace_ns::SampleData> data,
                             double engine_rate)
    : m_sample(data),
    m_engine_rate(engine_rate)
    {
        m_ui_sample.store(data.get(), std::memory_order_relaxed);
        m_env.set_sample_rate(engine_rate);
        m_env.set(0.005f, 0.05f, 0.9f, 0.2f);
    }

    void disgrace_ns::SampleVoice::start(uint8_t note,
                            uint8_t velocity,
                            float freq,
                            size_t offset_samples)
    {
        (void)note;
        if (!m_sample || m_sample->left.empty() ||
            m_sample->sample_rate <= 0 || m_engine_rate <= 0.0) {
            m_active = false;
            m_env.reset();
            m_ui_position.store(-1.0, std::memory_order_relaxed);
            return;
        }

        m_frequency = std::max(0.0, (double)freq);
        update_increment();

        // offset_samples counts engine samples since the trigger. The sample
        // advances m_increment frames per engine sample, so apply the pitch /
        // sample-rate ratio to resume at the matching spot in the sample.
        begin_at((double)offset_samples * m_increment, velocity);
    }

    void disgrace_ns::SampleVoice::start_at_frame(uint8_t note,
                            uint8_t velocity,
                            float freq,
                            double frame_position)
    {
        (void)note;
        if (!m_sample || m_sample->left.empty() ||
            m_sample->sample_rate <= 0 || m_engine_rate <= 0.0) {
            m_active = false;
            m_env.reset();
            m_ui_position.store(-1.0, std::memory_order_relaxed);
            return;
        }

        m_frequency = std::max(0.0, (double)freq);
        update_increment();
        begin_at(frame_position, velocity);
    }

    void disgrace_ns::SampleVoice::begin_at(double position_frames, uint8_t velocity)
    {
        m_ui_position.store(-1.0, std::memory_order_relaxed);
        const size_t sample_size = m_sample->left.size();
        const size_t effective_end =
            (m_end_pos > 0) ? std::min(m_end_pos, sample_size) : sample_size;
        if (effective_end == 0) {
            m_active = false;
            m_env.reset();
            return;
        }

        double position = std::max(0.0, position_frames);

        if (m_loop_enabled && effective_end > m_loop_start) {
            // Fold a position past the loop end back into the loop region.
            if (position >= (double)m_loop_start) {
                const double loop_len = (double)(effective_end - m_loop_start);
                if (loop_len > 0.0)
                    position = (double)m_loop_start +
                               std::fmod(position - (double)m_loop_start, loop_len);
            }
        } else if (position >= (double)effective_end) {
            // A one-shot sample has already finished by the time playback
            // starts here. Starting it at the end would only render silence,
            // so do not activate a voice at all.
            m_position = (double)effective_end;
            m_env.reset();
            m_active = false;
            return;
        }

        m_position = position;
        m_volume = velocity / 127.f;
        m_env.note_on();
        m_active = true;
        m_ui_position.store(m_position, std::memory_order_relaxed);
    }

    void disgrace_ns::SampleVoice::stop()
    {
         m_env.note_off();
    }

    void disgrace_ns::SampleVoice::panic()
    {
        m_env.reset();
        m_active = false;
        m_ui_position.store(-1.0, std::memory_order_relaxed);
    }

    void disgrace_ns::SampleVoice::set_pitch(float freq)
    {
        m_frequency = std::max(0.0, (double)freq);
        update_increment();
    }

    void disgrace_ns::SampleVoice::set_volume(float vol)
    {
        m_volume = vol;
    }

    void disgrace_ns::SampleVoice::set_engine_rate(double sr)
    {
        m_engine_rate = std::max(1.0, sr);
        m_env.set_sample_rate(sr);
        update_increment();
    }

    void disgrace_ns::SampleVoice::set_root(uint8_t midi_note, int transpose_cents)
    {
        if (midi_note > 127) midi_note = 127;
        m_root_freq = 440.0f * std::pow(2.0f, ((int)midi_note - 69) / 12.0f);
        m_transpose_factor = std::pow(2.0f, transpose_cents / 1200.0f);
        update_increment();
    }

    bool disgrace_ns::SampleVoice::active() const
    {
        return m_active;
    }


    void disgrace_ns::SampleVoice::process(float* out_l,
                              float* out_r,
                              size_t frames)
    {
        // Clear the published position first; the early returns below (voice
        // finished or invalid data) leave it at -1 so the GUI hides the cursor.
        m_ui_position.store(-1.0, std::memory_order_relaxed);
        if (!m_env.active() || !m_sample)
        {
            m_active = false;
            return;
        }

            const size_t sample_size = m_sample->left.size();
            if (sample_size == 0) {
                m_active = false;
                return;
            }

            const size_t effective_end =
                (m_end_pos > 0) ? std::min(m_end_pos, sample_size) : sample_size;
            if (effective_end == 0) {
                m_active = false;
                return;
            }

            const float vol = m_volume;
            // Split mono/stereo kernels so the common stereo path pays no
            // per-sample empty() branch; hoist buffer pointers/sizes.
            if (m_sample->right.empty()) {
                const float* sl = m_sample->left.data();
                for (size_t i = 0; i < frames; ++i)
                {
                    if (m_position >= (double)effective_end)
                    {
                        if (m_loop_enabled) {
                            m_position = (double)std::min(m_loop_start, effective_end - 1);
                        } else {
                            m_active = false;
                            return;
                        }
                    }

                    size_t idx = std::min(size_t(m_position), effective_end - 1);
                    float frac = float(m_position - idx);

                    // Linear interpolation
                    float l0 = sl[idx];
                    size_t next = (idx + 1 < sample_size) ? idx + 1 : sample_size - 1;
                    float l1 = sl[next];
                    float l  = l0 + (l1 - l0) * frac;

                    float env = m_env.process();

                    const float g = vol * env;
                    out_l[i] += l * g;
                    out_r[i] += l * g;

                    m_position += m_increment;
                }
            } else {
                const float* sl = m_sample->left.data();
                const float* sr = m_sample->right.data();
                const size_t rsize = m_sample->right.size();
                for (size_t i = 0; i < frames; ++i)
                {
                    if (m_position >= (double)effective_end)
                    {
                        if (m_loop_enabled) {
                            m_position = (double)std::min(m_loop_start, effective_end - 1);
                        } else {
                            m_active = false;
                            return;
                        }
                    }

                    size_t idx = std::min(size_t(m_position), effective_end - 1);
                    float frac = float(m_position - idx);

                    // Linear interpolation
                    float l0 = sl[idx];
                    size_t next = (idx + 1 < sample_size) ? idx + 1 : sample_size - 1;
                    float l1 = sl[next];
                    float l  = l0 + (l1 - l0) * frac;

                    size_t rnext = (next < rsize) ? next : rsize - 1;
                    float r0 = sr[idx < rsize ? idx : rsize - 1];
                    float r1 = sr[rnext];
                    float r = r0 + (r1 - r0) * frac;

                    float env = m_env.process();

                    const float g = vol * env;
                    out_l[i] += l * g;
                    out_r[i] += r * g;

                    m_position += m_increment;
                }
            }

        if (!m_env.active())
            m_active = false;
        if (m_active)
            m_ui_position.store(m_position, std::memory_order_relaxed);
    }



} // namespace disgrace_ns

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

#include "note.h"
#include <vector>
#include <cstddef>
#include <cstdint>
#include <atomic>
#include <nlohmann/json.hpp>

namespace disgrace_ns
{

constexpr uint8_t NOTE_EMPTY = 255;

constexpr size_t MAX_ROWS = 1024;
constexpr size_t MAX_COLS = 16;

struct TrackData {
    size_t columns = 1;
    // Flat data[row * MAX_COLS + column], allocated for the pattern's row
    // count (grows when the pattern is lengthened).
    std::vector<TrackEvent> data;
    
    TrackData(size_t col_count = 1, size_t row_count = MAX_ROWS)
        : columns(col_count) {
        data.resize(row_count * MAX_COLS);
    }

    void ensure_rows(size_t rows) {
        const size_t needed = rows * MAX_COLS;
        if (data.size() < needed) data.resize(needed);
    }
};

class Pattern
{
public:
    Pattern(size_t rows = 64, size_t tracks = 8) {
        if (rows < 1) rows = 1;
        if (rows > MAX_ROWS) rows = MAX_ROWS;
        m_row_count = rows;
        m_tracks.assign(tracks, TrackData(1, rows));
    }

    size_t track_count() const { return m_tracks.size(); }
    size_t row_count() const { return m_row_count; }
    
    size_t column_count(size_t track) const { 
        if (track >= m_tracks.size()) return 0;
        return m_tracks[track].columns; 
    }

    void set_column_count(size_t track, size_t cols) {
        if (track >= m_tracks.size()) return;
        if (cols > MAX_COLS) cols = MAX_COLS;
        m_tracks[track].columns = cols;
    }

    nlohmann::json to_json() const;

    TrackEvent& event(size_t track, size_t row, size_t column) {
        static TrackEvent dummy;
        if (track >= m_tracks.size() || row >= MAX_ROWS || column >= MAX_COLS)
            return dummy;
        auto& data = m_tracks[track].data;
        const size_t idx = row * MAX_COLS + column;
        if (idx >= data.size()) return dummy;
        return data[idx];
    }

    const TrackEvent& event(size_t track, size_t row, size_t column) const {
        static const TrackEvent dummy;
        if (track >= m_tracks.size() || row >= MAX_ROWS || column >= MAX_COLS)
            return dummy;
        const auto& data = m_tracks[track].data;
        const size_t idx = row * MAX_COLS + column;
        if (idx >= data.size()) return dummy;
        return data[idx];
    }

    void resize_rows(size_t new_rows) {
        if (new_rows < 1) new_rows = 1;
        if (new_rows > MAX_ROWS) new_rows = MAX_ROWS;
        m_row_count = new_rows;
        for (auto& track : m_tracks) track.ensure_rows(new_rows);
    }

    void resize_tracks(size_t new_tracks) {
        m_tracks.resize(new_tracks, TrackData(1, m_row_count));
    }

    void remove_track(size_t track) {
        if (track >= m_tracks.size()) return;
        m_tracks.erase(m_tracks.begin() + track);
    }

    void insert_row(size_t row);
    void delete_row(size_t row);
    void insert_row_track(size_t row, size_t track);
    void delete_row_track(size_t row, size_t track);

    uint8_t get_field(size_t track, size_t row, size_t abs_field) const;
    void set_field(size_t track, size_t row, size_t abs_field, uint8_t val);

private:
    size_t m_row_count;
    std::vector<TrackData> m_tracks;
};

} // namespace disgrace_ns

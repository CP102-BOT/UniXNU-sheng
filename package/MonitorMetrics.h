// SPDX-License-Identifier: BSD-2-Clause-Patent
// Shared by the menu bar reader and host tests. No device access here.
#pragma once

#include <charconv>
#include <cstdint>
#include <optional>
#include <string_view>

namespace sheng_monitor {

struct Ticks {
    uint32_t user, system, nice, idle;
};

// host_cpu_load_info uses wrapping counters. The first reading is a baseline.
inline std::optional<double> cpuPercent(Ticks a, Ticks b) {
    uint64_t busy = uint32_t(b.user - a.user);
    busy += uint32_t(b.system - a.system);
    busy += uint32_t(b.nice - a.nice);
    const uint64_t total = busy + uint32_t(b.idle - a.idle);
    if (!total || total > UINT32_MAX / 2) return {};
    return 100.0 * busy / total;
}

struct Memory {
    uint64_t used, compressed, physical;
};

// Estimate resident anonymous, wired and compressor storage. File-backed
// cache is reclaimable. Count the physical compressor pages only once.
inline std::optional<Memory> memory(uint64_t physical, uint32_t pageSize, uint32_t internal,
                                    uint32_t purgeable, uint32_t wired, uint32_t compressor) {
    if (!physical || !pageSize || purgeable > internal) return {};
    const uint64_t pages = uint64_t(internal - purgeable) + wired + compressor;
    if (pages > physical / pageSize) return {};
    return Memory{pages * pageSize, uint64_t(compressor) * pageSize, physical};
}

struct Cluster {
    std::optional<uint32_t> stateKHz, voteKHz;
    bool turboRequested = false;
};
struct Performance {
    uint32_t powerMode, thermalLevel;
    bool inputBoost, frameFloor;
    Cluster domain[3];
};

using View = std::string_view;
inline std::optional<uint64_t> number(View row, View key) {
    while (!row.empty()) {
        const auto end = row.find(' ');
        const View word = row.substr(0, end);
        if (word.size() > key.size() && word[key.size()] == '=' && word.substr(0, key.size()) == key) {
            const auto value = word.substr(key.size() + 1);
            uint64_t n = 0;
            const auto result = std::from_chars(value.data(), value.data() + value.size(), n);
            if (result.ec == std::errc{} && result.ptr == value.data() + value.size()) return n;
            return {};
        }
        if (end == View::npos) break;
        row.remove_prefix(end + 1);
    }
    return {};
}

inline std::optional<uint32_t> frequency(View row, View key) {
    auto n = number(row, key);
    if (!n || !*n || *n > UINT32_MAX) return {};
    return static_cast<uint32_t>(*n);
}

// Parse only complete, fresh v1 records from kern.unixnu_cpufreq.
// A disabled domain must never show the software vote from its last run.
inline std::optional<Performance> performance(View text) {
    if (text.empty() || text.back() != '\n' || text.find('\0') != View::npos) return {};
    const View header = text.substr(0, text.find('\n'));
    if (number(header, "version") != 1 || number(header, "available") != 1 ||
        !number(header, "sequence").value_or(0) ||
        number(header, "age_ns").value_or(UINT64_MAX) > 2000000000ull) return {};
    const auto mode = number(header, "power_mode"), level = number(header, "thermal_level");
    const auto input = number(header, "touch_boost"), frame = number(header, "frame_floor");
    if (!mode || *mode > 2 || !level || *level > UINT32_MAX ||
        !input || *input > 1 || !frame || *frame > 1) return {};
    Performance out{uint32_t(*mode), uint32_t(*level), *input != 0, *frame != 0, {}};
    unsigned found = 0;
    text.remove_prefix(header.size() + 1);
    while (!text.empty()) {
        const View row = text.substr(0, text.find('\n'));
        text.remove_prefix(row.size() + 1);
        if (row.size() < 3 || row[0] != 'd' || row[1] < '0' || row[1] > '2' || row[2] != ' ') continue;
        const unsigned i = row[1] - '0';
        if (found & (1u << i)) return {};
        found |= 1u << i;
        if (number(row, "mapped") != 1 || number(row, "enabled") != 1) continue;
        auto &d = out.domain[i];
        d.stateKHz = frequency(row, "state_khz");
        if (number(row, "vote_valid") == 1) {
            d.voteKHz = frequency(row, "vote_khz");
            d.turboRequested = d.voteKHz && number(row, "boost_active") == 1;
        }
    }
    if (found != 7) return {};
    return out;
}

// Never expose the build host, path or other fields of kern.version.
inline View xnuVersion(View version) {
    auto start = version.find("xnu-");
    if (start == View::npos) return {};
    version.remove_prefix(start + 4);
    const auto value = version.substr(0, version.find_first_not_of("0123456789."));
    if (value.empty() || value.size() > 32 || value.front() == '.' || value.back() == '.') return {};
    return value;
}

} // namespace sheng_monitor

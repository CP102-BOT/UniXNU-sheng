// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "../MonitorMetrics.h"
#include <cassert>
#include <cstdio>
#include <string>

using namespace sheng_monitor;

int main() {
    const Ticks base{10, 20, 30, 40};
    assert(!cpuPercent(base, base));
    assert(cpuPercent(base, {11, 22, 31, 44}) == 50);
    assert(cpuPercent(base, {10, 20, 30, 41}) == 0);
    assert(cpuPercent({UINT32_MAX, 1, 2, 3}, {0, 1, 2, 3}) == 100);
    assert(!cpuPercent(base, {0, 0, 0, 0}));

    constexpr uint64_t gib = 1ull << 30;
    for (const uint32_t page : {4096u, 16384u}) {
        const uint32_t pages = gib / page;
        auto ram = memory(8 * gib, page, 4 * pages, pages / 2, pages, pages / 2);
        assert(ram && ram->physical == 8 * gib && ram->used == 5 * gib && ram->compressed == gib / 2);
        assert(!memory(8 * gib, page, 2, 3, 0, 0));
        assert(!memory(8 * gib, page, UINT32_MAX, 0, 1, 0));
        assert(!memory(8 * gib, 0, 1, 0, 0, 0));
    }
    assert(xnuVersion("Darwin Kernel Version xx root:xnu-12377.121.6~1/DEVELOPMENT") == "12377.121.6");
    assert(xnuVersion("Darwin").empty() && xnuVersion("xnu-bad").empty());

    const std::string header = "version=1 available=1 sequence=726 age_ns=1000000 power_mode=2 "
                               "thermal_level=1 touch_boost=0 frame_floor=1\n";
    const std::string rows =
        "d0 mapped=1 enabled=1 state_khz=307200 vote_valid=0 vote_khz=576000 boost_active=1\n"
        "d1 mapped=1 enabled=0 state_khz=2400000 vote_valid=1 vote_khz=2500000 boost_active=1\n"
        "d2 mapped=1 enabled=1 state_khz=2515200 vote_valid=1 vote_khz=3187200 boost_active=1\n"
        "l3 mapped=0\n";
    auto p = performance(header + rows);
    assert(p && p->powerMode == 2 && p->thermalLevel == 1 && p->frameFloor && !p->inputBoost);
    assert(p->domain[0].stateKHz == 307200 && !p->domain[0].voteKHz && !p->domain[0].turboRequested);
    assert(!p->domain[1].stateKHz && !p->domain[1].voteKHz && !p->domain[1].turboRequested);
    assert(p->domain[2].stateKHz == 2515200 && p->domain[2].voteKHz == 3187200 && p->domain[2].turboRequested);
    assert(!performance("") && !performance(header));
    assert(!performance(header + rows + rows));
    assert(!performance(header + rows.substr(0, rows.find("d2"))));
    assert(!performance(header + rows.substr(0, rows.size() - 1)));
    assert(!performance(header + '\0' + rows));
    const auto reject = [&](View from, View to) {
        std::string text = header + rows;
        text.replace(text.find(from), from.size(), to);
        assert(!performance(text));
    };
    reject("version=1", "version=10");
    reject("available=1", "available=0");
    reject("age_ns=1000000", "age_ns=2000000001");
    reject("age_ns=1000000", "age_ns=-1");
    reject("age_ns=1000000", "age_ns=18446744073709551616");
    reject("power_mode=2", "power_mode=3");
    reject("touch_boost=0", "touch_boost=1x");
    assert(!frequency("state_khz=4294967296", "state_khz"));
    assert(!frequency("old_state_khz=300000", "state_khz"));
    std::puts("PASS monitor CPU counters, 4/16 KiB memory, XNU version and fresh/invalid DVFS samples");
}

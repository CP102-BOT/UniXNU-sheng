// SPDX-License-Identifier: BSD-2-Clause-Patent
// Replay the controller thread's input path into the actual cover and MT encoder.
#include "../KeyboardCover.cpp"
#include "../KeyboardService.h"
#include "../KeyboardLink.h"
#include <cassert>
#include <cstdio>

extern "C" { volatile int32_t native_keyboard_stats[17]; }
extern uint32_t native_legacy_panel_off __attribute__((weak));
extern uint32_t sheng_system_sleeping __attribute__((weak));
static uint32_t sheng_screen_blanked;
static uint64_t native_keyboard_last_input_abs;
static int32_t native_keyboard_touch_range[4] = {-1, -1, -1, -1};
static unsigned ticks, hints;
static void noteInput(bool touch) { assert(!touch); ++hints; }
static void (*sheng_cpufreq_note_input)(bool) = noteInput;
static uint64_t nowMs() { return hostClockNs / 1000000ull; }
static void bump(unsigned i, int32_t n) { native_keyboard_stats[i] += n; }
class IOPMrootDomain : public IOService {
public:
    void requestUserActive(IOService *, const char *) { ++ticks; }
};
IOPMrootDomain *IOService::getPMRootDomain() { static IOPMrootDomain root; return &root; }
enum PinIndex { PinLid, PinTablet };
static bool closed, folded;
static bool level(PinIndex pin) { return pin == PinLid ? !closed : !folded; }
static void publishLid(bool, bool) {}
struct Keyboard {
    bool inputEnabled, lid, tablet, backlightIdleOff, keysDown, consumerDown;
    uint64_t lastInputMs, lastTypingKeyMs, lastUserActivityMs;
    kb_link link;
    KeyboardService service;
    IOService *hid;
};
static Keyboard state, *gKb = &state;
#include "keyboard_probe.inc"
uint32_t native_legacy_panel_off, sheng_system_sleeping;

static void send(uint8_t id, uint8_t lo = 0, uint8_t hi = 0, uint8_t key = 0, uint8_t count = 0) {
    uint8_t bytes[WN8030_FRAME_BYTES] = {0x57, 0, 1, id, lo, hi, key};
    bytes[3 + WN8030_TOUCHPAD_REPORT - 1] = count;
    Wn8030Frame f;
    wn8030_parse(bytes, &f);
    const uint64_t now64 = nowMs();
    Keyboard *kb = gKb;
    switch (f.kind) {
#include "keyboard_frame.inc"
    default: assert(false);
    }
}
static void later(unsigned ms) { hostClockNs += uint64_t(ms) * 1000000; }

int main() {
    IOService provider;
    auto cover = new ShengKeyboardCover;
    assert(cover->start(&provider));
    state.hid = cover;
    state.link.attached = 1;
    readHall();
    assert(state.inputEnabled);
    for (unsigned mode = 0; mode != 5; ++mode) {
        native_legacy_panel_off = mode != 0;
        closed = mode == 2;
        sheng_screen_blanked = mode == 3;
        sheng_system_sleeping = mode == 4;
        readHall();
        state.backlightIdleOff = true;
        state.service.statePending = false;
        const auto n = reports.size(), last = state.lastInputMs;
        for (unsigned i = 0; i < 2400; ++i) {
            later(KeyboardService::keepaliveMs);
            send(i & 1 ? WN8030_KEYBOARD_ID : WN8030_CONSUMER_ID);
        }
        send(5, 0, 0xff); // reserved keyboard byte
        assert(reports.size() == n && !ticks && !hints && !native_keyboard_last_input_abs);
        assert(state.lastInputMs == last && state.backlightIdleOff && !state.service.statePending);
        if (!state.inputEnabled) {
            send(5, 2); send(6, 1); send(0x19, 1);
            assert(reports.size() == n && !ticks && !hints);
        }
    }
    sheng_system_sleeping = 0;
    folded = true; readHall();
    send(5, 1); assert(!hints);
    folded = false; readHall();
    assert(displayBlanked() && state.inputEnabled);
    const auto before = reports.size();
    send(5, 2);  // Shift alone can wake the panel, without palm rejection
    assert(state.keysDown && !state.lastTypingKeyMs && hints == 1 && ticks == NATIVE_COVER_POINTER);
    assert(native_keyboard_last_input_abs == hostClockNs);
    send(6, 0, 1);  // usage 0x100, independent of keyboard state
    assert(state.consumerDown && ticks == NATIVE_COVER_POINTER && hints == 2);
    later(4000);
    send(5); send(5); send(6); send(6);
    assert(reports.size() == before + 4 && ticks == NATIVE_COVER_POINTER && hints == 2);
    assert(!state.keysDown && !state.consumerDown);
    native_legacy_panel_off = 0;
    send(5, 0, 0, 4);
    assert(state.lastTypingKeyMs == nowMs() && state.keysDown && hints == 3);
    // Nested submission is refused by the real command gate. Retry the release.
    reportCallback = [] { send(5); };
    send(6, 0xe9);
    reportCallback = nullptr;
    assert(state.keysDown && state.consumerDown && hints == 4);
    send(5);
    assert(!state.keysDown && state.consumerDown && hints == 4);
    releaseInputs();
    assert(!state.consumerDown && hints == 4);
    later(4000);
    send(0x19, 1);
    send(0x19);
    assert(hints == 5);
    send(0x19, 0, 5, 1, 1);
    assert(hints == 6);
    send(0x19);
    assert(hints == 6);
#if NATIVE_COVER_POINTER
    const auto empty = reports.size();
    send(0x19); assert(reports.size() == empty);
    send(0x19, 0, 5, 1, 4); // staged wide packet does not notify until delivery
    assert(hints == 6);
    send(0x19, 0, 5, 2, 0);
    assert(hints == 7);
    send(0x19);
#endif
    const auto priorTicks = ticks;
    later(4000);
    sheng_system_sleeping = 1;
    send(5, 1); send(5);
    assert(priorTicks == ticks && !state.keysDown);
    sheng_system_sleeping = 0;
    later(4000); send(5, 1);
    assert(ticks == priorTicks + NATIVE_COVER_POINTER);
    closed = true; readHall();
    assert(!state.keysDown && !state.inputEnabled);
    cover->stop(&provider);
    cover->release();
    std::printf("PASS cover idle (%s) 5 x 2400 neutral frames, zero idle activity, real input, retry and release\n",
                NATIVE_COVER_POINTER ? "macOS" : "iPadOS");
}

// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host bridge for ShengBattery's actual cycle-completion and telemetry methods.
// Supply completed PMIC samples. IOKit timers and the transport are stubs.
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
extern "C" {
#include "ShengBattmgr.h"
#include "ShengChargeAuth.h"
}

static uint32_t status, generation;
static bool known;
static bool readCable(uint32_t *g, uint32_t *s) {
    *g = generation;
    *s = status;
    return known;
}
static bool (*qcom_ucsi_connection)(uint32_t *, uint32_t *) = readCable;
static uint64_t chargeNowMs() { return 100; }
static int32_t native_battery_stats[16], native_charger_auth_path[3], native_charger_auth_stats[32];

struct Service {
    struct Timer { void cancelTimeout() {} } timer;
    Timer *authTimer = &timer;
    ShengBattmgr bm;
    ShengChargeAuth auth;
    bool cableKnown = false;
    uint32_t cableGeneration = 0;
    unsigned publications = 0, sent = 0;
    uint8_t request[SHENG_CHARGE_REQUEST_BYTES] = {};
    void scheduleDpRoleSwap(uint32_t, uint32_t) {}
    void publish() { ++publications; }
    void recordChargeThermalStats() {}
    void pump() { sent = sheng_charge_auth_next(&auth, chargeNowMs(), request); }
#include "charge_cable_methods.inc"

    explicit Service(bool enabled = true) {
        const ShengChargeCrypto crypto = {
            [](void *, uint32_t) { std::abort(); },
            [](const uint8_t *, uint32_t, const uint8_t *, uint32_t, uint8_t *) { std::abort(); }
        };
        sheng_battmgr_init(&bm);
        sheng_charge_auth_init(&auth, enabled ? &crypto : nullptr);
        observeCable();
    }
    void sample(int type = 1, int adapter = 2, int real = 132, int uv = 8601000, int missing = -1) {
        bm.value[BmUsbOnline] = 1;
        bm.value[BmUsbType] = type;
        bm.value[BmUsbAdapter] = adapter;
        bm.value[BmRealType] = real;
        bm.value[BmUsbVoltage] = uv;
        bm.valid = 0;
        for (int field : {BmUsbOnline, BmUsbType, BmUsbAdapter, BmRealType, BmUsbVoltage})
            if (field != missing) bm.valid |= 1ull << field;
        // A retained online value for AC publication must never authorize an exchange.
        bm.charge_known = 1ull << BmUsbOnline;
        handle(BmCycleDone);
    }
    void expect(int mode) const {
        const int active = mode != 0;
        assert(publications == 1 && native_charger_auth_path[1] == mode && native_charger_auth_path[2] == -1);
        assert(native_charger_auth_stats[1] == active && native_charger_auth_stats[7] == active);
        assert(!native_charger_auth_stats[8] && !auth.adapter_verified && !auth.host_role_sent);
        assert(active ? sent == 24 && request[8] == 0x50 && request[16] == 3 : !sent);
    }
};

int main() {
    unsigned cases = 0;
    for (uint32_t bits : {0x2d0000u, 0x250000u, 0u, 0x3d0000u, 0x2b0000u}) {
        known = bits != 0;
        status = bits;
        for (int type : {1, 2, 3, 5, 8, 132})
        for (int adapter : {1, 2, 3, 6, 132})
        for (int real : {1, 2, 7, 131, 132, 133})
        for (int uv : {44000, 5000000, 6499999, 6500000, 8601000}) {
            Service s;
            s.sample(type, adapter, real, uv);
            const bool pd = bits == 0x2b0000 || type == 8 || adapter == 6 || real == 7;
            const bool hv = type <= 2 && adapter == 2 && real == 132 && uv >= 6500000;
            s.expect(bits == 0x3d0000 ? 0 : pd ? 2 : hv ? 1 : 0);
            ++cases;
        }
    }
    known = true;
    status = 0x2d0000;
    for (int field : {BmUsbOnline, BmUsbType, BmUsbAdapter, BmRealType, BmUsbVoltage}) {
        Service s;
        s.sample(1, 2, 132, 8601000, field);
        s.expect(0);
    }
    Service disabled(false);
    disabled.sample();
    disabled.expect(0);
    assert(!native_charger_auth_path[0]);
    Service attached;
    attached.sample();
    attached.expect(1);
    assert(native_charger_auth_path[0] && attached.auth.pending);
    ++generation;
    status = 0;
    attached.handle(BmCycleDone);
    assert(attached.publications == 1 && attached.auth.cancelled && !attached.auth.online);
    assert(!native_charger_auth_path[1] && !native_charger_auth_stats[7]);
    std::printf("PASS charger observation: %u combinations, missing fields, disabled auth and unplug\n", cases);
}

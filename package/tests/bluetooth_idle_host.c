// SPDX-License-Identifier: GPL-2.0-only
// Start after controller setup. Exercise the production QCA IBS and H4 paths
// without pairing, firmware download or a running host Bluetooth stack.
#include "qbt_internal.h"
#include <assert.h>

static uint64_t time_ns;
static unsigned starts, stops, acks;
static uint8_t delivered[64];
static size_t used;

static uint64_t now_ns(void *p) { (void)p; return time_ns; }
static bool drained(void *p) { (void)p; return true; }
static int vote(void *p, bool on) {
    (void)p;
    if (on) ++starts;
    else ++stops;
    return 0;
}
static size_t write_uart(void *p, const uint8_t *data, size_t n) {
    (void)p;
    assert(n == 1 && data[0] == 0xfc);
    ++acks;
    return n;
}
static size_t receive(void *p, const uint8_t *data, size_t n) {
    (void)p;
    assert(n <= sizeof delivered - used);
    memcpy(delivered + used, data, n);
    used += n;
    return n;
}

int main(void) {
    struct qbt q = {0};
    q.ops.now_ns = now_ns;
    q.ops.uart_drained = drained;
    q.ops.clock = vote;
    q.ops.uart_write = write_uart;
    q.ops.receive = receive;
    q.info.state = 2;
    q.ibs = q.clock_on = true;
    qbt_set_service(&q, true);
    qbt_step(&q);
    assert(!q.clock_on && stops == 1);
    for (unsigned i = 0; i < 28800; ++i) {
        time_ns += 1000000000ull;
        qbt_step(&q);
        assert(qbt_deadline(&q) == UINT64_MAX && !q.clock_on && !used);
    }
    assert(!starts && stops == 1 && !acks);
    // Synthetic H4 ACL, L2CAP ATT handle notification, compact mouse report.
    // Keep a zero-motion report and a button release byte-for-byte intact.
    uint8_t packet[] = {2, 1, 0x20, 11, 0, 7, 0, 4, 0, 0x1b, 0x25, 0, 0, 0, 0, 0};
    const uint8_t wake = 0xfd, sleep = 0xfe;
    for (unsigned i = 0; i < 4; ++i) {
        qbt_rx_wake(&q);
        assert(qbt_receive(&q, &wake, 1) == 1);
        qbt_step(&q);
        assert(q.rx_awake && q.clock_on && acks == i + 1);
        packet[12] = i == 2;
        packet[13] = i == 1 ? 5 : 0;
        used = 0;
        for (size_t j = 0; j < sizeof packet; ++j)
            assert(qbt_receive(&q, packet + j, 1) == 1);
        qbt_step(&q);
        assert(used == sizeof packet && !memcmp(delivered, packet, used));
        assert(qbt_receive(&q, &sleep, 1) == 1);
        qbt_step(&q);
        assert(!q.clock_on && !q.rx_awake && qbt_deadline(&q) == UINT64_MAX);
    }
    assert(starts == 4 && stops == 5 && !q.stats.malformed && !q.stats.timeouts);
    puts("PASS QCA IBS/H4 idle, RX wake, fragmented mouse notifications, release and return to idle");
}

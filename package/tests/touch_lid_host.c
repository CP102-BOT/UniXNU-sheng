// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host tests of the touchscreen's lid gate and feed steps (package/TouchLid.h): while the keyboard cover is closed over the screen, the first touch
// frame becomes one frame with no contacts (every contact lifts) and later frames are dropped; opening the cover passes frames again.
#include <stdio.h>
#include <stdlib.h>
#include "../TouchLid.h"

static unsigned checks;
#define CHECK(x) do {if (!(x)) {fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); exit(1);} ++checks;} while (0)

static void open_passes(void)
{
    struct touch_lid_gate gate = TOUCH_LID_GATE_INIT;
    for (int i = 0; i < 3; ++i) CHECK(touch_lid_gate_step(&gate, false) == TouchLidPass);
}

static void closing_lifts_once_then_drops(void)
{
    struct touch_lid_gate gate = TOUCH_LID_GATE_INIT;
    CHECK(touch_lid_gate_step(&gate, false) == TouchLidPass);
    CHECK(touch_lid_gate_step(&gate, true) == TouchLidRelease);
    for (int i = 0; i < 100; ++i) CHECK(touch_lid_gate_step(&gate, true) == TouchLidDrop);
}

static void opening_passes_and_closing_again_lifts_again(void)
{
    struct touch_lid_gate gate = TOUCH_LID_GATE_INIT;
    CHECK(touch_lid_gate_step(&gate, true) == TouchLidRelease);
    CHECK(touch_lid_gate_step(&gate, true) == TouchLidDrop);
    CHECK(touch_lid_gate_step(&gate, false) == TouchLidPass);
    CHECK(touch_lid_gate_step(&gate, false) == TouchLidPass);
    CHECK(touch_lid_gate_step(&gate, true) == TouchLidRelease);
    CHECK(touch_lid_gate_step(&gate, true) == TouchLidDrop);
}

static void closed_at_first_frame_lifts(void)
{
    // The cover was already closed when the panel sent its first frame: no contact is down yet, the empty frame is harmless.
    struct touch_lid_gate gate = TOUCH_LID_GATE_INIT;
    CHECK(touch_lid_gate_step(&gate, true) == TouchLidRelease);
}

static void lid_feed_close_lifts_once_open_rebuilds_once(void)
{
    struct touch_lid_feed feed = TOUCH_LID_FEED_INIT;
    for (int i = 0; i < 3; ++i) CHECK(touch_lid_feed_step(&feed, false) == TouchLidFeed);
    CHECK(touch_lid_feed_step(&feed, true) == TouchLidLift);
    for (int i = 0; i < 50; ++i) CHECK(touch_lid_feed_step(&feed, true) == TouchLidSkip);
    CHECK(touch_lid_feed_step(&feed, false) == TouchLidRebuild);
    for (int i = 0; i < 3; ++i) CHECK(touch_lid_feed_step(&feed, false) == TouchLidFeed);
    CHECK(touch_lid_feed_step(&feed, true) == TouchLidLift);
}

static void lid_feed_closed_at_first_frame(void)
{
    struct touch_lid_feed feed = TOUCH_LID_FEED_INIT;
    CHECK(touch_lid_feed_step(&feed, true) == TouchLidLift);
    CHECK(touch_lid_feed_step(&feed, true) == TouchLidSkip);
    CHECK(touch_lid_feed_step(&feed, false) == TouchLidRebuild);
}

static void lid_state_word(void)
{
    // The keyboard probe publishes the lid as a word; only 1 is closed.
    CHECK(!touch_lid_closed_word(0));
    CHECK(touch_lid_closed_word(1));
    CHECK(!touch_lid_closed_word(2));
    CHECK(!touch_panel_off_word(0));
    CHECK(touch_panel_off_word(1));
}

static void publish_suppresses_idle_zeros_and_preserves_tip_up(void)
{
    bool had_contacts = false;
    // Idle frames before any touch never publish.
    for (int i = 0; i < 10; ++i) CHECK(!touch_should_publish(0, &had_contacts));
    CHECK(!had_contacts);
    // Touch down and move always publish.
    CHECK(touch_should_publish(1, &had_contacts));
    CHECK(had_contacts);
    CHECK(touch_should_publish(2, &had_contacts));
    CHECK(had_contacts);
    CHECK(touch_should_publish(1, &had_contacts));
    CHECK(had_contacts);
    // First zero-contact frame after touch publishes once (Tip-Up).
    CHECK(touch_should_publish(0, &had_contacts));
    CHECK(!had_contacts);
    // Subsequent idle zero-contact frames do not publish.
    for (int i = 0; i < 120; ++i) CHECK(!touch_should_publish(0, &had_contacts));
    CHECK(!had_contacts);
    // Next touch down publishes again.
    CHECK(touch_should_publish(1, &had_contacts));
    CHECK(had_contacts);
    CHECK(touch_should_publish(0, &had_contacts));
    CHECK(!had_contacts);
}

static void resting_irqs(void)
{
    // IRQ delivery continues on the shared TLMM line. Only the worker can defer reads.
    for (unsigned hz = 120; hz <= 240; hz += 120) {
        const uint64_t second = 1000000;
        uint64_t until = 0;
        unsigned reads = 0;
        for (unsigned i = 0; i < 60 * hz; ++i) {
            uint64_t now = i * second / hz;
            if (touch_rest_irq_due(until, now, true)) {
                ++reads;
                until = now + 3 * second;
            }
            CHECK(touch_rest_irq_due(until, now, false)); // the first open frame bypasses the gate
        }
        CHECK(reads == 20);
    }
    CHECK(touch_rest_irq_due(0, 0, true));
    CHECK(!touch_rest_irq_due(500, 499, true));
    CHECK(touch_rest_irq_due(500, 500, true));
    CHECK(touch_rest_irq_due(500, 501, true));
    CHECK(!touch_rest_irq_due(5, UINT64_MAX - 2, true));
    CHECK(touch_rest_irq_due(UINT64_MAX - 2, 5, true));
}

static void resting_retry(void)
{
    const uint64_t period = 3000000;
    CHECK(!touch_rest_deadline(100, period, 100, false, false, true));
    CHECK(!touch_rest_deadline(100, period, 100, true, true, false));
    CHECK(!touch_rest_deadline(100, period, 100, true, false, false));
    CHECK(touch_rest_deadline(100, period, 100, true, true, true) == 100 + period);
    CHECK(touch_rest_deadline(period - 10, period, 0, true, false, true) == period);
    CHECK(!touch_rest_deadline(period, period, 0, true, false, true));
    for (unsigned hz = 120; hz <= 240; hz += 120) {
        unsigned reads = 0;
        const uint64_t start = UINT64_MAX - 200;
        uint64_t until = 0;
        for (unsigned i = 0; i < 3 * hz; ++i) {
            uint64_t now = start + i * 1000000ull / hz;
            if (touch_rest_irq_due(until, now, true)) {
                ++reads;
                until = touch_rest_deadline(now, period, start, true, false, true);
            }
            CHECK(touch_rest_irq_due(until, now, false));
        }
        CHECK(reads == 12);
        CHECK(touch_rest_irq_due(until, start + period, true));
    }
}

int main(void)
{
    resting_retry();
    resting_irqs();
    open_passes();
    closing_lifts_once_then_drops();
    opening_passes_and_closing_again_lifts_again();
    closed_at_first_frame_lifts();
    lid_feed_close_lifts_once_open_rebuilds_once();
    lid_feed_closed_at_first_frame();
    lid_state_word();
    publish_suppresses_idle_zeros_and_preserves_tip_up();
    printf("checks %u\n", checks);
    return 0;
}

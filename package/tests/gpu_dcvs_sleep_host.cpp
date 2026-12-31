// SPDX-License-Identifier: BSD-2-Clause-Patent
// Run GpuPowerProbe's DCVS loop, display hints and PM callback on a virtual clock.
#include <cassert>
#include <cstdio>
#include <functional>
#include "GpuDcvsPolicy.h"
#include "GpuIfpc.h"
#include "ShengPowerPolicy.h"
#include "ThermalPolicy.h"

#define GP_RO_CONST
using wait_result_t = int;
using event_t = void *;
constexpr int THREAD_UNINT = 0, THREAD_CONTINUE_NULL = 0, THREAD_WAITING = 1, THREAD_AWAKENED = 2;
constexpr unsigned kMillisecondScale = 1000000;
static uint64_t now = 1000000, ticks, deadline;
static event_t waiting;
static void (*onRegister)();
static std::function<void(unsigned)> onWait;
static unsigned cpuHints, submits, reads, resumes;
static uint64_t mach_absolute_time() { return now; }
static void nanoseconds_to_absolutetime(uint64_t ns, uint64_t *out) { *out = ns; }
static void absolutetime_to_nanoseconds(uint64_t t, uint64_t *out) { *out = t; }
static void clock_interval_to_deadline(unsigned ms, unsigned scale, uint64_t *out) { *out = now + ms * scale; }
static void IOSleep(unsigned ms) { now += uint64_t(ms) * kMillisecondScale; onWait(ms); }
static int assert_wait_deadline(event_t event, int, uint64_t end) {
    assert(!waiting);
    waiting = event;
    deadline = end;
    if (onRegister) {
        const auto hook = onRegister;
        onRegister = nullptr;
        hook();
    }
    return THREAD_WAITING;
}
static void thread_wakeup(event_t event) { if (waiting == event) waiting = nullptr; }
static void *current_thread() { return nullptr; }
static void clear_wait(void *, int) { waiting = nullptr; }
static int thread_block(int) {
    assert(waiting && deadline > now);
    IOSleep(unsigned((deadline - now) / kMillisecondScale));
    if (!waiting) return THREAD_AWAKENED;
    waiting = nullptr;
    return 0;
}

struct IOLock { bool held = false; };
static void (*beforeLock)();
static void IOLockLock(IOLock *lock) {
    if (beforeLock) {
        const auto hook = beforeLock;
        beforeLock = nullptr;
        hook();
    }
    assert(!lock->held);
    lock->held = true;
}
static void IOLockUnlock(IOLock *lock) { assert(lock->held); lock->held = false; }
using thread_t = void *;
constexpr int KERN_SUCCESS = 0;
static unsigned starts, deallocations;
static void (*worker)(void *, wait_result_t);
static void *workerArg;
static int kernel_thread_start(void (*entry)(void *, wait_result_t), void *arg, thread_t *out) {
    worker = entry;
    workerArg = arg;
    ++starts;
    *out = &starts;
    return KERN_SUCCESS;
}
static void thread_deallocate(thread_t thread) {
    assert(thread == &starts);
    ++deallocations;
}
static unsigned bootArg(const char *, unsigned value) { return value; }
constexpr unsigned ShengGmuCore = 0, kGxStatus = 1, hfiWait = 0;
constexpr unsigned kGmuReg(unsigned reg) { return reg; }
struct ShengGmuIo {
    void *cookie = nullptr;
    int read32(void *, unsigned, unsigned reg, uint32_t *value) {
        ++reads;
        *value = reg == kGmuReg(0x1f844) ? uint32_t(ticks) : 0;
        return 0;
    }
    void write32(void *, unsigned, unsigned, uint32_t) {}
    void barrier(void *) {}
};
static struct { ShengGmuIo io; int hfi; } gColdDevice;
static unsigned (*ShengGmuPerfVote)(unsigned, unsigned *);
static IOLock *expectedLock;
static unsigned exchanges;
static bool rejectVote;
static int AdrenoHfiExchange(int *, int, const uint32_t *, int, int, int, uint32_t *, int, size_t *, uint32_t *error) {
    assert(expectedLock && expectedLock->held);
    ++exchanges;
    *error = rejectVote ? 1u : 0u;
    return 0;
}
enum { kIfpcFlagWanted, kIfpcFlagEnabled, kIfpcFlagLoadKeepalive, kIfpcFlagPaused, A740_CP_RB_RPTR, A740_CP_RB_WPTR };
static bool ifpcFlag(unsigned) { return false; }
static void ifpcPauseForLoad() { assert(false); }
static void ifpcResumeFromLoad() {}
static bool gxOn() { return false; }
static bool gmuAhbClean() { return false; }
static unsigned gpuRd(unsigned) { return 0; }
static void cancelSleep();
static bool cancelDuringSample;
static bool ringPendingNoMmio() {
    if (cancelDuringSample) {
        cancelDuringSample = false;
        cancelSleep();
    }
    return false;
}
static void gpuPerfTick(uint64_t) {}
static void boot_latency_record(uint32_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t) {}
static uint32_t native_gpu_perf_vote[2] = {1, 1};
static volatile uint32_t native_gpu_ifpc[12];
extern "C" volatile uint32_t sheng_bright_save __attribute__((weak_import));

#include "gpu_dcvs_prod.inc"

extern "C" {
volatile uint32_t sheng_system_sleeping, native_legacy_panel_off, native_external_display_active;
volatile uint32_t sheng_power_mode, sheng_thermal_pressure_level, sheng_bright_save;
uint32_t native_adreno_submit_count() { return submits; }
void sheng_cpufreq_note_display_wait() { ++cpuHints; }
void sheng_wait_for_resume() {
    assert(sheng_system_sleeping);
    ++resumes;
    sheng_system_sleeping = 0;
}
}

static void cancelSleep() {
    sheng_system_sleeping = 1;
    sheng_gpu_sleep_quiesce();
    sheng_system_sleeping = 0;
}

struct Stop {};
static void run() {
    try { worker(workerArg, 0); assert(false); } catch (const Stop &) {}
}

int main() {
    IOLock lock;
    // A failed lock allocation must leave both command producers disabled.
    startGpuDcvs();
    assert(!starts && !deallocations);
    native_gpu_perf_vote[0] = kGpuTop;
    cancelSleep();
    assert(!exchanges && native_gpu_perf_vote[0] == kGpuTop);

    expectedLock = gGpuHfiLock = &lock;
    startGpuDcvs();
    assert(starts == 1 && deallocations == 1 && worker == gpuDcvsThread && workerArg == &lock);
    native_gpu_perf_vote[0] = kGpuTop + 1;
    assert(gpuAppliedLevel(&lock, 1) == 1 && !lock.held);
    native_gpu_perf_vote[0] = kGpuTop;
    // A failed downvote keeps the last applied level. A later PM pass retries.
    rejectVote = true;
    cancelSleep();
    assert(exchanges == 1 && !lock.held && native_gpu_perf_vote[0] == kGpuTop);
    assert(native_gpu_dcvs[3] == 1 && !native_gpu_dcvs[2]);
    rejectVote = false;
    cancelSleep();
    assert(exchanges == 2 && !lock.held && native_gpu_perf_vote[0] == 1);
    assert(native_gpu_dcvs[1] == 1 && native_gpu_dcvs[2] == 1);
    unsigned step = 0;
    onWait = [&](unsigned ms) {
        assert(ms == 16);
        switch (step++) {
        case 0:
            ticks += 307200; // 16 ms fully busy at 19.2 MHz.
            break;
        case 1:
            assert(sheng_gpu_busy_pm == 1000 && native_gpu_perf_vote[0] == kGpuTop);
            // Both PM pairs finish before the thread next checks the sleep flag.
            for (unsigned i = 0; i < 2; ++i) {
                sheng_gpu_note_display_wait();
                sheng_system_sleeping = 1;
                sheng_gpu_sleep_quiesce();
                assert(!sheng_gpu_busy_pm && native_gpu_perf_vote[0] == 1);
                sheng_gpu_note_display_wait();
                sheng_system_sleeping = 0;
            }
            break;
        case 2:
            std::printf("cancel: busy=%u/1000 level=%u cpu hints=%u\n",
                        sheng_gpu_busy_pm, native_gpu_perf_vote[0], cpuHints);
            assert(!sheng_gpu_busy_pm && native_gpu_perf_vote[0] == 1);
            assert(!gDcvsLastDisplayWait && !gDcvsPendingDisplayWait && cpuHints == 2);
            ++submits; // New work alone must not reuse the old fence.
            break;
        case 3:
            assert(native_gpu_perf_vote[0] == 1 && !native_gpu_dcvs_extra[2]);
            ++submits;
            sheng_gpu_note_display_wait();
            break;
        case 4:
            assert(native_gpu_perf_vote[0] == kGpuTop && native_gpu_dcvs_extra[2] == 1);
            assert(cpuHints == 3);
            sheng_system_sleeping = 1;
            sheng_gpu_sleep_quiesce();
            break;
        case 5:
            assert(resumes == 1 && native_gpu_perf_vote[0] == 1 && !sheng_gpu_busy_pm);
            throw Stop{};
        default: assert(false);
        }
    };
    run();
    assert(step == 6 && !waiting && !lock.held && reads);
    // Interrupt a sample once while reading the ring and once just before
    // the governor obtains the HFI lock for an upward vote.
    const auto changes = native_gpu_dcvs[2];
    const auto votes = native_gpu_dcvs_log_count;
    step = 0;
    onWait = [&](unsigned ms) {
        assert(ms == 16 && native_gpu_perf_vote[0] == 1 && !sheng_gpu_busy_pm);
        assert(native_gpu_dcvs[1] == 1 && native_gpu_dcvs[2] == changes);
        assert(native_gpu_dcvs_log_count == votes);
        switch (step++) {
        case 0:
            ticks += 307200;
            cancelDuringSample = true;
            break;
        case 1:
            assert(!cancelDuringSample);
            ticks += 307200;
            beforeLock = cancelSleep;
            break;
        case 2:
            assert(!beforeLock && !lock.held);
            throw Stop{};
        default: assert(false);
        }
    };
    run();
    assert(step == 3);
    // A cancellation before the waiter publishes gDcvsArmed cannot wake it.
    // Recheck before blocking. Keep a new fence posted after the cancellation.
    step = 0;
    const auto early = native_gpu_dcvs_extra[1];
    const auto hints = cpuHints;
    onWait = [&](unsigned ms) {
        assert(ms == 16 && !gDcvsArmed && !waiting);
        if (!step++) {
            onRegister = [] {
                cancelSleep();
                sheng_gpu_note_display_wait();
            };
            return;
        }
        assert(!onRegister && cpuHints == hints + 1);
        assert(gDcvsPendingDisplayWait && gDcvsLastDisplayWait);
        assert(native_gpu_dcvs_extra[1] == early);
        throw Stop{};
    };
    run();
    assert(step == 2);
    std::puts("PASS GPU HFI unavailable, serialized votes, invalid level, rejection and retry");
    std::puts("PASS GPU DCVS short cancellations, fresh demand, full sleep, interrupted votes and wait registration");
}

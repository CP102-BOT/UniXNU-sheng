// SPDX-License-Identifier: BSD-2-Clause-Patent
// User-session menu extra. All sampling stops when the popover closes.
#import <AppKit/AppKit.h>
#import <dispatch/dispatch.h>
#include <mach/mach.h>
#include <sys/sysctl.h>
#include "CpuFreqSnapshot.h"
#include "MonitorMetrics.h"

using namespace sheng_monitor;

namespace {
struct Sample {
    std::optional<Ticks> ticks;
    std::optional<Memory> ram;
    std::optional<Performance> perf;
};

template <size_t N>
View readString(const char *name, char (&buffer)[N]) {
    size_t size = N;
    if (sysctlbyname(name, buffer, &size, nullptr, 0) || !size || size > N || buffer[size - 1]) return {};
    return {buffer, size - 1};
}

Sample readSample() {
    Sample s;
    const auto host = mach_host_self();
    host_cpu_load_info_data_t cpu{};
    mach_msg_type_number_t count = HOST_CPU_LOAD_INFO_COUNT;
    if (host_statistics(host, HOST_CPU_LOAD_INFO, reinterpret_cast<host_info_t>(&cpu), &count) == KERN_SUCCESS &&
        count == HOST_CPU_LOAD_INFO_COUNT) {
        s.ticks = Ticks{cpu.cpu_ticks[CPU_STATE_USER], cpu.cpu_ticks[CPU_STATE_SYSTEM],
                        cpu.cpu_ticks[CPU_STATE_NICE], cpu.cpu_ticks[CPU_STATE_IDLE]};
    }
    vm_statistics64_data_t vm{};
    count = HOST_VM_INFO64_COUNT;
    vm_size_t pageSize = 0;
    if (host_page_size(host, &pageSize) == KERN_SUCCESS &&
        host_statistics64(host, HOST_VM_INFO64, reinterpret_cast<host_info64_t>(&vm), &count) == KERN_SUCCESS &&
        count == HOST_VM_INFO64_COUNT && pageSize <= UINT32_MAX) {
        s.ram = memory(NSProcessInfo.processInfo.physicalMemory, uint32_t(pageSize), vm.internal_page_count,
                       vm.purgeable_count, vm.wire_count, vm.compressor_page_count);
    }
    mach_port_deallocate(mach_task_self(), host);
    char buffer[SHENG_CPUFREQ_SNAPSHOT_TEXT];
    s.perf = performance(readString("kern.unixnu_cpufreq", buffer));
    return s;
}

NSString *formatMHz(const std::optional<uint32_t> &khz) {
    return khz ? [NSString stringWithFormat:@"%.0f", *khz / 1000.0] : @"—";
}

NSString *systemVersion() {
    char buffer[1024];
    const auto xnu = xnuVersion(readString("kern.version", buffer));
    NSString *kernel = xnu.empty() ? @"—" : [[NSString alloc] initWithBytes:xnu.data()
        length:xnu.size() encoding:NSASCIIStringEncoding];
    const auto os = NSProcessInfo.processInfo.operatingSystemVersion;
    return [NSString stringWithFormat:@"macOS %ld.%ld.%ld    ·    XNU %@", (long)os.majorVersion,
            (long)os.minorVersion, (long)os.patchVersion, kernel];
}
} // namespace

@interface MonitorView : NSView
@end
@implementation MonitorView
- (BOOL)isFlipped { return YES; }
@end

@interface ShengMonitor : NSObject <NSApplicationDelegate, NSPopoverDelegate>
@end

@implementation ShengMonitor {
    NSStatusItem *_item;
    NSPopover *_panel;
    NSView *_content;
    NSTimer *_timer;
    NSUInteger _generation;
    BOOL _sampling;
    std::optional<Ticks> _last;
    NSTextField *_cpu, *_memory, *_compressed, *_mode, *_flags;
    NSTextField *_actual[3], *_requested[3];
    NSProgressIndicator *_cpuBar, *_memoryBar;
}

- (NSTextField *)label:(NSString *)text at:(CGFloat)y x:(CGFloat)x width:(CGFloat)w size:(CGFloat)size {
    NSTextField *label = [NSTextField labelWithString:text];
    label.font = [NSFont systemFontOfSize:size];
    label.frame = NSMakeRect(x, y, w, 22);
    label.lineBreakMode = NSLineBreakByTruncatingTail;
    [_content addSubview:label];
    return label;
}

- (NSTextField *)valueAt:(CGFloat)y x:(CGFloat)x width:(CGFloat)width {
    NSTextField *field = [self label:@"—" at:y x:x width:width size:13];
    field.alignment = NSTextAlignmentRight;
    field.font = [NSFont monospacedDigitSystemFontOfSize:13 weight:NSFontWeightMedium];
    return field;
}

- (NSProgressIndicator *)barAt:(CGFloat)y {
    NSProgressIndicator *bar = [[NSProgressIndicator alloc] initWithFrame:NSMakeRect(18, y, 310, 10)];
    bar.indeterminate = NO;
    bar.minValue = 0;
    bar.maxValue = 100;
    bar.controlSize = NSControlSizeSmall;
    [_content addSubview:bar];
    return bar;
}

- (void)applicationDidFinishLaunching:(NSNotification *)notification {
    _item = [NSStatusBar.systemStatusBar statusItemWithLength:NSVariableStatusItemLength];
    NSStatusBarButton *button = _item.button;
    button.image = [NSImage imageWithSystemSymbolName:@"waveform.path.ecg" accessibilityDescription:@"系统监控"];
    if (!button.image) button.title = @"系统监控";
    button.toolTip = @"UniXNU 系统监控";
    button.target = self;
    button.action = @selector(toggle:);

    _content = [[MonitorView alloc] initWithFrame:NSMakeRect(0, 0, 346, 410)];
    [self label:@"系统监控" at:15 x:18 width:170 size:17].font = [NSFont boldSystemFontOfSize:17];
    NSTextField *cadence = [self label:@"每秒刷新" at:19 x:224 width:104 size:12];
    cadence.alignment = NSTextAlignmentRight;
    cadence.textColor = NSColor.secondaryLabelColor;
    [self label:@"CPU 使用率" at:52 x:18 width:130 size:13];
    _cpu = [self valueAt:52 x:152 width:176];
    _cpuBar = [self barAt:74];
    [self label:@"内存占用（估算）" at:96 x:18 width:130 size:13];
    _memory = [self valueAt:96 x:146 width:182];
    _memoryBar = [self barAt:118];
    _compressed = [self label:@"" at:135 x:18 width:310 size:12];
    _compressed.textColor = NSColor.secondaryLabelColor;

    [self label:@"性能释放" at:168 x:18 width:96 size:14].font = [NSFont boldSystemFontOfSize:14];
    _mode = [self valueAt:168 x:110 width:218];
    [self label:@"CPU 簇" at:198 x:18 width:100 size:12].textColor = NSColor.secondaryLabelColor;
    [self valueAt:198 x:128 width:92].stringValue = @"实测 MHz";
    [self valueAt:198 x:236 width:92].stringValue = @"请求 MHz";
    NSArray<NSString *> *names = @[@"A510 × 3", @"A715/A710 × 4", @"X3 × 1"];
    for (unsigned i = 0; i < 3; ++i) {
        const CGFloat y = 221 + i * 22;
        [self label:names[i] at:y x:18 width:118 size:13];
        _actual[i] = [self valueAt:y x:128 width:92];
        _requested[i] = [self valueAt:y x:236 width:92];
    }
    _flags = [self label:@"" at:292 x:18 width:310 size:12];
    _flags.textColor = NSColor.secondaryLabelColor;
    NSBox *separator = [[NSBox alloc] initWithFrame:NSMakeRect(18, 320, 310, 1)];
    separator.boxType = NSBoxSeparator;
    [_content addSubview:separator];
    NSString *source = [NSBundle.mainBundle objectForInfoDictionaryKey:@"UniXNUSource"];
    [self label:source ?: @"UniXNU 源码版本未知" at:333 x:18 width:310 size:12].toolTip = source;
    [self label:systemVersion() at:353 x:18 width:310 size:12].textColor = NSColor.secondaryLabelColor;
    NSButton *quit = [NSButton buttonWithTitle:@"退出监控" target:NSApp action:@selector(terminate:)];
    quit.frame = NSMakeRect(234, 374, 100, 29);
    [_content addSubview:quit];
    [self label:@"收起面板即停止采样" at:379 x:18 width:205 size:12].textColor = NSColor.secondaryLabelColor;

    NSViewController *controller = [NSViewController new];
    controller.view = _content;
    _panel = [NSPopover new];
    _panel.contentViewController = controller;
    _panel.contentSize = _content.frame.size;
    _panel.behavior = NSPopoverBehaviorTransient;
    _panel.delegate = self;
    NSNotificationCenter *center = NSWorkspace.sharedWorkspace.notificationCenter;
    for (NSString *name in @[NSWorkspaceWillSleepNotification, NSWorkspaceScreensDidSleepNotification,
                             NSWorkspaceSessionDidResignActiveNotification]) {
        [center addObserver:self selector:@selector(suspend:) name:name object:nil];
    }
}

- (void)render:(const Sample &)s {
    auto percent = _last && s.ticks ? cpuPercent(*_last, *s.ticks) : std::nullopt;
    _last = s.ticks;
    _cpu.stringValue = percent ? [NSString stringWithFormat:@"%.1f%%", *percent] : (s.ticks ? @"采样中…" : @"—");
    _cpuBar.hidden = !percent;
    _cpuBar.doubleValue = percent.value_or(0);
    const double gib = 1073741824.0;
    _memoryBar.hidden = !s.ram;
    _memoryBar.doubleValue = s.ram ? 100.0 * s.ram->used / s.ram->physical : 0;
    _memory.stringValue = s.ram ? [NSString stringWithFormat:@"%.2f / %.2f GiB",
        s.ram->used / gib, s.ram->physical / gib] : @"—";
    _compressed.stringValue = s.ram ? [NSString stringWithFormat:@"其中压缩内存 %.2f GiB",
        s.ram->compressed / gib] : @"压缩内存暂不可用";

    bool turbo = false;
    for (unsigned i = 0; i < 3; ++i) {
        const auto d = s.perf ? s.perf->domain[i] : Cluster{};
        _actual[i].stringValue = formatMHz(d.stateKHz);
        _requested[i].stringValue = formatMHz(d.voteKHz);
        turbo |= d.turboRequested;
    }
    if (s.perf) {
        const auto &p = *s.perf;
        NSString *mode = @[@"自动", @"低电量", @"高性能"][p.powerMode];
        _mode.stringValue = [NSString stringWithFormat:@"%@   ·   热压力 L%u", mode, p.thermalLevel];
        _flags.stringValue = [NSString stringWithFormat:@"输入加速 %@   ·   帧保频 %@   ·   睿频请求 %@",
            p.inputBoost ? @"开" : @"关", p.frameFloor ? @"开" : @"关", turbo ? @"有" : @"无"];
    } else {
        _mode.stringValue = @"—";
        _flags.stringValue = @"UniXNU 调频快照不可用或已过期";
    }
}

- (void)refresh:(NSTimer *)timer {
    if (_sampling || !_timer || !_panel.shown) return;
    _sampling = YES;
    const NSUInteger generation = _generation;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        const Sample result = readSample();
        dispatch_async(dispatch_get_main_queue(), ^{
            self->_sampling = NO;
            if (generation == self->_generation && self->_timer && self->_panel.shown)
                [self render:result];
        });
    });
}

- (void)toggle:(NSStatusBarButton *)sender {
    if (_panel.shown) {
        [_panel close];
        return;
    }
    [self render:Sample{}];
    [_panel showRelativeToRect:sender.bounds ofView:sender preferredEdge:NSRectEdgeMinY];
}

- (void)popoverDidShow:(NSNotification *)notification {
    [_timer invalidate];
    _timer = [NSTimer scheduledTimerWithTimeInterval:1.0 target:self selector:@selector(refresh:) userInfo:nil repeats:YES];
    _timer.tolerance = 0.1;
    [self refresh:_timer];
}

- (void)stopSampling {
    [_timer invalidate];
    _timer = nil;
    ++_generation;
    _last.reset();
}

- (void)popoverWillClose:(NSNotification *)notification {
    [self stopSampling];
}

- (void)suspend:(NSNotification *)notification {
    [self stopSampling];
    [_panel close];
}
@end

int main() {
    @autoreleasepool {
        NSApplication *app = NSApplication.sharedApplication;
        __attribute__((objc_precise_lifetime)) ShengMonitor *monitor = [ShengMonitor new];
        app.delegate = monitor;
        [app run];
    }
    return 0;
}

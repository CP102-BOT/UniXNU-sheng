# CHARGING-FIX — Xiaomi fast-charging repair on sheng (v3 / v4)

> Device: Xiaomi Pad 6S Pro 12.4 (sheng, 8 GB / 256 GB, CN retail)
> System: UniXNU macOS 27.3 (profile `26C5035r`)
> Result: **slow charging / draining-while-charging is fixed.** Measured 51 s per 1 %
> of battery (baseline ~135 s, about 2.6×), PD 120 W contract negotiated, the full
> authentication chain completes, both charge pumps run, and Apple ID / desktop /
> Wi-Fi show no regression.

---

## 1. Problem and baseline (before the fix)

The stock 120 W adapter charged at only about 10 W under macOS, and with the
screen on the battery **discharged faster than it charged**:

| Field | Baseline value |
|---|---|
| Battery net current `ma` | 2458 mA (historical) / 1470–1985 mA (idle measured) |
| Input limit `icl/max` | 1600 / 2700 |
| VBUS `mv` | ~8600 (8.6 V) |
| Adapter capability `w` | 33 |
| `charger-auth` | `state=0 attach=0 read=0 write=0` (state machine never started) |
| `charger-pd` | all -1 (no PD negotiation) |

## 2. Root causes (three layers, each located on hardware)

### L1 — Property-table version mismatch (once killed charging entirely)
Upstream PR #323 was written against the **shifted** board property table of
OS3.0 (all registers −1), while this device's charger firmware uses the
**legacy** table. Evidence: the legacy opcodes read plausible gauge values
(`g1=52000/4603000` in µAh) while the shifted opcodes read garbage
(`g1=0/163000`). The shifted build (`a027a9b`) showed `charger: on=0 mv=44`,
discharging, UCSI `stat=0` — charging dead.

### L2 — Cable detection relied on UCSI bit19, which this firmware never sets
The old code used `connected = status>>19 & 1`; on this device that bit is
always 0, so `sheng_charge_auth_observe` was never called, the authentication
state machine issued zero requests (`attach=0 read=0 write=0`), and the port
stayed on the 33 W slow path. **This is the direct cause of slow charging.**

### L3 — Port-type filter dropped this adapter (target of v4)
Even with v3 (observe driven by `BmUsbOnline`), `sheng_charge_auth_observe`
only accepted `usb_type ∈ {6,7,8}` (PD types); this device's
`sheng_battmgr_port` returns **132 (0x84, HVDCP3 Class B per
qti_battery_charger)**, so even with `enabled=1` there were zero requests.
(Note: the diagnostic field `charger-auth.attach` is the **authentication
session generation**, not the physical connection — do not misread it.)

## 3. Changes

### v3 (commit `12beaa1`, 10 files, +703/−358)
- **Full protocol-layer revert to `c40ebe0`**: board property table
  (`0x8a/0x8b/0xa6/0xa7/0x33/0x18/0xa5`, `INPUT_SUSPEND=0x2a`), wire opcodes
  (`0x11/0x16/0x12/0x14/0x13`, VDM base `0x0c+`), state enums and timing
  constants — all restored to the values this firmware speaks; PR #323's
  shifted protocol layer (pd_pending / unlock sequence) removed entirely.
- **Behaviour improvements kept**: PMIC-online cable detection, plug/unplug
  timing and timeout convergence, battery snapshot (dual-gauge µAh, percentage
  basis), input-limit debounce (PD evidence first, two-sample window, three
  retries).

### v4 (commit `0e8f42c`, 8 files, +325/−24)
- `ShengBattery.cpp`: new classification branch — requires PMIC online, not a
  source role, USB type 1/2, DCP2, board type 132 and VBUS ≥ 6500 mV
  simultaneously; an existing PD classification still wins.
- `ShengChargeAuth.c/.h`: the new branch runs **dual-gauge legacy-table
  authentication** (gauge check / challenge / digest / mark; stops on any
  failure, timeout or unconfirmed write) and reads legacy-table diagnostics on
  success; the HVDCP branch performs no data-role swap, VDM or current raise;
  a new USB_GET prop11 read is recorded as `usb_real` (firmware support
  unverified).
- `BootDiagExport.c`: the `charger-auth` line gains **`enabled` / `mode` /
  `usb_real`** fields (mode: 0 idle, 1 gauges only, 2 PD path).
- Tests: `charge_cable_host.cpp` etc.; host regression includes 4500
  classification combinations.

## 4. Verification evidence

### Host side (gates on every build)
- `verify_invariants.py`: 44/44 golden-constant invariants (prevents the
  property table from ever shifting again)
- `build/charge-port/charge-local-v3/check-local.sh`: battery 57024+25,
  charge thermal 227+13, power policy 8441+44, Class B dual-gauge simulation
  (`gauges=3 read=20 write=4 valid=7fff`), 4500 observe combinations,
  observeCable 1000 combinations — all green
- arm64e object build + 26/26 charge-interface symbol match

### Device side (CI19 = `0e8f42c`, RAM-verified then flashed to boot_a)
Timeline sampling (stock 120 W direct-plugged, 70 % battery segment):

| Field | Slow baseline | T+45 s | T+180 s |
|---|---|---|---|
| Battery `ma` | 2458 | 3359 | **4239** |
| `icl/max` | 1600/2700 | **6000/6000** | 6000/6000 |
| VBUS `mv` | 8600 | 16621 | **16905** |
| `w` | 33 | **120** | 120 |
| PD | none | `watts=120 fast=1 svid=2717` | same |
| `charger-auth` | never started | `mode=2 state=16(ChargeDone) gauges=3 adapter=1` | `read=146 write=13 errors=0` |
| Charge pumps | dead | `ok=1/1` (690/684 mA @16.9 V dual pump) | same |
| Battery | — | 68 % | 70 % |

- `device_test.py` verdict: **PASS-FASTCHARGE** (ma ≥ 3500)
- Stopwatch: **51 s per 1 %** (≈6.5 A equivalent / ≈70 % per hour; baseline
  ~135 s per 1 % — about 2.6× faster)
- Post-flash cold-boot re-check: 87 % still `ma=3366` (normal CC→CV taper),
  `charge_limit=0`, Wi-Fi auto-reconnect, **Apple ID sign-in preserved**,
  desktop and touch normal

## 5. Known boundaries (future work)

1. **Nominal 120 W not fully reached**: battery-side intake ~17.6 W
   (4.16 V × 4.24 A). Testing happened at 68–70 % (late curve); peaks must be
   re-measured at **20–40 %**; true input power needs a **hardware power
   meter** (`charger.w` is a capability field, not a meter; `charger.mv=16905
   ma=69` looks like a field-basis error under PD high voltage).
2. **DCP2/132 branch not covered on hardware**: this 120 W head takes the PD
   path (mode=2); mode=1 needs a non-PD charger or cable.
3. `usb_real=-1`: USB_GET prop11 not obtained; firmware support unverified.
4. pct basis: 51 s/1 % is faster than 4239 mA theory (78 s/1 %); percentage
   computation needs review.

## 6. Build and rollback

- Code: fork `charge-port` branch, v3=`12beaa1`, v4=`0e8f42c` (CI run #19
  artifact, seed preserved, `aks-keybag=0`, Data UUID unchanged)
- Gates: `verify_invariants.py` → `check-local.sh` → dual-toolchain compile →
  RAM boot → `device_test.py` verdict → only then `fastboot flash boot_a`
- **Rollback**: `fastboot flash boot_a boot-8gb-aksfix.img` (the historical
  stable image — slow charging but fully functional)
- Iteration log and data exchange: `GPT-EXCHANGE.md`; golden constants:
  `GOLDEN-REFERENCE.md`

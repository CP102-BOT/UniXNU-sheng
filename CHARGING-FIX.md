# CHARGING-FIX — sheng 快充修复说明（v3 / v4）

> 设备：小米平板 6S Pro 12.4（sheng，8GB/256GB，国行）
> 系统：UniXNU macOS 27.3（profile `26C5035r`）
> 结论：**慢充/越充越掉已修复**。实测每 1% 电量 51 秒（慢充基线约 135 秒，约 2.6 倍），
> PD 120W 协商达成、认证链完整跑通、双充电泵工作，且 Apple ID/桌面/Wi-Fi 无回归。

---

## 1. 问题与基线（修复前）

原装 120W 充电器在 macOS 下只能以约 10W 慢充，亮屏使用时**耗电比充得快**：

| 字段 | 基线值 |
|---|---|
| 电池净电流 `ma` | 2458 mA（历史）/ 1470–1985 mA（待机实测） |
| 输入限流 `icl/max` | 1600 / 2700 |
| VBUS `mv` | ~8600（8.6V） |
| 适配器能力 `w` | 33 |
| `charger-auth` | `state=0 attach=0 read=0 write=0`（认证状态机从未启动） |
| `charger-pd` | 全部 -1（无 PD 协商） |

## 2. 根因（三层，逐层实机定位）

### L1 — 属性表版本错配（曾导致充电完全中断）
上游 PR #323 按「OS3.0 移位后的板级属性表」编写（寄存器整体 -1），而本机充电固件
使用**旧表**。证据：旧 opcode 仪表读数 `g1=52000/4603000`（uAh，合理），
移位 opcode 读出 `g1=0/163000`（垃圾值）。用错表的 `a027a9b` 实机表现：
`charger: on=0 mv=44`、放电、UCSI `stat=0` —— 充电被打死。

### L2 — 连接检测依赖本机不置位的 UCSI bit19（认证从不启动）
旧代码 `connected = status>>19 & 1`，本机 UCSI 该位恒为 0 →
`sheng_charge_auth_observe` 从不被调用 → 认证状态机零请求
（`attach=0 read=0 write=0`）→ 永远停留在 33W 档慢充。
**这是"充电慢"的直接原因。**

### L3 — 端口类型筛选挡掉本机适配器（v4 修复目标）
v3 虽改用 `BmUsbOnline` 驱动 observe，但 `sheng_charge_auth_observe` 只接受
`usb_type ∈ {6,7,8}`（PD 类型）；本机 `sheng_battmgr_port` 返回 **132（0x84 =
qti_battery_charger 标注的 HVDCP3 Class B）** → 即使 `enabled=1` 也零请求。
（诊断字段 `charger-auth.attach` 的语义是**认证会话代数**，不是物理连接，勿误读。）

## 3. 修复内容

### v3（commit `12beaa1`，10 文件 +703/-358）
- **协议层全量回退 c40ebe0**：板级属性表（`0x8a/0x8b/0xa6/0xa7/0x33/0x18/0xa5`、
  `INPUT_SUSPEND=0x2a`）、线上操作码（`0x11/0x16/0x12/0x14/0x13`、VDM 基址 `0x0c+`）、
  状态枚举与时序常量——全部恢复为与本机固件一致的旧值；PR 的移位协议层
  （pd_pending/解锁序列）整体移除。
- **行为改进（保留）**：PMIC-online 连接检测、插拔时序与超时收敛、
  电量快照（双电芯 uAh、百分比口径）、限流防抖（PD 证据优先、两轮样本、三次重试）。

### v4（commit `0e8f42c`，8 文件 +325/-24）
- `ShengBattery.cpp`：新增分类分支——PMIC 在线、非供电方向、USB type 1/2、
  DCP2、板级类型 132、VBUS ≥ 6500mV 同时满足才进入；已有 PD 分类优先。
- `ShengChargeAuth.c/.h`：新分支执行**双电量计旧表认证**
  （gauge check/challenge/digest/mark，失败/超时/写未确认即停），
  成功后读旧表诊断；HVDCP 分支不做数据角色交换/VDM/提流；
  新增 USB_GET prop11 读数记为 `usb_real`（固件支持性待验证）。
- `BootDiagExport.c`：`charger-auth` 行新增 **`enabled` / `mode` / `usb_real`**
  字段（mode：0 空闲、1 仅电量计、2 PD 路径）。
- 测试：`charge_cable_host.cpp` 等，主机回归含 4500 组分类组合。

## 4. 验证证据

### 主机侧（每次构建的门禁）
- `verify_invariants.py`：44/44 黄金常量不变量（防属性表再次错位）
- `build/charge-port/charge-local-v3/check-local.sh`：电池 57024+25、充电温控 227+13、
  电源策略 8441+44、Class B 双电量计模拟（`gauges=3 read=20 write=4 valid=7fff`）、
  4500 组观测组合、observeCable 1000 组合 —— 全绿
- arm64e 对象编译 + 26/26 充电接口符号匹配

### 实机侧（CI19 = `0e8f42c`，RAM 验证后固化 boot_a）
时序采样（原装 120W 直插，70% 电量段，`D:\unixnu-b\round3-samples\20261231-172838\`）：

| 字段 | 慢充基线 | T+45s | T+180s |
|---|---|---|---|
| 电池 `ma` | 2458 | 3359 | **4239** |
| `icl/max` | 1600/2700 | **6000/6000** | 6000/6000 |
| VBUS `mv` | 8600 | 16621 | **16905** |
| `w` | 33 | **120** | 120 |
| PD | 无 | `watts=120 fast=1 svid=2717` | 同左 |
| `charger-auth` | 从不启动 | `mode=2 state=16(ChargeDone) gauges=3 adapter=1` | `read=146 write=13 errors=0` |
| 充电泵 | 死 | `ok=1/1`（690/684mA @16.9V 双泵） | 同左 |
| 电量 | — | 68% | 70% |

- 判定脚本 `device_test.py`：**PASS-FASTCHARGE**（ma ≥ 3500）
- 用户秒表：**51 秒/1%**（等效约 6.5A/约 70% 每小时；慢充基线约 135 秒/1%，约 2.6 倍）
- 固化后冷启动复验：87% 电量仍 `ma=3366`（CC→CV 正常回落）、`charge_limit=0`、
  Wi-Fi 自动回连、**Apple ID 登录保持**、桌面/触控正常

## 5. 已知边界（后续迭代方向）

1. **标称 120W 未满血**：电池侧实收约 17.6W（4.16V×4.24A）。测试时电量已 68–70%
   （曲线后段），峰值需在 **20–40% 电量段**重测；真输入功率需**实体功率计**
   （`charger.w` 是能力字段不是电表；`charger.mv=16905 ma=69` 在 PD 高压下疑似口径异常）。
2. **DCP2/132 分支未获实机覆盖**：本机 120W 头走 PD 路径（mode=2），
   mode=1 分支需非 PD 充电器/线材才能触发。
3. `usb_real=-1`：USB_GET prop11 未取得，固件支持性待验证。
4. pct 口径：51 秒/1% 高于 4239mA 的理论值（78 秒/1%），百分比计算待复核。

## 6. 构建与回滚

- 代码：fork `charge-port` 分支，v3=`12beaa1`、v4=`0e8f42c`（CI run#19 产物
  `sheng-macos-27-16k`，种子 preserved、`aks-keybag=0`、Data UUID 一致）
- 门禁：`python3 verify_invariants.py` → `check-local.sh` → 双工具链编译 →
  RAM 启动 → `device_test.py` 判定 → 通过才 `fastboot flash boot_a`
- **回滚**：`fastboot flash boot_a D:\unixnu-artifacts\sheng-macos-27-16k\boot-8gb-aksfix.img`
  （慢充但全功能的历史稳定镜像）
- 数据交换与迭代记录：`GPT-EXCHANGE.md`；黄金常量：`GOLDEN-REFERENCE.md`

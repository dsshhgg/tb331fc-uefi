# 09 — BCD 元素清单：TB331FC（ARM64 / Mu-v8 / WinPE ramdisk）上真正影响早期启动与可见性的项

- 日期：2026-12-01（Asia/Shanghai）
- 性质：**只读离线分析**。未连接平板、未跑 adb/fastboot/EDL、未刷写、未改动任何镜像/WIM/固件；所有 `bcdedit` 操作都只发生在 `_bcd-lab\` 下的 **BCD 副本**上，源 BCD（`internal-esp\BCD_extracted`）与源镜像一律只读。
- 症状前提：链载 `BOOTAA64.EFI` → `\EFI\Microsoft\Boot\BCD` → `winload.efi` 之后，屏幕停在 **Windows logo + 转圈**，无错误码。
- 基线 BCD：`internal-esp\BCD_extracted`（16,384 B）——语义与微软 ARM64 WinPE 原版等价，只有 `timeout 5` 与 `description` 两处装饰性差异（与 `windows-v8-usb-debug\REPORT-BCD-WIM.md` §3.2 的逐行比对一致）。
- 证据分级：
  - **【实测】** 在分析主机（Windows 11，`bcdedit 10.0.26100`）上对离线 BCD 副本实际执行并读回；
  - **【文档】** 取自 Microsoft Learn 的 `BCDEdit /set` 页、分析主机上的 `bcdedit /?` 帮助；
  - **【推断】** 由文档语义 + 设备 ACPI/驱动现状推出，未在设备上验证；
  - **【未证】** 必须上机才能定。
- 相邻文档接口：`04-memmap.md`（内存图）、`05-display.md`（BasicDisplay/bootvid）、`08-wim.md`（WIM 选择）、`10-dt.md`（GIC/timer 对照）、`11-debug.md`（调试通道）、`12-marker.md`（PE 用户态检测）。本文不重复其论证，只取结论。
- 术语：**“设备/平板”= TB331FC**；**“分析主机”= 跑 bcdedit 的 Windows 11 PC**；下文“本机”在硬件/固件语境指平板，bcdedit 相关一律写“分析主机”。

---

## 0. 结论先行

1. **这份 BCD 没有配错。** 当前 BCD 里与这 24 项相关的只有 `bootmenupolicy Standard`、`detecthal Yes`、`winpe Yes`、`ems No` 四项，且都与微软 ARM64 原版一致；**没有一个"改了就能修好"的必选项**。能动的只有诊断开关。
2. **在 ARM64 + WinPE + 本机条件下，真正可能改变"winload 之后"行为的只有 `numproc`（或 `onecpu`）一个**。`truncatememory`/`removememory` 在本机是**空操作或毒药**（§2.1）；`safeboot`/`vga`/`winpe No` 是有害项；`detecthal`/`halbreakpoint`/`usefirmwarepcisettings`/`novesa` 是 x86 遗留（no-op）；`ems`/`bootems`/`debug`/`debugtype`/`baudrate` 因**没有任何可用传输**而无意义；`firstboot` 在本版本 bcdedit 上**根本写不进去**。
3. **① 能上屏的手段只有 5 类 + 1 个禁止项**：`sos`、`nocrashautoreboot`、`driverloadfailurepolicy Fatal`（内核侧，依赖 Inbv）；`bootstatuspolicy DisplayAllFailures`、`booterrorux` / `bootshutdowndisabled`（bootmgr 侧，只在**下一次启动**生效）；`bootmenupolicy Legacy` + `{bootmgr} displaybootmenu Yes` 提供可交互菜单。**`quietboot` 必须保持关闭**，开着会连 bugcheck 文字一起屏蔽。
4. **② 在 BCD 层面无解。** `bootlog on` 只写 `%WINDIR%\ntbtlog.txt`，WinPE 里就是 `X:\Windows\ntbtlog.txt`——ramdisk，掉电即失，而且文件要到启动后期才写出。本机又**没有任何 Windows 可写的块设备**（无 eMMC/UFS/SD/USB 主机驱动），所以平铺、崩溃转储、日志重定向全部不成立。真正可行的只有两条，且都超出 BCD：**KDNET-EEM-USB**（传输 `kd_8003_5143.dll` 已随 WinPE 自带，缺的是固件 DBG2 + DWC3 device 模式）与**自写 BOOT_START 观测驱动**（BCD 只需 `testsigning on` + `nointegritychecks on` 开门）。
5. **建议的 3 个实验组合**（均已写成 16,384 B 的合法 BCD 并读回验证，见 §6）：**A 单核+全观测**（`numproc 1` + `sos`/`nocrashautoreboot`/`bootlog`）→ **B 可见性校准**（错误屏/菜单/蓝屏留字全开，不含因果项）→ **C 自签名观测驱动前置**（`testsigning` + `nointegritychecks` + 观测，配合 `11-debug.md` ⑥的帧缓冲/rampstore 驱动）。顺序 **A → B → C**；`truncatememory` 不刷。
6. **每次刷写前先确认一件事**：卡在转圈时 **spinner 是否还在动**（【推断】）。还在动 ⇒ 内核 Inbv/定时器活着，是"某个等待被阻塞"；完全定格 ⇒ 更接近 IRQ 关闭下的硬冻结（PSCI `CPU_ON` 形态）。这一条观测比任何 BCD 开关都更能收缩假设空间（见 §4.4）。

---

## 0.5 一页速查：24 项怎么用

标记：**【可试】**＝值得单独实验；**【观测】**＝只影响"能否看见/留住"信息；**【前置】**＝为别的通道开门；**【无用】**＝no-op/无意义；**【禁止】**＝会变糟。

| 元素 | 判定 | 关键理由 |
|---|---|---|
| `numproc` | **【可试】** | 唯一能一刀切开"AP bring-up/PSCI"的因果旋钮 |
| `truncatememory` | **【禁止】** | 本机内存图 < 2 GiB，2/3 GiB 值是空操作；小值是毒药 |
| `removememory` | **【禁止】** | 638 MiB 总量，移除任何可观数量都会抽掉 ramdisk 底座 |
| `bootlog` | **【观测】** | 只写 `X:\Windows\ntbtlog.txt`（ramdisk），且后期才落盘 |
| `bootux` | **【无用】** | 帮助标注 `(Defunct.)` |
| `bootmenupolicy` | **【观测】** | Legacy 给 F8/菜单；需键盘 |
| `bootstatuspolicy` | **【观测】** | `DisplayAllFailures` 让下一次启动显示错误（跨重启唯一可见通道） |
| `optionsedit` | **【无用】** | F10 编辑器，需键盘 |
| `firstboot` | **【无用】** | 分析主机的 bcdedit 直接拒绝写入 |
| `ems` | **【无用】** | COM 端口模型；ARM64 无 I/O 端口、无 UART |
| `bootems` | **【无用】** | 同上 |
| `debug` | **【禁止】/条件** | 无传输时会卡在调试器初始化；只有 §5.3 落地后才可开 |
| `debugtype` | **【前置】** | 只有 `NET` + DBG2(0x8003/0x5143) 这条路有潜力 |
| `baudrate` | **【无用】** | 无串口 |
| `testsigning` | **【前置】** | 自签名观测驱动能加载（本机无 SB） |
| `nointegritychecks` | **【前置】** | 同上，更宽 |
| `winpe` | **必须保持 Yes** | 改 No 只会丢 PE 语义 |
| `detecthal` | **【无用】** | x86 遗留；微软 ARM64 原版媒体也是 Yes |
| `halbreakpoint` | **【无用】/风险** | 无调试器时可能 brk 崩溃 |
| `usefirmwarepcisettings` | **【无用】** | 无 BIOS、无 PCI 根桥 |
| `novesa` | **【无用】** | 无 VESA；帮助标 Defunct |
| `highestmode` | **【观测】** | 可能改变 GOP 模式/画面几何，不修卡死 |
| `vga` | **【禁止】** | 无 VGA；可能黑屏 |
| `safeboot` | **【禁止】** | PE 无安全模式清单，可能更早失败 |

补充项里值得单独记的：`sos`【观测·首选】、`nocrashautoreboot`【观测】、`driverloadfailurepolicy Fatal`【观测·半因果】、`booterrorux`/`bootshutdowndisabled`【观测·bootmgr 级】、`quietboot`【禁止】、`hypervisorlaunchtype Off`【可试·第 4 刷】。

---

## 1. 基线与"生效阶段"

### 1.1 当前 BCD 的全部元素【实测读回】

| 对象 | 元素 | 值 |
|---|---|---|
| `{bootmgr}` | description / locale / inherit / default / displayorder / timeout | `Windows Boot Manager` / `en-US` / `{globalsettings}` / `{default}` / `{default}` / `5` |
| `{default}`（GUID `{7619dcc9-fafe-11d9-b411-000476eba25f}`） | device / osdevice | `ramdisk=[boot]\sources\boot.wim,{7619dcc8-…}` ×2 |
| 同上 | path / systemroot / description / locale / inherit | `\windows\system32\boot\winload.efi` / `\windows` / `WinPE ARM64 (M3 boot test)` / `en-US` / `{bootloadersettings}` |
| 同上 | **bootmenupolicy / detecthal / winpe / ems** | `Standard` / `Yes` / `Yes` / `No` |
| `{emssettings}` | bootems | `No` |
| `{dbgsettings}` | debugtype / debugport / baudrate | `Serial` / `1` / `115200`（**仅"设置"，调试器未启用**） |
| `{hypervisorsettings}` | hypervisordebugtype / port / baudrate | `Serial` / `1` / `115200`（同样只是设置） |
| `{7619dcc8-…}` | ramdisksdidevice / ramdisksdipath | `boot` / `\boot\boot.sdi` |

> 结论：`debug`、`bootdebug`、`testsigning`、`nointegritychecks`、`numproc`、`truncatememory`、`bootlog`、`sos`、`nocrashautoreboot` **全部不存在**（＝默认关）。当前 BCD 就是"标准 WinPE 项"。

### 1.2 决定"哪些元素有意义"的六条硬约束

| # | 事实 | 出处 | 对 BCD 的含义 |
|---|---|---|---|
| 1 | v8 `ENABLE_SECUREBOOT=0`（不验签、无 PK/KEK/db） | `windows-v8-usb-debug\REPORT-BCD-WIM.md` §5.4；构建脚本 | `testsigning`/`nointegritychecks` **能生效**（若开 Secure Boot 会被忽略） |
| 2 | ACPI 只有 6 张表：DSDT/SSDT/APIC/FACP/GTDT/PPTT，**无 DBG2、无 SPCR** | `11-debug.md` §1.3；`acpi-win-compat` §0.2 | 串口/EMS 无描述；KDNET-EEM 缺 DBG2 条目 |
| 3 | 无 PCI 根桥（无 PNP0A03/A08、无 MCFG）；`URS0\USB0` 无 `_HID` | `winpe-drivers SUMMARY` §0 | `usefirmwarepcisettings` 无对象；KDUSB 无控制器 |
| 4 | Windows 侧**没有任何可写块设备**（无 eMMC/UFS/SD/USB 主机驱动；PE 只有 ramdisk `X:`） | `11-debug.md` §6；`SUMMARY` §0 | 平铺、崩溃转储、日志重定向全部不成立 |
| 5 | v8 内存图只描述 `0x40000000–0x67E00000`（638 MiB），`EfiConventionalMemory` 仅 69 MiB | `04-memmap.md` §0 | `truncatememory` 的 2/3 GiB 值裁不到东西；更小值会切掉 ramdisk |
| 6 | NVRAM 不持久（`PcdEmuVariableNvModeEnable=TRUE`，无 FVB） | `SUMMARY` §0-7 | **BCD 必须写回 FAT 镜像**，`bcdedit /enum firmware`/NVRAM 改动不持久 |

### 1.3 元素生效阶段（决定"对本次症状有没有可能"）

| 阶段 | 消费者 | 在这一阶段生效的元素 | 对"winload 之后卡住"的意义 |
|---|---|---|---|
| bootmgr（选条目、读 BCD/WIM/SDI、装 ramdisk） | `bootmgfw.efi` | `displaybootmenu`、`timeout`、`bootmenupolicy`、`optionsedit`、`bootstatuspolicy`、`booterrorux`、`bootshutdowndisabled`、`bootems`、`bootdebug`(bootmgr) | **只能观测/校准**：这一阶段已经过去了，改它不能让内核继续 |
| winload | `winload.efi` | `winpe`、`detecthal`、`truncatememory`（构造内存描述符时）、`bootlog`（把标志传给内核）、`testsigning`/`nointegritychecks`（装载策略）、`safeboot`、`driverloadfailurepolicy`、`bootux`、`novesa`、`vga`、`highestmode`、`graphicsmodedisabled`、`halbreakpoint`、`usefirmwarepcisettings` | 多数是"装载参数"，**不改变内核执行**；`truncatememory` 会改内存图但本机是空操作/毒药 |
| kernel（Inbv、Phase 0/1、驱动初始化） | `ntoskrnl` + `bootvid` | `numproc`/`onecpu`、`debug`/`debugtype`/`baudrate`、`ems`、`sos`、`nocrashautoreboot`、`driverloadfailurepolicy`、`hypervisorlaunchtype`/`vsmlaunchtype` | **唯一能因果影响这一阶段的 BCD 面**：CPU 数量、调试器、HV |
| smss/winlogon | Win32 | `bootlog` 文件落盘、PE shell | 卡死在此之前 → 全都用不上 |

> 一句话：**BCD 的因果面很窄**。对"logo+转圈"这个位置，只有 `numproc`/`onecpu` 是真正的因果开关；其余要么是 x86 遗留，要么是观测开关，要么根本没有传输。

---

## 2. 用户点名的 24 项

> 写法一列里的命令全部在离线 store 上**实测成功**（exit 0 且 `/enum /v` 能读回）。对象不可换：`bootmenupolicy`/`bootstatuspolicy` 在 `{default}`，`displaybootmenu` 在 `{bootmgr}`，`debugtype`/`baudrate`/`bootems` 在全局设置对象里。回滚统一用 `bcdedit /store BCD /deletevalue <对象> <元素>`。

### 2.1 处理器与内存

| 元素 | bcdedit 写法【实测】 | 作用【文档】 | WinPE/本机适用性 | 改了预期 | 风险 | ①/② |
|---|---|---|---|---|---|---|
| `numproc` | `/set {default} numproc 1`（`0` 也接受，但语义不明，别用） | 内核只用指定数量的处理器（"Uses only the specified number of processors"） | **适用，且是唯一强候选**。本机 8×`ACPI0007`；WinPE 与正常系统同一内核 | 若卡在 AP bring-up（PSCI `CPU_ON` 不返回），单核可从源头绕过 → 进 PE 或至少现象改变；若卡在驱动等待/内存，则无变化 | 性能降为单核；个别组件假定多核（罕见）可能蓝屏——那也是信息。不阻止 winload/固件自身用多核 | — |
| `truncatememory` | `/set {default} truncatememory 0xC0000000`（字节；hex/dec 均可，实测 `3000000000`→`0xb2d05e00`） | 忽略**物理地址 ≥ 该值**的所有内存 | **形式适用，本机实质无效**：v8 只描述 638 MiB（`0x40000000–0x67E00000`，全在 2 GiB 以下），2/3 GiB 裁不到任何东西；裁到 638 MiB 内必切掉 ramdisk/堆 | 2/3 GiB＝**空操作**；更小值＝新的内存类错误（如 `0xc0000017`），不是"内存假设成立" | **高**：`0` 或小值直接毁掉唯一可用内存；易被误读成"假设成立" | —（人造蓝屏不算） |
| `removememory` | `/set {default} removememory 512`（MB） | 从总量顶部移除 N MB | **不适用本机**：可用内存本就 638 MiB 总量/69 MiB 空闲，移除 512 MB 等于抽掉 ramdisk 底座 | 几乎必然产生新错误，不能定位 | **高**（同左） | — |

> 直接结论：**内存类 BCD 实验整组划掉**。内存假设要用 `04-memmap.md` 的 `memmap`/free pages 判据在 UEFI 侧解决；在 BCD 里动只会制造假阴性。
> 附带修正：`winpe-variants-20261130\B_truncatememory.img`（`0x80000000`）在这份内存图下**测不到"高地址内存"**，它的结论不能用于否定或肯定内存假设（该目录已被清理，记录见 `12-marker.md` 顶部警示）。

### 2.2 日志、菜单与错误策略

| 元素 | bcdedit 写法【实测】 | 作用【文档】 | WinPE/本机适用性 | 改了预期 | 风险 | ①/② |
|---|---|---|---|---|---|---|
| `bootlog` | `/set {default} bootlog on`（读回 `Yes`）。**没有 `/bootlog` 命令**（实测 unknown command） | 系统初始化日志，写 `%WINDIR%\ntbtlog.txt`，文本列出加载/未加载的驱动 | **形式适用，实际基本无用**：WinPE 的 `%WINDIR%`=`X:\Windows`（ramdisk）→ 掉电即失；文件由启动后期写出（【推断】），对"内核早期卡死"无内容 | 不改变能否启动。若 PE 真起来，可当场 `type X:\Windows\ntbtlog.txt`；卡死则无文件 | 极低（略增启动 I/O） | **②**（仅 ramdisk，见 §5） |
| `bootmenupolicy` | `/set {default} bootmenupolicy Legacy`（`Standard` 亦可；**`{bootmgr}` 上被拒**） | `Legacy`：F8 高级选项菜单可用（安全模式/启动日志/禁用自动重启）；`Standard`：忽略 F8，只在失败/多入口/安装介质时出菜单 | 适用（bootmgr 阶段）。**需要输入设备**：本机无键盘，UEFI 虽有 `UsbKbDxe`，但 USB 口供电/角色未证 | 下次启动可出现菜单；若键盘可用，可**不重刷**就开启动日志、禁用自动重启 | 多等 `timeout` 秒；无输入则自动继续，不阻塞 | **①**（bootmgr 级） |
| `bootstatuspolicy` | `/set {default} bootstatuspolicy DisplayAllFailures`（另有 Ignore*/Display* 共 8 值） | 启动/关机/检查点失败时：显示全部错误并转恢复环境 | 适用但**只在"下一次启动"生效**（本次卡死时 bootmgr 已退出）。本机无 `recoverysequence`，转恢复没有目标 | 卡死→断电重启后，bootmgr 可能显示带状态码的错误屏，而不是静默再试一次——**跨重启唯一的可见通道** | 低；无 WinRE 时可能反复停在错误屏 | **①**（需先断电一次） |
| `bootux` | `/set {default} bootux Disabled`（合法值 `Disabled/Basic/Standard`；`Enabled` 被拒） | 定义启动图形体验；`bcdedit /? TYPES OSLOADER` 明确标注 **"(Defunct.)"** | 不适用（已废弃） | 基本无变化 | 低 | 否 |
| `optionsedit` | `/set {bootmgr} optionsedit No`（`{default}` 也接受） | F10"编辑启动选项"编辑器开关 | 无键盘无意义；不影响 post-winload | 无 | 低 | 否 |
| `firstboot` | `/set {default} firstboot Yes` → **拒绝**（"element data type not recognized"，`{bootmgr}` 同样拒绝） | 本版本 bcdedit 不认识；疑似 NTLDR/boot.ini 时代残留 | **不可用** | 写不进去 | 无 | 否 |

### 2.3 调试、串口与断点

| 元素 | bcdedit 写法【实测】 | 作用【文档】 | WinPE/本机适用性 | 改了预期 | 风险 | ①/② |
|---|---|---|---|---|---|---|
| `ems` | `/set {default} ems Yes`（当前 `No`） | 内核 EMS：把内核信息重定向到串口（端口/波特率在 `{emssettings}`） | **不适用**：`EMSPORT` 是 COM 端口号、x86 端口 I/O 模型；ARM64 无 I/O 端口，本机无 UART、无 SPCR/DBG2 | 屏幕无变化；串口上也没有（不存在）；最坏多一次串口初始化尝试、略慢 | 低-中 | 否 |
| `bootems` | `/set {emssettings} bootems Yes`（当前 `No`） | bootmgr 阶段 EMS | 同上 | 同上 | 低-中 | 否 |
| `debug` | `/set {default} debug Yes`（**`/debug on` 命令对离线 store 报错**；在线系统上该命令可用） | 启用内核调试器；传输看 `{dbgsettings}` | **当前无可用传输**：Serial=COM1 不存在；USB=KDUSB 需 Intel xHCI-DBC；NET 需受支持 NIC 或 DBG2+KDNET-EEM（本机缺 DBG2） | 不会上屏；传输初始化失败时可能拖慢或卡在调试器初始化 | 中-高 | 否 / **②**（唯一真日志通道，见 §5.3） |
| `debugtype` | `/set {dbgsettings} debugtype NET｜USB｜SERIAL｜LOCAL`（均接受） | 选择调试传输 | 现状都不可用；`NET` 有 KDNET-EEM 潜力（需 DBG2）；`USB`(KDUSB) 需 Intel DbC，本机是 Synopsys DWC3 → 不适用 | 只改"下次 debug 的传输"；配错 + `debug on` = 启动变慢/卡 | 中 | **②**（条件） |
| `baudrate` | `/set {dbgsettings} baudrate 115200` | 串口 KD 波特率（9600–115200） | 无串口 → 无意义 | 无 | 低 | 否 |
| `halbreakpoint` | `/set {default} halbreakpoint Yes` | HAL 特殊断点（需调试器） | 不适用：x86 HAL 概念；无调试器时可能 `brk` 崩溃/挂起 | 无收益，可能更糟 | 中 | 否 |

### 2.4 校验、PE 语义与平台遗留

| 元素 | bcdedit 写法【实测】 | 作用【文档】 | WinPE/本机适用性 | 改了预期 | 风险 | ①/② |
|---|---|---|---|---|---|---|
| `testsigning` | `/set {default} testsigning on`（读回 `Yes`） | 允许加载测试签名内核代码（驱动） | **适用**（v8 无 Secure Boot；有 SB 时通常不生效）。只在你注入自签名 ARM64 驱动时有意义 | 对现有卡死无直接影响；让 `11-debug.md` ⑥/④的自写观测驱动能加载 | 降代码完整性；调试完删掉 | 间接 **②** |
| `nointegritychecks` | `/set {default} nointegritychecks on`（读回 `Yes`） | 关闭完整性检查（DSE）；文档明确"Secure Boot 启用时不可设置" | 适用（无 SB）；常与 `testsigning` 搭配 | 同上；只影响驱动加载策略 | 同上（更宽） | 间接 **②** |
| `winpe` | 当前 `Yes`（保持；`/set {default} winpe Yes`） | 告诉 loader/内核按 WinPE 启动（Minint 语义） | **必须保持 `Yes`**。改 `No` 不会变成正常 OS，只会丢掉 PE 语义 | 不可预测，几乎必然更糟 | **高** | 否 |
| `detecthal` | 当前 `Yes`（保持） | x86 时代"探测 HAL"（ACPI vs MPS）；ARM64 单一 HAL，无此概念。微软 ARM64 原版媒体同样带 `detecthal Yes` | 不适用（惰性、无副作用） | 无变化 | 无收益 | 否 |
| `usefirmwarepcisettings` | `/set {default} usefirmwarepcisettings Yes`（接受） | 使用 BIOS 配置的 PCI 资源（x86 中断路由） | 不适用：UEFI+ACPI `_PRT`，无 BIOS；本机连 PCI 根桥都没有 | 无效果 | 无 | 否 |
| `safeboot` | `/set {default} safeboot Minimal`（合法值 `Minimal/Network/DsRepair`；`AlternateShell`/`No` 被拒；取消用 `/deletevalue`） | 下次启动进入安全模式，仅加载安全模式允许的驱动/服务 | **不适用 WinPE**：PE 没有 SafeBoot 清单/安全模式语义；若内核仍认这个 flag，可能只加载极少驱动 → 存储/显示全部不见 | 大概率更糟（黑屏/蓝屏/更早失败）；即便"生效"也不能诊断 PE | **高** | 否 |

### 2.5 显示（x86 遗留为主）

| 元素 | bcdedit 写法【实测】 | 作用【文档】 | WinPE/本机适用性 | 改了预期 | 风险 | ①/② |
|---|---|---|---|---|---|---|
| `novesa` | `/set {default} novesa Yes`（接受） | 禁 VESA 显示模式；帮助标注 **"(Defunct.)"** | 不适用：ARM64 无 VESA | 无效果 | 低 | 否 |
| `highestmode` | `/set {default} highestmode Yes`（接受） | 让启动应用使用固件支持的最高图形模式（GOP） | **唯一可能跨架构有效**的显示类项；本机 GOP 1200×2000、面板 1200×1920（底部 80 行不可见） | 可能改变启动画面/错误文字的几何；**不修卡死** | 低-中（固件模式列表异常时可能黑屏/花屏） | 间接（可能改善可见性） |
| `vga` | `/set {default} vga on`（读回 `Yes`） | 强制使用 VGA 显示驱动 | 不适用：ARM64 无 VGA；强行开启可能让 bootmgr 走不存在的 VGA 路径 | 黑屏风险 | **中** | 否（禁止） |

---

## 3. 用户没点名、但直接影响早期启动/可见性的补充项

| 元素 | bcdedit 写法【实测】 | 作用【文档】 | WinPE/本机适用性 | 改了预期 | 风险 | ①/② |
|---|---|---|---|---|---|---|
| `onecpu` | `/set {default} onecpu on` | 只强制使用 boot CPU（比 `numproc` 语义更窄） | 适用；与 `numproc 1` 同类，**二选一**（同时设冗余） | 同 `numproc`；ARM64 是否实现【未证】 | 同 `numproc` | — |
| `sos` | `/set {default} sos on` | "Displays additional boot information"；`/set` 页写的是**显示驱动加载名** | **最值得试的观测项**：`11-debug.md` §7.2 实读到 `BOOTVID.DLL` 有内嵌 8×8 字库并导出 `VidDisplayString`，具备显示条件；Win10/11 是否仍实现【未证】 | 若实现：转圈期间会逐个显示驱动名，**最后一行就是卡点**；不实现：无变化 | 低 | **①** |
| `nocrashautoreboot` | `/set {default} nocrashautoreboot on` | 崩溃后不自动重启（默认会自动重启） | 适用。PE 无转储，bugcheck 后往往立刻重启，字一闪而过 | 蓝屏/停止码**留在屏幕上**可拍照 | 低（会停在蓝屏，需手动断电） | **①** |
| `driverloadfailurepolicy` | `/set {default} driverloadfailurepolicy Fatal`（或 `UseErrorControl`） | `Fatal`：驱动加载失败即 bugcheck；`UseErrorControl`：按驱动 `ErrorControl` | 适用（WinPE 同内核）。把"静默失败继续跑"变成"带停止码的可见故障" | 若真有驱动加载失败，会出带码蓝屏；若卡死与加载失败无关，无变化 | 中（把本可恢复的失败变致命——但这是我们要的信息） | **①**（半因果） |
| `booterrorux` | `/set {default} booterrorux Simple`（`Legacy/Standard/Simple`；本机符合"keyboard-less device"） | 定义**错误屏**的图形体验，仅无键盘设备有效 | 适用（平板）。具体渲染差异【未证】 | bootmgr/winload 错误屏可能更简单、更可读（不再等键盘） | 低 | **①** |
| `bootshutdowndisabled` | `/set {default} bootshutdowndisabled on` | 错误屏显示 1 分钟后**不自动关机**（默认会尝试关机） | 适用；文档注明"legacy firmware 不支持"——本机是 UEFI，应生效 | 错误码留在屏上，不会被自动关机吞掉 | 低 | **①** |
| `quietboot` | **保持不存在/关闭**；`/set {default} quietboot on` 是禁止操作 | 用高清位图替代启动画面；文档明确：开着会**连 bugcheck 数据一起屏蔽** | **反向项**：本机默认就不存在，千万别开 | 开 = 以后蓝屏永远无字 | **高（禁止）** | ①（禁止） |
| `onetimeadvancedoptions` | `/set {default} onetimeadvancedoptions on` | 仅下一次启动进 Legacy F8 菜单 | 适用（需键盘才可选） | 一次性菜单，不用永久改 `bootmenupolicy` | 低 | **①** |
| `displaybootmenu` | `/set {bootmgr} displaybootmenu Yes` | 显示启动菜单（bootmgr） | 适用；配合 `{bootmgr} timeout 10` | 开机会先停在菜单，证明 bootmgr 活着/给键盘留时间 | 低 | **①** |
| `bootdebug` | `/set {default} bootdebug on` | 启用 bootmgr/winload 调试器（需调试传输） | 无传输 → 不适用；若日后补 DBG2/串口可用 | 不上屏；可能卡在调试器初始化 | 中 | ②（外部） |
| `debugstart` | `/set {default} debugstart AutoEnable｜Disable｜Active` | KD 启动策略（有传输才有意义） | 条件适用 | `AutoEnable` 只在异常时启用调试器 | 低 | — |
| `hypervisorlaunchtype` | `/set {default} hypervisorlaunchtype Off｜Auto｜On` | 控制 hypervisor 启动；ARM64 上 HV 在 EL2 | 条件适用：PE 通常不需要 HV/VBS；若固件 EL2 交接有问题，`Auto` 可能让 HV 启动后卡 | `Off` 是"第 4 刷"的单变量实验（见 §6.4） | 低（PE 不需要 VBS） | — |
| `vsmlaunchtype` | `/set {default} vsmlaunchtype Off｜Auto` | VSM/Credential Guard | PE 不需要；`Off` 无副作用 | 无变化 | 低 | — |
| `graphicsmodedisabled` | **禁止**（`/set {default} graphicsmodedisabled on`） | 禁用图形模式，强制文本模式 | 不适用：ARM64 无 VGA 文本模式 → 黑屏 | 黑屏 | **高（禁止）** | — |

---

## 4. ① 哪些元素能让错误信息显示在屏幕上

### 4.1 先分阶段：屏幕是谁画的

| 阶段 | 绘制者 | BCD 能影响的可见通道 | 本机现状 |
|---|---|---|---|
| bootmgr（选条目/读 WIM/装 ramdisk） | `bootmgfw.efi` 自带 GOP UI + 字体（`\EFI\Microsoft\Boot\fonts\*`） | 菜单（`displaybootmenu`/`timeout`/`bootmenupolicy`）、错误屏（`bootstatuspolicy`/`booterrorux`/`bootshutdowndisabled`）、F10（`optionsedit`） | v8 已证 Logo/`NoBootOS`/BDS 菜单能画（`windows-v8-baseline`）；bootmgr 错误屏本机**未校准** |
| winload | `winload.efi` + `bootvid.dll` | 没有"打印"开关；`bootdebug` 只进外部调试器 | 转圈已出现 ⇒ 这条显示路径至少能画 |
| kernel（Inbv/bootvid） | `ntoskrnl` + `bootvid.dll` | `sos`（驱动名）、bugcheck（自动）、`nocrashautoreboot`（留住）、`driverloadfailurepolicy Fatal`（把加载失败变 bugcheck） | `11-debug.md` §7.2 实读到 `BOOTVID.DLL` 含内嵌 8×8 点阵、导出 `VidDisplayString` ⇒ 具备出字条件；但 `05-display.md` §二③ 又指出"没有显示驱动时可能只刷背景色、画不出字形"。两者需真机校准；**spinner 在动 ⇒ Inbv 活着（【推断】）**，出字有现实可能【未证】 |
| smss/winlogon | Win32 图形栈 | `bootlog` 文件、任何 GUI | 卡死在此之前则全部用不上 |

### 4.2 排序（按"本机可行性 × 信息量"）

| 排名 | 元素 | 生效阶段 | 依赖 | 本机可行性 | 判读 |
|---:|---|---|---|---|---|
| 1 | `sos on` | kernel | Inbv + 驱动加载循环 | **中-高**（字库在，实现未证） | 屏上出现驱动名 ⇒ 记最后一行；无变化 ⇒ ARM64 上没实现或卡在驱动循环之前 |
| 2 | `nocrashautoreboot on` | kernel | 无 | **高** | 有 bugcheck 时字会留在屏上（否则一闪即重启） |
| 3 | `driverloadfailurepolicy Fatal` | winload/kernel | 无 | **高** | 若本来有驱动加载失败被静默忽略，现在会以 bugcheck（如 `0x7B`）或 boot 错误码（如 `0xC000026C`）暴露出来 |
| 4 | `bootstatuspolicy DisplayAllFailures` | bootmgr（下一次启动） | 断电重启一次 | **中** | 重启后出现带状态码的 bootmgr 错误屏 ⇒ 证明 bootmgr 错误 UI 可读，也给出上一次启动的失败类别 |
| 5 | `bootmenupolicy Legacy` + `displaybootmenu Yes` + `timeout 10` | bootmgr | 键盘（可选） | **中** | 出现菜单 ⇒ bootmgr UI 可读；有 USB 键盘还能按 F8 开启动日志/禁自动重启 |
| 6 | `booterrorux Simple` + `bootshutdowndisabled on` | bootmgr | 无 | **中**（专门给无键盘设备） | 错误屏更简、不被 1 分钟后自动关机吞掉 |
| — | `quietboot on` | kernel | 无 | **禁止** | 连 bugcheck 文字一起屏蔽，与目标相反 |

### 4.3 已经死掉的"上屏"通道

- **`ems` / `bootems` / `debug` / `debugtype` / `baudrate`**：都要串口或调试器；本机无 UART、无 SPCR/DBG2、COM 号无处落地 ⇒ 屏幕上不会有任何字。
- **`vga` / `novesa`**：ARM64 无 VGA/VESA；`vga on` 还可能黑屏。
- **`bootux`**：帮助里明确 `(Defunct.)`。
- **`graphicsmodedisabled`**：强制文本模式 → ARM64 无文本模式 → 黑屏。

### 4.4 三条必须记住的限制

1. **`BasicDisplay.sys` 失败是静默的**：INF `ErrorControl=0`，且失败路径**一行都不写帧缓冲**（`05-display.md` E4/§二②）；`05-display.md` §二③ 还认为"没有显示驱动时 bugcheck 显示通道可能只刷背景色、画不出字形"——而 `11-debug.md` §7.2 又从 `BOOTVID.DLL` 的内嵌字形推出"可能画得出"。**两种判断都有依据，必须以一次已知 bugcheck 在真机上校准**；在那之前，"无字"不能单独当作"没报错"的证据。
2. **"转圈还在动"是最强的免费判据（【推断】）**：Inbv 的动画由定时器 DPC 驱动。还在动 ⇒ boot CPU 在收中断、内核没死透，卡的是某个等待（驱动初始化/同步对象）；完全定格 ⇒ 更接近关中断的硬冻结（PSCI `CPU_ON` 形态）。**刷任何 BCD 前先录 10 秒视频确认这一点**。
3. **无键盘时菜单会超时自动继续**：`bootmenupolicy Legacy` + `displaybootmenu` 能显示菜单，但没有输入设备就只是多停 `timeout` 秒；它证明 bootmgr 活着，不能用来选择条目。

---

## 5. ② 哪些元素能让内核把日志写进可读介质

### 5.1 一句话

**BCD 层面没有。** `bootlog` 的目标路径是硬编码的 `%WINDIR%\ntbtlog.txt`，WinPE 里就是 `X:\Windows\ntbtlog.txt`（ramdisk，掉电即失）；本机又没有任何 Windows 可写块设备，所以"换一个可读介质"在 BCD 里无解。

### 5.2 通道盘点

| # | 通道 | 依赖 | 现状 | 判定 |
|---|---|---|---|---|
| 1 | `bootlog on` → `X:\Windows\ntbtlog.txt` | ramdisk | 可写，但**掉电即失**；且文件到启动后期才写出（【推断】） | 只在"PE 已经起来"时有意义，对卡死无用 |
| 2 | 平铺 WinPE 到 NTFS 卷 | Windows 存储驱动 + bootmgr 能读该卷 | **没有**任何 Windows 存储驱动（无 eMMC/UFS/SD 节点，UFS 硬件 disabled 未定） | 现状不可行 |
| 3 | 崩溃转储写盘 | 可写卷 + 转储栈 | 转储栈在，**没有盘**；且 `CrashDumpEnabled`/`DumpFile` **不是 BCD 元素**（§8） | 不可行 |
| 4 | EMS / 串口 KD | UART（16550/PL011 兼容）+ DBG2/SPCR | 本机 GENI UART 不是 16550；ACPI 无 SPCR/DBG2；Windows 侧 `kdcom` 是 x86 端口 I/O 风格 | 不可行 |
| 5 | KDUSB（xHCI-DbC） | 目标机 Intel xHCI-DBC + A-A 调试线 + `kd_07_17cb` | 本机 Synopsys DWC3；镜像缺 Qualcomm 0x17CB 传输；DWC3 是否实现 DbC 未证 | 基本不可行 |
| 6 | **KDNET-EEM-USB** | 目标 Synopsys USB 3.0 控制器 + Type-C + **DBG2 条目** + 主机 WinDbg | 传输 `kd_8003_5143.dll` **已在 WinPE 镜像里**；缺 DBG2（v8 没有）、缺 device 模式验证 | **唯一"日志能出到 PC"的路线**，见 §5.3 |
| 7 | KDNET over NIC | 受支持 NIC | 无 NIC（无 PCIe/USB 主机） | 不可行 |
| 8 | 自写 BOOT_START 观测驱动 | `testsigning`+`nointegritychecks`；帧缓冲或 ramoops 保留内存 | 完全离线可控；`11-debug.md` ⑥/④ 已给设计 | **最现实的"跨重启可读"路线**，见 §5.4 |
| 9 | UEFI 侧日志（帧缓冲/FAT 文件） | Mu 固件代码 | 只能写到 `ExitBootServices` 之前 | 只能证明"交棒时状态"，看不到 winload 之后 |

### 5.3 KDNET-EEM-USB：为什么它是 ② 的正解，以及缺什么

**为什么不是 KDUSB**：微软 KDUSB 要求目标机 xHCI 实现 **Intel xHCI-Debug Capability（DbC）**，且用 A-A 调试线（`setting-up-a-usb-3-0-debug-cable-connection`）。本机是 **Synopsys DWC3**，镜像里也没有 Qualcomm `0x17CB` 的 `kd_07_*` 传输（`11-debug.md` §1.1/§4）——这条路基本死。

**为什么是 KDNET-EEM**：微软 KDNET-EEM-USB 文档的要求原文就是"**target: Synopsys USB 3.0 controller connected to a USB Type-C port**"，ARM 传输是 **`kd_8003_5143.dll`**；`11-debug.md` §1.1 已在 `boot.wim` 的 `System32` 与 `Boot\EFI` 里实读到这个文件，`kdnet.exe` 的输出格式也是 "Device-mode USB controller with Vendor ID: **5143**"。也就是说 **Windows 侧的传输已经有了**，缺的是固件描述与角色。

**DBG2 要写什么**：ARM 上 `busparams` 不是 PCI 三元组，而是 **DBG2 数组条目号（1|2|3）**。对应条目应为：

- Port Type = **`0x8003`（Net）**，Subtype = **`0x5143`**（Qualcomm 的 PCI Vendor ID；也就是 `kdnet.exe` 输出里那个 "Vendor ID: 5143" 的 device-mode USB 控制器）；
- `BaseAddressRegister[0]` = DWC3 **device 模式**寄存器的 MMIO 基址与长度（Generic Address Structure）；
- `NamespaceString` 只是给这个调试设备起一个 ACPI 路径名（可指向 `\_SB.URS0` 一类对象，便于 OS 把该控制器保留给调试器）；它**不是** KD 传输本身的硬依赖。当前 `URS0\USB0` 只有 `_ADR`、无 `_HID` 这件事，影响的是**普通 USB 栈**（`usbxhci.inf` 绑不上），不是 KD 传输；两者不要混为一谈。

（DBG2 的 Type/Subtype 定义见微软 DBG2 规范；当前 v8 的 ACPI **根本没有 DBG2 表**，这是首要缺口。）

**BCD 侧命令（离线 store 形式，全部实测可写）**：

```bat
bcdedit /store BCD /set {default} debug Yes
bcdedit /store BCD /set {dbgsettings} debugtype NET
bcdedit /store BCD /set {dbgsettings} hostip 169.254.255.255
bcdedit /store BCD /set {dbgsettings} port 50005
bcdedit /store BCD /set {dbgsettings} dhcp No
bcdedit /store BCD /set {dbgsettings} busparams 1
bcdedit /store BCD /set {dbgsettings} key <四段 key，必须与 WinDbg 端一致>
```

> `key` 的格式是 4 段、每段 13 个 `[a-z0-9]`（例：`2steg4fzbj2sz.23418vzkd4ko3.1g34ou07z4pev.1sp3yo9yz874p`）。**两端必须一致**；实际部署时以 `kdnet.exe`/WinDbg 生成的那一份为准，不要手编。

**前置清单（缺一不可）**：① 固件加 DBG2 Net/0x5143 条目（指向 DWC3 MMIO）；② ExitBootServices 时 DWC3 处于 **device 模式**且 Type-C 角色正确（当前 UEFI 是 host 模式跑 `XhciDxe`，且无 `Tb331fcOtgDxe`，这是最大未知）；③ 主机有 USB 3.0 Type-A 口 + Type-C 线；④ 主机 WinDbg（`windbg -k net:port=50005,key=...`）。**成本高、周期长，但一旦成立，就能看到 winload 之后的内核初始化全过程**——这是所有 BCD 开关都替代不了的。

### 5.4 自写 BOOT_START 观测驱动（BCD 只负责"开门"）

`11-debug.md` §5/§7 已给出两条设计，BCD 侧只需要：

```bat
bcdedit /store BCD /set {default} testsigning on
bcdedit /store BCD /set {default} nointegritychecks on
```

- **帧缓冲直写 + `KeRegisterBugCheckCallback`**：把阶段码/停止码画在 `0x5C000000`（本机 GOP 帧缓冲），当场可见；
- **ramoops/pstore 保留内存心跳**：跨重启、可在 Android 侧 `cat` 出来，是唯一"事后可读"的软件通道（`11-debug.md` §5 推荐）。

> 为什么这两项在本机能生效：v8 `ENABLE_SECUREBOOT=0`（§1.2-1），`nointegritychecks` 的"Secure Boot 开启时不可设置"约束不成立；若换到开了 SB 的固件，这两项会被忽略。

---

## 6. 三个最优实验组合

> 三个组合的 BCD 都已在分析主机上离线构造并读回，**长度全部保持 16,384 B**（4 簇链不变，`fat_patch.py` 可直接原位写回）。文件在 `_bcd-lab\`，SHA256 见附录 B。
> 共同前提：写入的是**启动镜像里的 BCD**（`\EFI\Microsoft\Boot\BCD`），不是 NVRAM（§1.2-6）。

### 组合 A（首刷，因果）：单核 + 全观测

```bat
bcdedit /store BCD /set {default} numproc 1
bcdedit /store BCD /set {default} sos on
bcdedit /store BCD /set {default} nocrashautoreboot on
bcdedit /store BCD /set {default} bootlog on
```

- **目的**：只有一个因果变量（`numproc`），其余三个是零风险观测项。若卡点是 PSCI/AP bring-up，这一刷有机会直接进 PE；即使不进，也尽量把"卡在哪"留在屏幕上。
- **实测读回**：`numproc 1`、`sos Yes`、`nocrashautoreboot Yes`、`bootlog Yes`，其余元素与基线一致。
- **预期与判读**：

| 现象 | 结论 | 下一步 |
|---|---|---|
| 进 PE / 出现 cmd | **多核/PSCI 是主因** | 立刻在 PE 里 `type X:\Windows\ntbtlog.txt`、看 `NUMBER_OF_PROCESSORS`；转"如何在不限单核下修"（EL3/PSCI） |
| 仍转圈，但出现驱动名 | `sos` 生效 | 记最后一行驱动名，对照 `ntbtlog` 顺序定位 |
| 出带码蓝屏 | `numproc` 改变了路径，且错误终于可见 | 记停止码（`0x7B`/`0xC000026C`/`0x1A`…） |
| 仍转圈、无任何字 | 要么 ARM64 未实现 `sos`，要么卡在驱动循环之前 | 进组合 B 校准；同时用视频确认 spinner 是否还在动 |

- **风险**：单核性能；`numproc` 在 ARM64 是否被内核接受【未证】——若不生效，本组合只剩观测价值。
- **回滚**：`/deletevalue {default} numproc`（其余三项可保留）。

### 组合 B（次刷，可见性校准）：把所有错误通道打开

```bat
bcdedit /store BCD /set {default} sos on
bcdedit /store BCD /set {default} nocrashautoreboot on
bcdedit /store BCD /set {default} bootlog on
bcdedit /store BCD /set {default} bootstatuspolicy DisplayAllFailures
bcdedit /store BCD /set {default} driverloadfailurepolicy Fatal
bcdedit /store BCD /set {default} bootmenupolicy Legacy
bcdedit /store BCD /set {default} booterrorux Simple
bcdedit /store BCD /set {default} bootshutdowndisabled on
bcdedit /store BCD /set {bootmgr} displaybootmenu Yes
bcdedit /store BCD /set {bootmgr} timeout 10
```

- **目的**：**不引入新的因果假设**，只回答"这块屏 + 这个固件到底能不能显示任何 Windows 错误信息"，并给有 USB 键盘时留出 F8 交互入口（开启动日志/禁自动重启）。
- **实测读回**：`bootstatuspolicy DisplayAllFailures`、`driverloadfailurepolicy Fatal`、`bootmenupolicy Legacy`、`booterrorux Simple`、`bootshutdowndisabled Yes`、`{bootmgr} displaybootmenu Yes`、`timeout 10`、`sos/nocrash/bootlog Yes`。
- **预期与判读**：

| 现象 | 结论 |
|---|---|
| 开机先停 10 秒菜单 | bootmgr UI 可读；有键盘时可按 F8 做一次性实验，不必重刷 |
| 出现带字错误屏（任意状态码） | **① 的 bootmgr 通道成立**；此后"纯转圈无字"可以当作"确实卡在内核"的证据 |
| 出现带码蓝屏 | ① 的内核通道（Inbv）也成立，`Fatal` 把某个驱动失败暴露了 |
| 仍只有 logo+转圈 | bootmgr 级设置对 post-winload 无效；① 只剩 `sos`/BSOD 两条，且 `sos` 未证 → 转 ②（KDNET-EEM 或自写驱动） |

- **风险**：`Fatal` 可能把"本来能带病继续"的驱动失败变成蓝屏（这是信息，但确实改变了行为）；`DisplayAllFailures` 在无 WinRE 时可能让失败后停在错误屏；菜单多等 10 秒。
- **回滚**：`/deletevalue` 上述各项即可恢复到基线（基线见 §1.1）。

### 组合 C（第三刷，为"自写观测驱动"开门）

```bat
bcdedit /store BCD /set {default} testsigning on
bcdedit /store BCD /set {default} nointegritychecks on
bcdedit /store BCD /set {default} sos on
bcdedit /store BCD /set {default} nocrashautoreboot on
bcdedit /store BCD /set {default} bootlog on
```

- **目的**：让 `11-debug.md` ⑥/④ 的 BOOT_START 驱动（帧缓冲画阶段码 + `KeRegisterBugCheckCallback` + ramoops 心跳）能加载。**只改 BCD 不注入驱动时，本组合与 A 的观测项等价，不会有新现象**。
- **实测读回**：`testsigning Yes`、`nointegritychecks Yes`、`sos/nocrash/bootlog Yes`。
- **预期**：注入驱动后，屏上出现阶段码/停止码，或 ramoops 里有心跳记录；未注入则无变化。
- **风险**：降代码完整性（仅调试镜像，别进生产）；本机无 Secure Boot 才能生效。
- **回滚**：`/deletevalue {default} testsigning`、`/deletevalue {default} nointegritychecks`。

### 6.4 顺序、合并与"第 4 刷"

1. **顺序：A → B → C**。A 是唯一强因果候选；B 用来校准"看不看得见"；C 是给 ② 的驱动开门。
2. **只能刷一张**：选 A。若"看不到字"是主要痛点，可把 A 与 B 合并（在 A 的命令上再加 B 的 `bootstatuspolicy`/`Fatal`/`Legacy`/`booterrorux`/`bootshutdowndisabled`/`displaybootmenu`/`timeout`），代价是"`numproc` 因果"与"`Fatal` 半因果"混在一起——若出现蓝屏，先看停止码再拆。
3. **第 4 刷（A/B/C 都无变化时）**：`bcdedit /store BCD /set {default} hypervisorlaunchtype Off` + `/set {default} vsmlaunchtype Off`。理由：ARM64 上 HV 在 EL2，若固件 EL2 交接不完整，`Auto` 可能让 HV 启动后卡死；这是一组成本极低的同类开关（PE 都不需要它们）。**不要**把 `safeboot` 当第 4 刷（§2.4）。
4. **若第 4 刷也无变化**：停止在 BCD 上打转。下一步是 `11-debug.md` 的 ②（DBG2+KDNET-EEM）或 ⑥/④（自写驱动），以及 `04-memmap.md` 的 UEFI 内存图判据——它们都不在 BCD 能力范围内。

---

## 7. 怎么把组合写回镜像（复核过的最小流程）

> 工作区脚本：`internal-esp\fat_file.py`（提取/列出）、`internal-esp\fat_patch.py`（原位替换，要求新文件 ≤ 原簇链）。BCD 保持 16,384 B 时不会扩链。

```powershell
# 以下命令假设 cwd = E:\rom\work\woa（脚本在 internal-esp\ 下；不在 PATH 时写绝对路径）
# 0) 素材：源镜像（示例 lenovocust_now.img，300 MiB FAT32，卷标 WINPE）
# 1) 提取 BCD 到工作区（只读源镜像）
python .\internal-esp\fat_file.py extract .\internal-esp\lenovocust_now.img '\EFI\Microsoft\Boot\BCD' work\BCD.orig

# 2) 在副本上按 §6 的组合编辑（bcdedit 每次打开都会重写 hive，属正常）
bcdedit /store work\BCD.orig /set {default} numproc 1
bcdedit /store work\BCD.orig /set {default} sos on
bcdedit /store work\BCD.orig /set {default} nocrashautoreboot on
bcdedit /store work\BCD.orig /set {default} bootlog on

# 3) 复核（必须逐项读回；文件大小应仍为 16,384）
bcdedit /store work\BCD.orig /enum {default} /v
(Get-Item work\BCD.orig).Length

# 4) 原位写回
python .\internal-esp\fat_patch.py .\internal-esp\lenovocust_now.img '\EFI\Microsoft\Boot\BCD' work\BCD.orig out.img

# 5) 从 out.img 重新提取并复核（哈希 + 读回）
python .\internal-esp\fat_file.py extract out.img '\EFI\Microsoft\Boot\BCD' work\BCD.check
bcdedit /store work\BCD.check /enum {default} /v
```

注意事项：

- **BCD store 是架构无关的**：分析主机（x64）上的 `bcdedit 10.0.26100` 能正确编辑 ARM64 媒体上的 BCD，本次全部实测即如此；不需要 ARM64 机器来改。
- `bcdedit /store` 需要管理员权限（分析主机上以管理员身份运行）。
- **不要在离线 store 上用 `/debug`、`/bootdebug`、`/ems`、`/bootems` 命令**：它们默认作用于系统 store 的 `{current}`，对 `/store` 会报 "cannot find the file specified"（实测）。统一用 `/set {default} …`。
- `bcdedit` 会在同目录生成 `BCD.LOG`/改 hive 序列号；**只把 BCD 本体写回镜像**，不要把新生成的 `BCD.LOG` 带进去。镜像里原有的陈旧 `BCD.LOG` 按 regf 日志语义会被忽略（序列号更旧；此前离线复核过同型场景），可保留也可顺手删。
- `{default}` 是别名，落盘是 GUID `{7619dcc9-fafe-11d9-b411-000476eba25f}`；两者读回等价。
- 若把 BCD 写大（>16,384 B），`fat_patch.py` 的"不能扩链"限制会触发；本文件给出的组合都**不需要**扩容（实测全部保持 16,384 B）。
- 刷写与设备操作不在本文范围（本轮禁止）；本文只给到"可刷的镜像"为止。

---

## 8. 禁止项 / 高风险清单

| 操作 | 后果 | 结论 |
|---|---|---|
| `truncatememory 0` 或任何 `≤ 0x67E00000` 的值 | 切掉唯一可用内存/ramdisk，制造新的假故障 | **禁止** |
| `removememory ≥ 256` | 同上（本机可用内存本就极小） | **禁止** |
| `debug on` / `bootdebug on`（无可用传输时） | 卡在调试器初始化、启动变慢，可能比原来更死 | **禁止**（除非 §5.3 落地） |
| `quietboot on` | 连 bugcheck 数据一起屏蔽，永久失去屏上错误信息 | **禁止** |
| `graphicsmodedisabled on` | ARM64 无 VGA 文本模式 → 黑屏 | **禁止** |
| `safeboot Minimal/Network/DsRepair` | PE 无 SafeBoot 清单，可能只加载极少驱动 → 更早失败 | **禁止** |
| `vga on` / `novesa Yes` | 无 VGA/VESA；`vga` 有黑屏风险 | **不要**（无收益） |
| `winpe No` | 丢掉 PE 语义，行为不可预测 | **禁止** |
| 在 NVRAM 里改 BCD / 期待 `bcdedit /enum firmware` 持久 | v8 变量纯 RAM 模拟，重启即失 | **必须写回 FAT 镜像** |
| 把 `ems`/`bootems` 当"串口日志" | 无 UART/SPCR/DBG2，串口上不会有任何东西 | **不要** |

**两处文档口径修正**（写给后续复用者）：

1. `CrashDumpEnabled` / `DumpFile` **不是 BCD 元素**：分析主机上 `bcdedit /set {default} crashdumpenabled 1` 与 `dumpfile` 均报 "element data type not recognized"。它们属于注册表 `HKLM\SYSTEM\CurrentControlSet\Control\CrashControl` 下的值；而且设备无盘可写，改了也没用。
2. `bcdedit /bootlog on` **不是合法命令**（unknown command）。`bootlog` 只能通过 `/set {default} bootlog on` 写入；`/debug`、`/bootdebug`、`/ems`、`/bootems` 是命令但对离线 store 需显式 ID，实际也用 `/set` 更稳。

---

## 9. 未证清单与跨文档接口

### 9.1 必须上机才能定的事

1. `numproc 1` / `onecpu on` 在 **Windows 11 ARM64 22621 的 WinPE 上是否真的限制 AP 启动**（文档只保证 x86/x64 语义）。
2. `sos on` 在 Win10/11 ARM64 上是否仍实现、是否真的逐行显示驱动名。
3. 本机 bugcheck 时 **Inbv 是否能把字画出来**（`bootvid.dll` 有内嵌字库是正面证据，`BasicDisplay` 静默失败是反面证据）。
4. `bootlog` 的 `ntbtlog.txt` 究竟由哪个阶段写出（会话管理器 vs 内核），以及在内核早期卡死时是否完全为空。
5. KDNET-EEM 的固件前提：DBG2 Net/0x5143 条目能否被 Windows 接受；DWC3 在 ExitBootServices 时能否处于 device 模式。
6. **spinner 是否仍在动**（决定"软等待"还是"硬冻结"的第一判据）。
7. `booterrorux Simple` 在无键盘设备上的实际渲染差异。

### 9.2 与相邻文档的接口

| 文档 | 我取用的结论 | 本文的补充/修正 |
|---|---|---|
| `04-memmap.md` | v8 只描述 638 MiB、空闲 69 MiB | ⇒ `truncatememory`/`removememory` 在本机是空操作或毒药，建议整组划掉 |
| `05-display.md` | `BasicDisplay` 失败静默（失败路径不写帧缓冲） | ⇒ "无字"不能单独当作"没报错"；内核出字与否需真机校准 |
| `10-dt.md` | GIC/timer/UFS 与真机一致，D1–D6 不能解释停帧 | ⇒ BCD 里没有对应 GIC/timer 的旋钮，别在 BCD 里找 |
| `11-debug.md` | 传输清单、`BOOTVID.DLL` 内嵌字形、pstore/ramoops、帧缓冲直写、无盘 | ⇒ 修正 `CrashDumpEnabled` 不是 BCD；补 KDNET-EEM（`kd_8003_5143`）这条设备模式路线 |
| `12-marker.md` | PE 用户态检测、回执机制、镜像已删目录警示 | ⇒ 若 PE 能起来，`bootlog` 可当场读；`testsigning/nointegritychecks` 是自写驱动的 BCD 前置 |
| `08-wim.md` | BCD 无 WIM 索引元素，索引在 WIM 头 | ⇒ 不要试图用 BCD 改"启动第几个镜像" |

---

## 附录 A：离线实测矩阵摘要

测试环境：Windows 11 分析主机，`bcdedit 10.0.26100`；对象为 `internal-esp\BCD_extracted` 的副本。完整 CSV：`_bcd-lab\set-matrix.csv`、`set-matrix2.csv`、`set-matrix3.csv`。

| 元素 | 对象 | 接受的写法 | 读回 | 备注 |
|---|---|---|---|---|
| `numproc` | `{default}` | `1` / `2` / `0` | `numproc 1` | `0` 语义不明 |
| `truncatememory` | `{default}` | `0xC0000000` / `3000000000` | `0xc0000000` / `0xb2d05e00` | 小写 hex 渲染 |
| `removememory` | `{default}` | `512` | `removememory 512` | MB |
| `bootlog` | `{default}` | `on` / `Yes` / `off` | `Yes` / `No` | **无 `/bootlog` 命令** |
| `bootux` | `{default}` | `Disabled` / `Basic` / `Standard` | 同名 | `Enabled` 被拒；文档标 Defunct |
| `bootmenupolicy` | `{default}` | `Legacy` / `Standard` | 同名 | `{bootmgr}` 上被拒 |
| `bootstatuspolicy` | `{default}` | `DisplayAllFailures` / `IgnoreAllFailures` / `IgnoreBootFailures` / `IgnoreShutdownFailures` / `IgnoreCheckpointFailures` | 同名 | 只在 `{default}` |
| `sos` | `{default}` | `on` / `No` | `Yes` / `No` | |
| `nocrashautoreboot` | `{default}` | `on` | `Yes` | |
| `driverloadfailurepolicy` | `{default}` | `Fatal` / `UseErrorControl` | 同名 | `Ignore` 被拒 |
| `booterrorux` | `{default}` | `Simple` / `Standard` / `Legacy` | 同名 | 整数 0 被拒 |
| `bootshutdowndisabled` | `{default}` | `on` / `Yes` | `Yes` | |
| `quietboot` | `{default}` | `Yes` | `Yes` | **禁止使用** |
| `displaybootmenu` | `{bootmgr}` | `Yes` / `No` | 同名 | `{default}` 上不支持 |
| `optionsedit` | `{bootmgr}` / `{default}` | `No` / `Yes` | 同名 | F10 编辑器 |
| `onetimeadvancedoptions` | `{default}` | `on` / `Yes` | `Yes` | |
| `testsigning` | `{default}` | `on` / `Yes` / `Off` | `Yes` / `No` | |
| `nointegritychecks` | `{default}` | `on` / `Off` | `Yes` / `No` | SB 开启时无效 |
| `winpe` | `{default}` | `Yes` / `No` | 同名 | 必须 Yes |
| `detecthal` | `{default}` | `Yes` / `No` | 同名 | ARM64 惰性 |
| `halbreakpoint` | `{default}` | `Yes` / `No` | 同名 | |
| `usefirmwarepcisettings` | `{default}` | `Yes` / `No` | 同名 | |
| `safeboot` | `{default}` | `Minimal` / `Network` / `DsRepair` | 同名 | `AlternateShell`/`No` 被拒 |
| `novesa` / `highestmode` / `vga` | `{default}` | `Yes` / `on` / `No` | 同名 / `vga Yes` | `vga` 无 `Auto` |
| `firstboot` | `{default}` / `{bootmgr}` | — | — | **被拒：element not recognized** |
| `ems` | `{default}` | `Yes` / `No` | 同名 | |
| `bootems` / `emsport` / `emsbaudrate` | `{emssettings}` | `Yes` / `1` / `115200` | 同名 | |
| `debug` | `{default}` | `Yes` / `No` | 同名 | 无传输时禁止 |
| `debugtype` | `{dbgsettings}` | `Serial` / `USB` / `NET` / `Local` | 同名 | |
| `debugport` / `baudrate` / `busparams` / `targetname` / `key` / `hostip` / `port` / `dhcp` | `{dbgsettings}` | 对应值 | 同名 | `nodhcp` 不是元素名；用 `dhcp No` |
| `hypervisorlaunchtype` / `vsmlaunchtype` | `{default}` | `Off` / `Auto` / `On`（VSM 仅 Off/Auto） | 同名 | 第 4 刷备选 |
| `graphicsmodedisabled` | `{default}` | `on` | `Yes` | **禁止** |

## 附录 B：本轮的组合 BCD 与读回证据

所有文件在 `E:\rom\work\woa\boot-cause-20261201\_bcd-lab\`；全部 **16,384 B**；均从与 `internal-esp\BCD_extracted` 语义等价的副本（`BCD.orig`，提取自 300 MiB `lenovocust` 启动镜像）构造，逐项 `/enum /v` 读回。

| 文件 | 内容 | 大小 | SHA256 | 读回证据 |
|---|---|---:|---|---|
| `V1_single_core_observe.bcd` | `numproc 1` + `sos` + `nocrashautoreboot` + `bootlog` | 16,384 | `4F08454B360A6B965967B10ADF34D7C0DDA6203F3B670EDCBA8F0BD73E77BB3B` | `V1_*.readback.txt` |
| `V2_3gb_observe.bcd` | `truncatememory 0xC0000000` + 观测（**仅留作证据，不建议刷**） | 16,384 | `B295D9E6C0F6CB39CD2375D50A4B804736FD4469DEB5B2F7B718DE47B5A5EEA7` | `V2_*.readback.txt` |
| `V3_visibility.bcd` | 组合 B：错误屏/菜单/蓝屏留字全开 | 16,384 | `CC9C2267542FD9D4F92FE7EE6E710723C533947085E8552D85DE7A0101A53D8E` | `V3_*.readback.txt` |
| `V4_testsign_observe.bcd` | 组合 C：`testsigning` + `nointegritychecks` + 观测 | 16,384 | `5BAD1137E747E39C21AAB79BD45E8F45B2E7A32E8269F48ADD3F8005DEF194F2` | `/enum` 读回见 §6 组合 C |

> SHA256 只用于对齐本轮快照；`bcdedit` 每次打开都会重写 hive（序列号/内嵌路径变化），**重新生成时哈希必然不同**，以读回的元素为准。

---

## 附录 C：一句话给 captain

**BCD 没有配错，也没有"隐藏开关"能修好 winload 之后的卡死**：24 项里只有 `numproc`/`onecpu` 是真正的因果旋钮，内存类在本机是空操作/毒药，x86 遗留与无传输的调试项全是 no-op。建议按 **A（numproc 1 + sos/nocrash/bootlog）→ B（错误屏/菜单全开做可见性校准）→ C（testsigning/nointegritychecks 给自写观测驱动开门）** 三刷；若 A/B 都无字无变化，就别再刷 BCD，转 `11-debug.md` 的 KDNET-EEM（补 DBG2）或自写帧缓冲/ramoops 驱动，以及 `04-memmap.md` 的 UEFI 内存图判据。

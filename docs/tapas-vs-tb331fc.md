# t1 — Mu-Silicium 上游 `tapasPkg` vs 我们自建 `tb331fcPkg` 逐项对比

> 任务：找出我们自建平台包相对上游 tapasPkg（同为 SM6225 / DivarPkg）缺了什么 / 做错了什么，
> 特别是会导致 BDS 阶段 `EfiBootManagerConnectAll` 极慢或走不完的地方。
> 纯离线：只读源码、只读日志与设备树，没有改任何源码、没有碰设备。
>
> 生成时间：2026-12-02。审计对象：`E:\rom\work\woa\v8-src\TB331FC_UEFI`（Windows 侧）+ WSL `ub` 发行版 `/root/woa/uefi-tb128fu`（**真正的构建树**）。

---

## 0. 结论摘要（先看这 8 条）

| # | 结论 | 证据强度 |
|---|---|---|
| 1 | **驱动清单、USB/Fat/UFS/Partition 栈与上游 tapas 完全一致**（DXE.inc 73→74 项，唯一新增是我们自己的 `Tb331fcLogDumpDxe`）。"我们少装/多装了哪个驱动"这条假设可以排除。 | 已证实 |
| 2 | **内存图是全套差异里唯一实质性的平台差异**：我们少了 4 段 Resev（removed/TZ apps、CDSP secure、AOP/SecApps 尾、LAST LOG），并把 PIL Reserved 缩短了 16 MB。运行时这 5 段全部变成 `conv`（可分配），见 §2.1 与 §4。 | 已证实（代码 + 运行日志 + 本机 DT） |
| 3 | `0x60000000 + 0x03900000` 在我们 `MemoryMapLib.c` 里**根本没有这一条**（不是写成 conv，是"没写"）；运行时是 `RamManagerDxe` 把"可用内存范围里没有被描述符覆盖的空洞"自动补成 conventional。**这是机制，不是笔误**。 | 已证实（代码路径 + 日志） |
| 4 | 该段在 **TB331FC 本机**确实是保留区：本机 `fdt0.dts` 有 `removed_region@60000000 { no-map; reg = <0 0x60000000 0 0x3900000>; }`，且我们自己的 `TzAppsRegnAddr=0x61800000 / Size=0x2100000` 整个落在里面。→ **单列高危差异**（§4.3）。 | 已证实（本机 DT + 配置） |
| 5 | 但**它并不是本次 ConnectAll 停住的直接原因**：exp16 日志里 4 次 MEMMAP dump 显示该段始终完整未被分配，停住点在第 58 个 handle = **UFS LUN4**（§2.7 / §4.3）。 | 已证实（日志） |
| 6 | ConnectAll 的直接停点：`BMCONN: [58/239] VenHw(D33F1985-F107-4A85-BE38-68DC7AD32CEA)` → `Installed Fat filesystem` → 日志结束。GUID = `gEfiUfsLU4Guid`。**与队长给的 exp15/16/17 证据链一致**。 | 已证实 |
| 7 | **构建产物与文档脱节**：真实构建树 `/root/woa/uefi-tb128fu` 的 `PlatformBootManager.c` 只有 1986 B，`grep HideUfsLun4\|D33F1985` = 0；`build_in_wsl.sh` / `build_uefi.py` 里没有任何 apply-quirks 步骤；三个 `patch_*.py` 还写着旧路径 `/home/pluto/uefi_work`。skill 里"已验证的修复"没进产物（§2.9）。 | 已证实（WSL 实测） |
| 8 | 我们和 topaz 确实是**同一棵 Mu-Silicium 树、只差 `-d`**：`Mu-tapas.img`（1312768 B，11-21 22:45）与 `Mu-tb331fc.img`（3162112 B，12-02 22:26）并列在 `/root/woa/uefi-tb128fu`。所以"上游文件差异"几乎为零，差异全在我们自己的 platform 目录 + overlay + 手工补丁。 | 已证实 |

---

## 1. 基线与方法

| 项 | 值 |
|---|---|
| 上游仓库 | `Project-Silicium/Mu-Silicium`，本地克隆 `E:\rom\work\woa\v8-src\TB331FC_UEFI\Mu-Silicium`，HEAD `30cadfb43a8c2a234117a5503ca5b5c0058116c1`（2026-11-25，"The great exynos exynosisation (#2201)"） |
| tapasPkg 新鲜度 | GitHub API `commits?path=Platforms/Xiaomi/tapasPkg` 最新一次改动 = `a8ca6f0d…` **2026-08-29**（"Update ACPI Usage"）。克隆点晚于它 → **本地 tapasPkg == 上游 HEAD**，`git status` 也证明 tapasPkg 干净（只有 `?? Platforms/Lenovo/tb331fcPkg/`、`?? Resources/Configs/tb331fc.toml` 两个未跟踪项）。 |
| 对照平台 | 同 SoC：`Platforms/Xiaomi/spesPkg`、`sweet_k6aPkg`（结论：见 §2.3 注） |
| 构建树（真实） | WSL 发行版 **`ub`**：`/root/woa/uefi-tb128fu`（默认 `Ubuntu` 发行版的 vhdx 已丢，必须 `wsl -d ub`） |
| 关键坑 | `tb331fc_overlay/` 会在构建时**覆盖**树内 `Platforms/Lenovo/`（`build_in_wsl.sh` 里 `cp -r .../tb331fc_overlay/Platforms/Lenovo Platforms/`），所以**树内 `Mu-Silicium/Platforms/Lenovo/tb331fcPkg/` 那份是过期副本，不能拿它下结论**（§2.1 给两版差异）。实测 WSL 构建树的 4 个关键文件与 overlay 逐字节一致：`MemoryMapLib.c` md5 `745c3a66dca6680cefc69c8fc8f8457e`、`DXE.inc` `ad872f29…`、`tb331fc.dsc` `b1d76bc5…`（Windows 侧 overlay 同值）。 |

---

## 2. 差异清单

### 2.1 `Library/MemoryMapLib/MemoryMapLib.c` — 全量逐条（本任务的核心）

三份我们自己的文件并存，**先分清哪份算数**：

| 文件 | 大小 | 是什么 |
|---|---|---|
| `tb331fc_overlay/Platforms/Lenovo/tb331fcPkg/Library/MemoryMapLib/MemoryMapLib.c` | 6279 B | **真正进构建的版本**（WSL 树同 md5） |
| `Mu-Silicium/Platforms/Lenovo/tb331fcPkg/Library/MemoryMapLib/MemoryMapLib.c` | 6170 B | 树内过期副本（DXE 堆还在 `0x53F00000`） |
| `E:\rom\work\woa\tb331fc\uefi-tb128fu\…\MemoryMapLib.c`（及 `fd-dxe-audit/src/MemoryMapLib.c`） | 8248 B | 2026-11-21 的旧版，按本机 DT 逐节点建的图（有 Removed Region） |

#### (a) DDR 区：tapas 上游 vs 我们（overlay = 构建版）

| # | 区域 | tapas 上游（`Platforms/Xiaomi/tapasPkg/…/MemoryMapLib.c`） | 我们（`tb331fc_overlay/…/MemoryMapLib.c`） | 判 |
|---|---|---|---|---|
| 9 | HYP | `0x45700000, 0x00600000, AddMem, SYS_MEM, SYS_MEM_CAP, Reserv, WRITE_BACK_XN` | 同 | 同 |
| 10 | Boot Info | —（无） | `0x45D00000, 0x00020000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK_XN` | **新增**；只覆盖 AOP 段的 128 KB，且类型是 BsData 不是 Reserv |
| 11 | SMEM | `0x46000000, 0x00200000, MEM_RES, WRITE_COMBINEABLE, Reserv, UNCACHED_UNBUFFERED_XN` | 同 | 同 |
| 12 | PIL Reserved | `0x4AB00000, 0x0A400000`（→ `0x54F00000`） | `0x4AB00000, 0x09400000`（→ `0x53F00000`） | **长度 −0x1000000(−16 MB)** |
| 13 | DXE Heap | `0x63900000, 0x04500000, SYS_MEM, SYS_MEM_CAP, Conv, WRITE_BACK` | 同（overlay） | 同（树内过期副本是 `0x53F00000,0x02800000`，**错**） |
| 14 | DBI Dump | `0x56700000, 0x00A00000, NoHob, MMAP_IO, INITIALIZED, Conv, UNCACHED_UNBUFFERED_XN` | 同 | 同（NoHob ⇒ 运行时会变 conv） |
| 15 | Sched Heap | `0x57100000, 0x00400000, BsData, WRITE_BACK_XN` | 同 | 同 |
| 16 | Display Reserved | `0x5C000000, 0x01000000, MEM_RES, SYS_MEM_CAP, Reserv, **WRITE_THROUGH_XN**` | 同址同长，`**UNCACHED_UNBUFFERED_XN**` | **cache 属性不同**（显示通刷，与 ConnectAll 无关） |
| 17 | LAST LOG | `0x5D000000, 0x00400000, SYS_MEM, SYS_MEM_CAP, Reserv, WRITE_BACK_XN` | —（无） | **删除 → 运行时 conv** |
| 18 | FV Region | `0x5F800000, 0x00200000, BsData, WRITE_BACK_XN` | 同 | 同 |
| 19 | ABOOT FV | —（无） | `0x5FA00000, 0x00200000, SYS_MEM, SYS_MEM_CAP, Reserv, WRITE_BACK` | 新增（来自本机 `uefiplat.cfg:20`） |
| 20 | UEFI FD | `0x5FC00000, 0x00300000, BsData, WRITE_BACK` | `0x5F400000, 0x00300000, BsData, WRITE_BACK` | **地址不同**：我们把 FD 挪到 `0x5F400000`（日志 `SEC: entry FD 0x5F400000+0x300000` 证实），并把原 XBL FD 位置改名为 `FD Reserved` |
| 21 | FD Reserved | —（无） | `0x5FC00000, 0x00300000, SYS_MEM, SYS_MEM_CAP, Reserv, WRITE_BACK` | 新增（保护 stock XBL FD） |
| 22 | SEC Heap / CPU Vectors / MMU PageTables / UEFI Stack / Log Buffer / Info Blk | `0x5FF00000+0x8C000` / — / `0x5FF8D000+0x3000` / `0x5FF90000+0x40000` / `0x5FFF7000+0x8000` / `0x5FFFF000+0x1000` | 同 + `CPU Vectors 0x5FF8C000+0x1000, BsData, WRITE_BACK` | 只多了 CPU Vectors |
| — | **`0x60000000 + 0x03900000`（Removed / TZ apps）** | **无此条** → 见 §4（上游也没有；topaz 补丁才有） | **无此条** | **两版都没有，但运行时行为不同**（§4.2） |
| — | **CDSP Secure `0x46200000+0x01E00000`** | 无 | 无 | 两版都没有 |
| — | **AOP / SecApps `0x45D00000+0x00300000`** | 无 | 无（只有 128 KB 的 Boot Info） | 两版都没有 |
| 65 | APSS_GIC500_GICR | `0x0F300000, 0x00020000` | `0x0F300000, **0x00100000**` | 我们更正确（8 核 × 0x20000 = 0x100000），与 `uefiplat.cfg:66` 一致 |

> 其它 30 余条 `RegisterMap` / IMEM / RPM 条目两版逐字相同（`0x003C0000`…`0x0F520000`），无差异。
> 旧版（8248 B，`uefi-tb128fu`）里出现的 `{"Removed Region", 0x60000000, 0x03900000, AddMem, MEM_RES, WRITE_COMBINEABLE, Reserv, UNCACHED_UNBUFFERED_XN}`（第 57 行）、
> `{"CDSP Secure", 0x46200000, 0x01E00000, …Reserv, UNCACHED_UNBUFFERED_XN}`（第 43 行）、
> `{"XBL AOP", 0x45E00000, 0x00140000, …}`（第 40 行）、`{"Sec Apps", 0x45FFF000, 0x00001000, …}`（第 41 行）、
> `{"PIL Reserved", 0x4AB00000, 0x0B270000, …}`（第 45 行）、`{"DXE Heap", 0x5D000000, 0x02800000, …}`（第 49 行）
> ——**这一版比现在构建的那一版更接近真机 DT**，是被后来的"按 stock `uefiplat.cfg` 重写"覆盖掉的。

#### (b) 我们这版的来源 = 本机 stock `xbl.elf` 的 `uefiplat.cfg`

`E:\rom\work\woa\v8-src\TB331FC_UEFI\uefiplat.cfg`（用 `extract_xbl.py` 从 `TB331FC_GSI_Kit/08_一键刷机/fw/xbl.elf` 抽出的 `[MemoryMap]`）：

```
 11: 0x45D00000, 0x00020000, "Boot Info",         AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK_XN
 14: 0x4AB00000, 0x09400000, "PIL Reserved",      AddMem, MEM_RES, WRITE_COMBINEABLE, Reserv, UNCACHED_UNBUFFERED_XN
 15: 0x53F00000, 0x02800000, "DXE Heap",          AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK
 20: 0x5FA00000, 0x00200000, "ABOOT FV",          AddMem, SYS_MEM, SYS_MEM_CAP, Reserv, WRITE_BACK
 66: 0x0F300000, 0x00100000, "APSS_GIC500_GICR",  AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE
148: TzAppsRegnAddr = 0x61800000
149: TzAppsRegnSize = 0x02100000
```

即：**我们的内存图 = 本机 stock XBL 给"高通自家 UEFI"用的那张表**（但它漏掉 TZ/XPU 的 carveout，见 §4）。
`uefiplat.cfg` 里**没有** `0x60000000`、没有 `0x46200000`、也没有 `0x45E00000` —— 所以我们照抄时自然就漏了。这是"来源正确但来源本身不完整"的典型。

#### (c) 为什么"漏写"会等于"变成可分配"（机制，回答队长问题 1 的关键）

`Silicon/Silicium/SiliciumPkg/Drivers/RamManagerDxe/RamManager.c`：

```c
 66:   DEBUG ((EFI_D_WARN, "Successfully Mapped RAM Range: 0x%p - 0x%p\n", Base, End));
 ...
 97:     if (RegionBase > CurrentRangeBase) {
 99:       HandleRamRange (CurrentRangeBase, RegionBase - CurrentRangeBase);   // 空洞 → MapMemoryRegion(EfiConventionalMemory)
100:     }
```

`ManageRam()` 先取"可用内存范围"（`GetUsableMemoryRanges`，来自引导链的 DDR 范围，本机是 `0x40000000..0x7CC00000` + `0x80000000..0x1C0000000`），
再把每个"可用范围内、没有被任何内存描述符覆盖的空洞"补成 `EfiConventionalMemory`。
**所以 MemoryMapLib 里"没写"= 免费内存**，不是"忽略"。exp16 日志第 168–179 行就是这批补图的产物：

```
168: Successfully Mapped RAM Range: 0x40000000 - 0x45700000
169: Successfully Mapped RAM Range: 0x45D20000 - 0x46000000     ← AOP 尾 + SecApps
170: Successfully Mapped RAM Range: 0x46200000 - 0x4AB00000     ← CDSP secure + 0x48000000..0x4AB00000
171: Successfully Mapped RAM Range: 0x53F00000 - 0x57100000     ← PIL 尾 + IPA/GPU/video + DBI dump
172: Successfully Mapped RAM Range: 0x57500000 - 0x5C000000
173: Successfully Mapped RAM Range: 0x5D000000 - 0x5F400000     ← 含 tapas 的 LAST LOG
176: Successfully Mapped RAM Range: 0x60000000 - 0x63900000     ← removed/TZ apps ★
177: Successfully Mapped RAM Range: 0x67E00000 - 0x7CC00000
178: Successfully Mapped RAM Range: 0x80000000 - 0x100000000
179: Successfully Mapped RAM Range: 0x100000000 - 0x1C0000000
```

### 2.2 `Library/ConfigurationMapLib/ConfigurationMapLib.c` — 32 条逐字相同

`tapasPkg` 与 `tb331fcPkg` 的 `gConfigurationDescriptor[]` **完全一致**（`NumCpusFuseAddr 0x5C04C`、`EnableShell 0x1`、`NumCpus 8`、`EnableUfsIOC 0`、`UfsSmmuConfigForOtherBootDev 1`、`SecurityFlag 0xC4`、`EnableMultiThreading 1`…），
仅注释不同。两处要记住的值（同一文件 27–29 行，两版一致）：

```c
 26:   {"SecurityFlag", 0xC4},              // = 0x80 LoadKeymaster | 0x40 LoadSecApp | 0x4 CommonMbn
 27:   {"TzAppsRegnAddr", 0x61800000},
 28:   {"TzAppsRegnSize", 0x02100000},      // → 0x61800000..0x63900000，整段落在 removed_region 内
```

### 2.3 `Include/DXE.inc` 与 `Include/APRIORI.inc` — **语义零差异**

做法：把 `Binaries/tb331fc`→`Binaries/tapas`、`tb331fcPkg`→`tapasPkg` 归一化后逐行 `Compare-Object`，并剔除我们新增的 `Tb331fcLogDumpDxe` 及其注释。结果：

- `DXE.inc`：剩 5 处差异，全部是**空格**（`SmemDxe.inf  ` 尾随空格）和注释里 `correct`→`correctly` 的拼写。
- `APRIORI.inc`：剩 2 处，只有那句注释拼写。
- INF 条目数：tapas 73 → 我们 74（+`Tb331fcLogDumpDxe`）。

也就是说 **USB 栈、Fat、UFS、Partition、Bds 的装配与上游完全一致**，逐个对照（行号为各自文件）：

| 组件 | tapas | overlay |
|---|---|---|
| `Binaries/*/MdeModulePkg/Universal/Disk/PartitionDxe/PartitionDxe.inf` | 40 | 40 |
| `FatPkg/EnhancedFatDxe/Fat.inf` | 42 | 42 |
| `Binaries/*/QcomPkg/Drivers/UFSDxe/UFSDxe.inf` | 54 | 54 |
| `Binaries/generic/QcomPkg/Drivers/XhciDxe/XhciDxe.inf` | 75 | 75 |
| `Binaries/*/QcomPkg/Drivers/UsbConfigDxe/UsbConfigDxe.inf` | 83 | 83 |
| `INF MdeModulePkg/Universal/BdsDxe/BdsDxe.inf` | 89 | 92（前面插了 90 `Tb331fcLogDumpDxe`） |

- `APRIORI.inc` 里同样只差路径，`PartitionDxe`/`Fat`/`UFSDxe`/`UsbConfigDxe`/`BdsDxe` 均在同一 APRIORI 批次，顺序一致。
- 唯一"我们跑、他们不跑"的驱动：`Platforms/Lenovo/tb331fcPkg/Drivers/Tb331fcLogDumpDxe/`（我们自己的调试日志 dump 驱动，DXE.inc:90、tb331fc.dsc `[Components]`）。它只在 `ReadyToBoot` 时写 `\UEFILOG.TXT`，不参与 ConnectAll。
- **没有"他们跑我们不跑"的驱动。**

> 对照 `spesPkg` / `sweet_k6aPkg`（同 SM6225）：这两个包的 `DXE.inc` 与 tapas 属同一模板（`Binaries/<device>/…` 全量 Qcom 驱动 + `XhciPciEmulationDxe` + `EnhancedFatDxe`），所以"上游同 SoC 平台都跑同一套栈"这个结论对我们成立——**驱动集合不是我们独有的风险面**。

### 2.4 `tb331fc.dsc` vs `tapas.dsc`

| 项 | tapas.dsc | 我们（overlay 构建版） | 备注 |
|---|---|---|---|
| `PLATFORM_NAME/GUID/OUTPUT_DIR/FLASH_DEFINITION` | `tapas` / `B365F6C4…` / `Build/tapasPkg` / `tapasPkg/tapas.fdf` | `tb331fc` / `7D4A1E92…` / `Build/tb331fcPkg` / `tb331fcPkg/tb331fc.fdf` | 必须改，无风险 |
| `USE_CUSTOM_DISPLAY_DRIVER` | `0`（第 26 行） | `0`（第 26 行） | 同 → 都走 `SimpleFbDxe`，`DisplayDxe` 与 panel XML 都不进 FV |
| `SOC_TYPE` | `1`（第 32 行，= SM6225-AD） | `1`（第 32 行） | **同**；⚠️ 注意：TB331FC 是 SM6225-**AD**，上游 tapas 也选 1，所以这项没分歧 |
| SMBIOS `PcdSmbiosSystem*` | Xiaomi / Redmi Note 12 4G / tapas | Lenovo / Xiaoxin Pad 2024 / TB331FC | 只影响 SMBIOS 字符串 |
| `PcdFrameBufferWidth/Height` | 1080 × 2400 | 1200 × **2000**（overlay；树内副本是 1920） | skill `references/01-hardware-memory-map.md:13` 说真机 DT 是 `1200×2000`，overlay 是对的 |
| `gQcomPkgTokenSpaceGuid.PcdPlatformType` | `"LA"`（第 67 行） | `"LA"`（第 67 行） | **同**（见 §2.5） |
| `MemoryMapLib` / `ConfigurationMapLib` 指向 | `tapasPkg/…` | `tb331fcPkg/…` | 机制相同 |
| `[Components]` ACPI | `tapas/AcpiTables.inf`（第 84 行） | **仍然是 `tapas/AcpiTables.inf`**（overlay 第 89 行） | ★ 见 §2.6 |
| `[Components]` 其它 | — | + `tb331fcPkg/Drivers/Tb331fcLogDumpDxe/Tb331fcLogDumpDxe.inf` | 我们自己的调试驱动 |

### 2.5 平台类型 / PlatformInfo —— 无差异

- 两个 DSC 都是 `gQcomPkgTokenSpaceGuid.PcdPlatformType|"LA"`（各自第 67 行），也就是 `PlatformInfoDxe` 发布的 `EFI_PLATFORMINFO_TYPE` 相同（LA = Linux/Android 语义，不是 Windows）。
- `Binaries/tb331fc/QcomPkg/Drivers/PlatformInfoDxe/PlatformInfoDxe.inf`、`UsbConfigDxe.inf`、`UfsDxe.inf` 的 `[Defines]`（GUID/ENTRY_POINT/`Depex TRUE`）与上游模板一致；`UsbConfigDxe` 的"platform type"来自 PCD，不来自 .inf，因此**没有"我们写错 platform type"这回事**。
- 设备树开关：tapas 的 `tapas.fdf:99-103` 里 DT 块本来就是注释掉的，我们在 `tb331fc.fdf` 里直接删掉——**功能等价**（都没有 DtPlatformDxe / DeviceTreeBlob）。
- `Resources/Configs/tb331fc.toml` vs `tapas.toml` 只有两项：`append_dtb = false`（tapas `true`）、`header_version = 4`（tapas `1`）。这是我们 GKI v4 未压缩 boot 打包方式决定的（`tb331fc_overlay/scripts/pack_v4_uncompressed.py`），和 BDS 无关。

### 2.6 `tapasPkg/.fdf` 与 BootGraphicsLib / MsBootPolicy / Bds 配置

- **FDF 主体逐行等价**：`[FD.SILICIUM_UEFI]` / `[FV.FvMain]` / `[FV.FVMAIN_COMPACT]` 的 `BaseAddress/Size/BlockSize/FvAlignment` 与全部 lock 属性相同；`RamManagerDxe`、`SmbiosDxe`、`SmBiosTableDxe`、`AcpiTableDxe`、`AcpiPlatformDxe`、`QcomPkg/Extra.fdf.inc`、`SiliciumPkg/Sec/Sec.inf`、`SiliciumPkg/Common.fdf.inc` 全在（tapas `tapas.fdf:87-105,125-133`；我们 `tb331fc.fdf:44-56,76-84`）。
- 我们**删掉的两块**都不进产物：`!if $(USE_CUSTOM_DISPLAY_DRIVER)==1` 的 7 个 panel XML（`RAW.inc` tapas 1–38 行）与注释掉的 DT 块。`USE_CUSTOM_DISPLAY_DRIVER = 0` ⇒ 上游那 7 个 `FILE FREEFORM` 本来也不生成。
- **BootGraphicsLib**：`Silicon/Silicium/SiliciumPkg/SiliciumPkg.dsc.inc:218  BootGraphicsLib|MsGraphicsPkg/Library/BootGraphicsLib/BootGraphicsLib.inf`，由 `SiliciumPkg.dsc.inc` 统一提供，两个平台走同一份 → **无差异**；日志第 183 行也确认 `BootGraphicsResourceTableDxe.efi` 被加载。
- **MsBootPolicy**：`SiliciumPkg/SiliciumPkg.dsc.inc:241 MsBootPolicyLib|SiliciumPkg/Library/MsBootPolicyLib/MsBootPolicyLib.inf`、`:474 PcBdsPkg/MsBootPolicy/MsBootPolicy.inf`；FDF 侧经 `QcomPkg/Extra.fdf.inc → !include SiliciumPkg/Extra.fdf.inc:11 INF PcBdsPkg/MsBootPolicy/MsBootPolicy.inf` 进入 FV。两个平台**同一条链路**，无覆盖、无差异。
- **BDS 相关**：`BdsDxe` 在两版都在；我们的差异全在 `BootManagerLib` / `BootManagerMenuApp` 的**运行时打补丁**（§2.9），不在 .dsc/.fdf。
- ★ **ACPI 仍是 tapas 的**：`tb331fc.dsc:89` 与 `tb331fc.fdf:54` 都写 `tapas/AcpiTables.inf`。`DeviceBuild.py:40` 有 `"Silicium-ACPI/Platforms/Xiaomi"` 这条 PackagesPath，所以它解析到 `Silicium-ACPI/Platforms/Xiaomi/tapas/AcpiTables.inf` —— **我们在 Lenovo 平板上装的是 Redmi Note 12 4G 的 ACPI 表**。日志里紧接着报错：

```
185: Loading driver at 0x0006482E000 EntryPoint=0x0006482FAEC AcpiPlatform.efi
186: Error: Image at 0006482E000 start failed: 00000001
```

  `AcpiPlatformDxe` 启动失败（`EFI_LOAD_ERROR`），意味着这一版**很可能根本没装 ACPI 表**（或装载了不匹配 OEM 的表）。这不是 ConnectAll 停住的直接原因，但它让"进 Windows 后的设备齐不齐"没法保证，属于必须记录的平台差异（上游 tapas 用自己手机的表当然是对的；我们照抄路径就变成"手机表装在平板上"且还启动失败）。

### 2.7 运行时内存图实测（exp16 日志 `internal-esp/uefilog_now.txt`，= `exp15/16/17run` 同尺寸 19146 B 那份）

- 第 5 行 `SEC: entry FD 0x5F400000+0x300000` → 与 overlay 的 `UEFI FD 0x5F400000` 一致（树内过期副本是 `0x5FC00000`，所以**能反证构建版 = overlay**）。
- 第 20 行 `Memory Allocation 0x00000007 0x63900000 - 0x67DFFFFF` → DXE 堆 = `0x63900000 + 0x4500000`，与 tapas/overlay 相同。
- conv 段（第 221–236 行，第二次 dump 的十六进制版）：

```
221: MEMMAP: descriptors=92 conventional_blocks=15 conv_total_kb=5980752 conv_max_kb=5242880 conv_max_at=0x80000000 desc_size=48
222:   conv 0x40000000 + 0x5700000 (89088 KiB)
223:   conv 0x45D20000 + 0x2E0000 (2944 KiB)     ← AOP/SecApps 尾
224:   conv 0x46200000 + 0x4900000 (74752 KiB)    ← CDSP secure
225:   conv 0x53F00000 + 0x3200000 (51200 KiB)    ← PIL 尾 + IPA/GPU/video + DBI
227:   conv 0x5D000000 + 0x2400000 (36864 KiB)    ← 含 tapas 的 LAST LOG
230:   conv 0x60000000 + 0x3900000 (58368 KiB)    ← removed/TZ apps ★
231:   conv 0x63900000 + 0x474000 (4560 KiB)      ← 堆的剩余
```
- 该段在**四次 dump 里都保持完整**（第 211/230/294/347/373/388 行，均为 `0x60000000 + 0x3900000` 未切分），说明到停住为止**没有任何分配落进去**。

### 2.8 ConnectAll 停点（与 t5 前提一致）

```
 336: BMCONN: [54/239] VenHw(860845C1-BE09-4355-8BC1-30D64FF8E63A)   ← UFS LU0, returned
 355: BMCONN: [54/239] returned
 356: BMCONN: [55/239] VenHw(8D90D477-39A3-4A38-AB9E-586FF69ED051)   ← UFS LU1
 358: BMCONN: [56/239] VenHw(EDF85868-87EC-4F77-9CDA-5F10DF2FE601)   ← UFS LU2
 360: BMCONN: [57/239] VenHw(1AE69024-8AEB-4DF8-BC98-0032DBDF5024)   ← UFS LU3
 362: BMCONN: [58/239] VenHw(D33F1985-F107-4A85-BE38-68DC7AD32CEA)   ← UFS LU4 ★ 无 returned
 363: Installed Fat filesystem on 66815698                            ← FatDxe 在 LUN4 上挂卷
 364-392: MEMMAP dump …（日志到此结束，total=12462）
```

GUID 来源：`Silicon/Qualcomm/QcomPkg/QcomPkg.dec:37  gEfiUfsLU4Guid = { 0xD33F1985, 0xF107, 0x4A85, { 0xBE,0x38,0x68,0xDC,0x7A,0xD3,0x2C,0xEA } }`（LU0–LU7 见同文件 33–40 行）。
skill 侧同结论：`lenovo-tb331fc-uefi-skill/references/01-hardware-memory-map.md:34`「**LUN 4** … Android firmware（abl, boot, modem, dsp, tz, logfs…） — Hidden via `HideUfsLun4()`（prevents `EnhancedFatDxe` hang）」。
复现方法：`HideUfsLun4()` 在 `DeviceBootManagerBeforeConsole()` 里卸载 LU4 的 `BlockIo`（`tb331fc_overlay/scripts/patch_hide_lun4.py:26-49`，注入点 `Silicon/Qualcomm/QcomPkg/Library/PlatformBootManagerLib/PlatformBootManager.c`）。

### 2.9 我们覆写/热补的东西，以及"文档 vs 产物"脱节（队长要求长期防住的风险项）

**(a) overlay 相对树内 `tb331fcPkg` 的改动（`git diff --no-index` 全量核对）**

| 文件 | 改动 |
|---|---|
| `Library/MemoryMapLib/MemoryMapLib.c` | DXE 堆 `0x53F00000+0x2800000` → `0x63900000+0x4500000`；`Display Reserved` `WRITE_THROUGH_XN` → `UNCACHED_UNBUFFERED_XN`；新增 `UEFI FD 0x5F400000`、`FD Reserved 0x5FC00000 (Reserv)`；原 `UEFI FD 0x5FC00000` 项被拆成上面两条 |
| `tb331fc.dsc` | `PcdFrameBufferHeight 1920 → 2000`；`[Components]` + `Tb331fcLogDumpDxe` |
| `Include/DXE.inc` | + `INF tb331fcPkg/Drivers/Tb331fcLogDumpDxe/Tb331fcLogDumpDxe.inf`（第 90 行） |
| `Binaries/tb331fc/QcomPkg/Drivers/ClockDxe/ClockDxe.inf` | `PE32|ClockDxe.efi` → `PE32|**ClockDxe.patched.efi**`（树内副本仍是未打补丁的那个） |
| `Binaries/tb331fc/QcomPkg/Drivers/EnvDxe/EnvDxe.efi` | 与树内副本**字节不同**（同尺寸 65536 B）——来源需确认 |
| 其余 120 个 Binaries 文件 | 与树内副本逐字节相同 |

`ClockDxe` 的三个版本互不相同（sha256 前 24 位）：root `tapas_ClockDxe.efi`=`1837AFD863C9D170C0411A14`、root `tapas_ClockDxe.patched.efi`=`52A959F3293D920B81E706DD`、`Binaries/tb331fc/…/ClockDxe.efi`=`C7ECB890EB805E0A6CD96E34`、`ClockDxe.patched.efi`=`6FE5BE2BA8218C91626D726F`。
→ 我们实际用的是**自己从 TB331FC stock XBL 抽出来再打补丁**的那份（不是 tapas 的），这点是对的；代价是"平台驱动 ≠ 上游同款"，出问题时要先怀疑它。

**(b) 运行时热补（不在交付物里，靠手工脚本）**

| 脚本 | 目标文件 | 作用 |
|---|---|---|
| `tb331fc_overlay/scripts/Boot-Manager.patch` | `Mu_Basecore/MdeModulePkg/Application/BootManagerMenuApp/BootManagerMenu.c` | 加 Power Off / Exit、过滤 "UEFI Misc Device"、`BMCA:`/`BMCONN:` 调试打印（日志里那些行的来源） |
| `patch_menu_dbg.py` | 同上 | 在 `EfiBootManagerConnectAll` 后加 `[MENU] ConnectAll done` |
| `patch_bm_dbg.py` | `Silicon/Silicium/SiliciumPkg/Library/BootManagerLib/BootManager.c` | BootManager 调试打印 |
| `patch_power_confirm.py` | `Resources/MuPatches/Boot-Manager.patch` + Mu_Basecore | 重放/修正上面那个 patch |
| `patch_hide_lun4.py` / `overlay/scripts/patch_hide_lun4.py` | `PlatformBootManagerLib/PlatformBootManager.c` | **HideUfsLun4()（关键修复）** |

**脱节事实（WSL `ub` 实测，2026-12-02）**

```
/root/woa/uefi-tb128fu/Mu-tapas.img          1312768 B   Nov 21 22:45
/root/woa/uefi-tb128fu/Mu-tb331fc.img        3162112 B   Dec  2 22:26     ← exp16 就是它
/root/woa/uefi-tb128fu/Platforms/Lenovo/tb331fcPkg/Library/MemoryMapLib/MemoryMapLib.c          6279 B
/root/woa/uefi-tb128fu/Silicon/Qualcomm/QcomPkg/Library/PlatformBootManagerLib/PlatformBootManager.c  1986 B
grep -c 'HideUfsLun4\|D33F1985'  → 0
```

- 也就是说：`HideUfsLun4()` **不在** exp15/16/17 的构建树里，所以 `DeviceBootManagerBeforeConsole()` 是原版 `return NULL`，LUN4 的 `BlockIo` 一直在 → 和日志第 362–363 行完全吻合。
- 三个 `patch_*.py` 写死 `/home/pluto/uefi_work/Mu-Silicium`（`patch_hide_lun4.py:7`、`patch_bm_dbg.py:3` 等），而真实树是 `/root/woa/uefi-tb128fu` → **即使手工跑过也打在了另一份树上**。
- `build_in_wsl.sh` 的步骤只有：复制 overlay → `stuart --update` → `build_uefi.py` → 打包；**没有 apply-quirks 步骤**，`build_uefi.py` 也不调任何 `patch_*.py`（只在 `Resources/MuPatches` 里找平台 patch 并应用到 Mu 子模块，和 HideUfsLun4 无关）。
- 结论：**"skill 里已验证的修复"与"实际刷进去的固件"之间没有任何机制保证一致**。这本身要作为长期风险项（见 §5 第 0 条）。

---

## 3. 对我们 `ConnectAll` 的可能影响（逐条判定：直接 / 潜在 / 无关）

| # | 差异 | 对 ConnectAll 的影响 | 判定 |
|---|---|---|---|
| A | `removed/TZ apps 0x60000000+0x3900000` 未保留 → 运行期 conv | 见 §4.3。**本次日志里尚未被分配**，所以不是本次停住的直接原因；但一旦被分配（UEFI 后期大块 `AllocatePages`、或 Windows `bootmgfw`/内核把 58 MB conv 当空闲内存用），就可能撞 TZ/XPU → 表现会是**崩溃/数据异常**多于"变慢"，若是 DMA 目标则表现为**超时后卡死** | 潜在（高危） |
| B | `CDSP secure 0x46200000+0x1E00000` 未保留 → conv | 这块紧挨着 DXE 前段低地址空闲区；若某个驱动用固定地址/大页分配落到这里，CDSP 的 secure 侧（TZ 管）会与 AP 争用 | 潜在 |
| C | `AOP/SecApps 0x45D20000..0x46000000` conv | AOP 的 message RAM 在 `0x45E00000`（本机 DT `xbl_aop_region`）；AOP 在 UEFI 期间仍在跑（时钟/RPM）。风险低于 B（AOP 一般只用自己那块），但 `Boot Info` 128 KB 用 `BsData` 而不是 `Reserv` 也不严谨 | 潜在（低-中） |
| D | `PIL Reserved` 由 `0x0A400000` 缩到 `0x09400000`（−16 MB），尾段 `0x53F00000..0x57100000` conv | 本机 DT 的 `pil_adsp_region 0x53800000+0x1E00000`、`ipa_fw/ipa_gsi/gpu/video 0x55600000..0x55D17000` 都在这段里；`uefipil.cfg` 的 `[AUTO]` 只列 `ABL`（`SPSS` 被注释），所以 UEFI 期 PIL **不会**加载 modem/adsp/cdsp → **UEFI 期基本无风险**，但 Windows 会把这 50 MB 当空闲用；若以后加了 ADSP/Modem 支持就会立刻踩 | 潜在（当前低） |
| E | `LAST LOG 0x5D000000+0x4MB` 被删 | 只是 bootloader 最后日志缓冲，UEFI 不读；被分配的后果是丢排障信息 | 无害（但丢了排障线索） |
| F | `DXE Heap` 位置（overlay 已改成 `0x63900000+0x4500000`，= tapas） | **这条我们是对的**。树内过期副本的 `0x53F00000+0x2800000` 会与上面 D 的 ADSP/video carveout 重叠 36 MB —— 若谁用树内那份构建，问题会更大 | 已修正 |
| G | `GICR` 长度 `0x100000`（我们）vs `0x20000`（上游） | 上游偏小（8 核只需 0x100000，上游只映射了 1 个核的 redistributor），我们更正确 | 我们更对 |
| H | `Display Reserved` 缓存属性 `UNCACHED_UNBUFFERED_XN` vs `WRITE_THROUGH_XN` | 只影响 `SimpleFbDxe` 的 Blt 是否能立刻见到 DDR 写入（skill `01-hardware-memory-map.md:22` 明确要求 UNCACHED） | 无关 ConnectAll |
| I | 驱动清单 / USB / Fat / UFS / Partition / Bds 配置 | **与上游完全一致** → "少装驱动导致 ConnectAll 变慢/走不完"这条**排除** | 无差异 |
| J | `tapas/AcpiTables.inf`（手机 ACPI）且 `AcpiPlatform.efi` 启动失败 | ConnectAll 本身不怎么依赖 ACPI（`XhciPciEmulationDxe` 自己造 PCI 根桥），但**Windows 侧设备可见性/EC/USB 端口**全指望它 | 潜在（BDS 之后） |
| K | `ClockDxe.patched.efi` / `EnvDxe.efi` 与上游不同源 | UFS/时钟初始化走的是我们自己补的 ClockDxe；如果 clock 没配好，UFS 读会**超时变慢**（"极慢"的一种可能形态），但 exp16 里 LU0–LU3 都能秒回，说明 UFS 基本通路正常 | 需留意（非本次） |
| L | `Build` 产物没打 `HideUfsLun4()` | **本次 ConnectAll 停住的直接原因**（§2.8/§2.9） | 直接（已定位） |

**一句话**：本次 `ConnectAll` 走不完的直接原因是 **L（构建没打 HideUfsLun4，卡在 UFS LU4 的 FatDxe 挂卷）**；内存图的 5 处"保留区被当空闲"是**并列的真实缺陷**，但它解释的是"后续（Windows 引导/大内存分配）会莫名其妙崩/卡"，而不是本次停住的位置。

---

## 4. 队长专项：`0x60000000+0x03900000` 与其余 topaz 保留区（同口径复核）

> 原则：topaz 补丁是"同 SoC 另一台机器"的结论，只当线索；**本机结论只用本机证据**。

### 4.1 问题 1：这段在我们的 `MemoryMapLib.c` 里到底写的什么类型？

**没有这一条。** 三份文件都查过：

- 构建版 `tb331fc_overlay/Platforms/Lenovo/tb331fcPkg/Library/MemoryMapLib/MemoryMapLib.c`（WSL 树同 md5 `745c3a66…`）：DDR 区只有 `HYP / Boot Info / SMEM / PIL Reserved / DXE Heap / DBI Dump / Sched Heap / Display Reserved / UEFI FD / FV Region / ABOOT FV / FD Reserved / SEC Heap / CPU Vectors / MMU PageTables / UEFI Stack / Log Buffer / Info Blk`（第 9–26 行），**没有 `0x60000000` 任何形态的条目**。
- 树内过期副本（6170 B）：同样没有。
- 旧版 `uefi-tb128fu/…/MemoryMapLib.c`：**有**，第 57 行
  `{"Removed Region", 0x60000000, 0x03900000, AddMem, MEM_RES, WRITE_COMBINEABLE, Reserv, UNCACHED_UNBUFFERED_XN}`。

所以准确表述是：**我们不是"把它标成 conv"，而是"没有描述它"**；而 `RamManagerDxe` 会把"可用范围里未被描述的空洞"补成 `EfiConventionalMemory`（`RamManager.c:97-100` + 日志 168–179），于是运行期显示为 conv（日志第 230 行 `conv 0x60000000 + 0x3900000 (58368 KiB)`）。
⚠️ 这与队长原来的表述有一处需要修正：**conv 不是 `MemoryMapLib.c` 里写的类型，而是"缺省值"**——这反而更糟，因为看代码看不出来，只有看运行时 map 或知道 RamManager 的补洞逻辑才会发现。

### 4.2 问题 2：本机证据判断它是不是真保留区

**是本机保留区。三条独立的本机证据，都不依赖 topaz：**

1. **本机库存 DT（最强）**：`E:\rom\work\vboot_work\fdt0.dts`（从 TB331FC stock ZUI `vb_dtb` 解出）第 515–519 行：
   ```dts
   removed_region@60000000 {
       no-map;
       reg = <0x00 0x60000000 0x00 0x3900000>;
       phandle = <0x13d>;
   };
   ```
   `no-map` 的语义就是"OS 不得映射、不得使用"。地址与长度和 topaz 补丁**完全一致**（0x60000000 / 0x3900000），但这是**我们这台机器自己的 DT**。
   同一份 DT 里还有 `qseecom_ta_region`（size `0x1000000`）等动态池，以及下面这些固定 carveout（第 491–567、605–609 行）：
   `hyp 0x45700000+0x600000`、`xbl_aop 0x45e00000+0x140000`、`sec_apps 0x45fff000+0x1000`、`smem 0x46000000+0x200000`、`modem 0x4ab00000+0x6900000`、`wlan_msa 0x51900000+0x100000`、`cdsp 0x51a00000+0x1e00000`、`pil_adsp 0x53800000+0x1e00000`、`ipa_fw 0x55600000+0x10000`、`ipa_gsi 0x55610000+0x5000`、`gpu 0x55615000+0x2000`、`video 0x55617000+0x700000`、`cdsp_sec 0x46200000+0x1e00000`。
2. **我们自己的配置把 TZ 安全应用放在里面**：`ConfigurationMapLib.c:27-28` `TzAppsRegnAddr = 0x61800000`、`TzAppsRegnSize = 0x02100000` → `0x61800000..0x63900000` 完全落在 `removed_region` 里；而 `SecurityFlag = 0xC4`（同文件 26 行）= `LoadKeymasterFlag(0x80) | LoadSecAppFlag(0x40) | CommonMbnLoadFlag(0x4)` → **UEFI 期确实会加载安全应用到这块内存**。
3. **布局自证**：我们的 DXE 堆起点 `0x63900000` 正好是 `removed_region` 的末端；上游 tapas 的堆也在 `0x63900000`；本机 `uefiplat.cfg` 的 `PIL Reserved` 终点 `0x53F00000` 与 `DXE Heap` 起点也是首尾相接。三方一致说明 `0x60000000..0x63900000` 在真机上就是"被拿走的 58 MB"（这也是 `reserved-memory` 里叫 *removed* 的含义：从可用 RAM 里"移除"）。skill 里我们自己也早写过：`lenovo-tb331fc-uefi-skill/references/01-hardware-memory-map.md:21`「`0x63900000..0x67DFFFFF` 是完全空闲 DDR（在 TZ `0x60000000..0x63900000` 之后）」。
4. 补充（Android 侧旁证）：旧版 `uefi-tb128fu/…/MemoryMapLib.c:1-32` 的头注释写明这套 carveout 是"the live TB331FC device tree (fdt0.dts of the stock ZUI vb_dtb)"核对过的，并且注明 `0x63900000..0x7cc00000` 才是空闲区。日志里 RamManager 又把 `0x67E00000..0x7CC00000`（342 MB）单独补成 conv，说明"`0x63900000` 之后才算干净空闲"这一点在运行时也成立。

### 4.3 问题 3：结论 + 单列高危差异 + 对 BDS 的影响形态

**结论：本机确实是保留区，而我们现在把它当空闲内存用（类型：未描述 → 运行期 conv；缓存属性：按 conv 默认走 `WRITE_BACK` 可缓存）。**

**单列高危差异 T1-H1（引用位置）**
| 项 | 内容 |
|---|---|
| 我们的写法 | `tb331fc_overlay/Platforms/Lenovo/tb331fcPkg/Library/MemoryMapLib/MemoryMapLib.c`（第 9–26 行）**整段缺失**；旧版 `uefi-tb128fu/…/MemoryMapLib.c:57` 曾正确写成 `MEM_RES / Reserv / UNCACHED_UNBUFFERED_XN` |
| 本机依据 | `vboot_work\fdt0.dts:515-519`（`no-map`，0x60000000+0x3900000）；`ConfigurationMapLib.c:27-28`（TZ apps 0x61800000+0x2100000 在内部）；`uefiplat.cfg:148-150` 同值 |
| 运行期表现 | `internal-esp/uefilog_now.txt:176`、`:211`、`:230`、`:294`、`:347`、`:373`、`:388` 全部是 `conv 0x60000000 + 0x3900000 (58368 KiB)` |

**谁会从这段里分配？**
- UEFI 期：`gBS->AllocatePages(AllocateAnyPages, …)` 的候选集里包含全部 `EfiConventionalMemory`。`DxeCore` 按地址从低到高找空闲块，所以**低地址 0x40000000 起的 89 MB、0x45D20000 起的 2.9 MB 会先被吃掉**，58 MB 的 removed 段通常排在后面 —— 这解释了为什么 exp16 里它一直没被动过。**但只要某个驱动做大块/对齐分配（USB 传输环、FAT 缓存、`MassStorage`、Windows 的 `bootmgfw` 载入缓冲区）而低地址碎片化，就会落进来。**
- Windows 期（更危险）：`ExitBootServices` 后 Windows 拿到整张 map，58 MB conv 会被当作普通空闲 RAM 使用；TZ 的 qseecom/TZ apps 也在同一块，**这是典型的"Windows 起来后随机 BSOD / 花屏 / UFS 超时"的来源**。
- 与本任务的关系：**它不是本次 ConnectAll 停住的原因**（4 次 dump 里该段完整）。但它是"我们卡在 BDS"这个表象之外、下一个必然踩的坑。

**后果更像崩溃还是更像极慢/卡住？**
- 若 XPU 拒绝非安全访问 → 写操作触发 **SError/同步异常** → 表现是**立即崩溃/重启**（UEFI 里 `Synchronous Exception at 0x…`，Windows 里 BSOD `WHEA_UNCORRECTABLE_ERROR`）。
- 若 XPU 放行（TZ 还没配置，或该页属性允许） → **静默写坏 TZ 的 secure app/TZ 状态** → 后续 SCM/qseecom 调用要么返回错误、要么**等 TZ 响应超时**（这类 TZ 调用是同步的、无超时保护）→ 表现就是**极慢/卡住**。
- 若被拿去做 DMA 目标 → 设备往 XPU 保护区写，AP 读回脏数据/等 completion 超时 → **设备超时后卡死**。
- 所以：**两种都可能，取决于 XPU 对该段的配置和用途；"变慢/卡住"这条路完全成立**，不能因为"没崩"就排除。

### 4.4 问题 4：topaz 补丁其余几条，按同一口径（地址+长度+类型+缓存属性）

| 段 | topaz 补丁（线索） | **本机 DT（决定性）** | 我们现在实际写的（构建版） | 运行时（exp16 日志） | 判定 |
|---|---|---|---|---|---|
| AOP/SecApps `0x45D00000 + 0x300000` | `MEM_RES / WRITE_COMBINEABLE / Reserv / UNCACHED_UNBUFFERED_XN` | `xbl_aop 0x45e00000+0x140000`（no-map）+ `sec_apps 0x45fff000+0x1000`（no-map）；中间 `0x45d00000..0x45e00000` 是 `Boot Info` 128 KB | 只有 `{"Boot Info", 0x45D00000, 0x00020000, SYS_MEM, SYS_MEM_CAP, **BsData**, WRITE_BACK_XN}`（第 10 行） | `conv 0x45D20000 + 0x2E0000`（含 AOP 0x45E00000+0x140000 与 SecApps） | **类型/缓存都不对**：应是 `MEM_RES/Reserv/UNCACHED_UNBUFFERED_XN` 覆盖 `0x45D00000+0x300000`；现在 128 KB 是 BsData、其余 2.9 MB 是 conv |
| CDSP Secure `0x46200000 + 0x1E00000` | 同上 | `cdsp_sec_regions@46200000 { no-map; reg = <0 0x46200000 0 0x1e00000>; }`（DT 605–609 行） | **无条目** | `conv 0x46200000 + 0x4900000`（多出来的 0x48000000..0x4AB00000 本来就是自由 DDR） | **完全缺失**，且这块是 TZ 管的 secure DSP 内存，风险高于 AOP |
| PIL Reserved `0x4AB00000` | `+ 0xB800000` → `0x56300000`（`MEM_RES/WRITE_COMBINEABLE/Reserv/UNCACHED_UNBUFFERED_XN`） | DT 的 PIL 节点：modem `0x4AB00000+0x6900000`（→0x51400000）、wlan `0x51900000+0x100000`、cdsp `0x51A00000+0x1E00000`、adsp `0x53800000+0x1E00000`、ipa/gpu/video `0x55600000..0x55D17000`；`uefipil.cfg` 另给 modem `+0x04B00000`、cdsp `0x51A00000+0x800000`、adsp `0x52200000+0x1C00000` | `{PIL Reserved, 0x4AB00000, **0x09400000**, MEM_RES, WRITE_COMBINEABLE, Reserv, UNCACHED_UNBUFFERED_XN}`（第 12 行 → 止于 `0x53F00000`） | `conv 0x53F00000 + 0x3200000`（ADSP 尾 + IPA/GPU/video + DBI） | **属性对、但长度短了**：至少要覆盖到 `0x55D17000`（≈ `0xB2 7000`，旧版用的正是 `0x0B270000`），tapas 的 `0xA400000`（→0x54F00000）也不够；topaz 的 `0xB800000` 是保守值，可采纳为 `0x0B800000`（→0x56300000） |
| Removed/TZ Apps `0x60000000 + 0x3900000` | `MEM_RES/WRITE_COMBINEABLE/Reserv/UNCACHED_UNBUFFERED_XN` | `removed_region@60000000 { no-map; 0x3900000 }`（DT 515–519 行） | **无条目** | `conv 0x60000000 + 0x3900000` | **完全缺失**，单列 T1-H1（§4.3） |

**口径总结**：topaz 给的 4 条里，**AOP/CDSP/Removed 三条我们完全没写，PIL 一条写了但短了 16 MB**；而 `SMEM/HYP/Display/DBI/Sched/FV/Stack` 这些我们是逐字对的。所以"照抄 stock `uefiplat.cfg`"这件事本身是**对一半**——高通自家 UEFI 的 map 不包含 TZ/XPU 的 carveout。

---

## 5. 建议动作（最小可执行改动，按优先级）

> 只给方案，不改源码（本任务约束）。所有改动都在 `tb331fc_overlay/` 里做，因为 overlay 才是构建输入。

### 5.0 先修流程（否则后面改了也进不去产物）

1. **把 overlay 里 `scripts/patch_hide_lun4.py`（以及 `Boot-Manager.patch`）纳入构建脚本**：在 `build_in_wsl.sh` 的 "Overlaying TB331FC stock XBL binaries" 之后、`stuart` 之前，加一步 `python3 <overlay>/scripts/patch_hide_lun4.py`（脚本里的 root 改成 `Path.cwd()` 或环境变量，别再写 `/home/pluto/uefi_work`）。
2. **构建后自检（防再犯）**：`grep -c HideUfsLun4 Silicon/Qualcomm/QcomPkg/Library/PlatformBootManagerLib/PlatformBootManager.c` 必须 ≥ 2；`md5sum` 打印 `Platforms/Lenovo/tb331fcPkg/Library/MemoryMapLib/MemoryMapLib.c` 并和 overlay 比对；把这两条塞进 `verify_boot_img.py` 的末尾。
3. **文档与产物同源**：skill 里"已验证"的条目后面挂一个"验证于哪次 build（img 时间戳/FD sha256）"，否则无法判断 exp 版本是否带修复。

### 5.1 P0：内存图补 5 条（改 `tb331fc_overlay/.../MemoryMapLib.c`，在 `HYP` 之后按地址顺序插入）

```c
  {"HYP",                   0x45700000, 0x00600000, AddMem, SYS_MEM, SYS_MEM_CAP, Reserv, WRITE_BACK_XN},
  {"Boot Info",             0x45D00000, 0x00020000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK_XN},
+ {"AOP/SecApps",           0x45D20000, 0x002E0000, AddMem, MEM_RES, WRITE_COMBINEABLE, Reserv, UNCACHED_UNBUFFERED_XN},  // 覆盖 xbl_aop 0x45E00000+0x140000 与 sec_apps 0x45FFF000
  {"SMEM",                  0x46000000, 0x00200000, AddMem, MEM_RES, WRITE_COMBINEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
+ {"CDSP Secure",           0x46200000, 0x01E00000, AddMem, MEM_RES, WRITE_COMBINEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"PIL Reserved",          0x4AB00000, 0x09400000, ... },   // ← 改 0x0B800000
+ {"Removed/TZ Apps",       0x60000000, 0x03900000, AddMem, MEM_RES, WRITE_COMBINEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
```
- `PIL Reserved` 长度：`0x09400000` → **`0x0B800000`**（止于 `0x56300000`，把 wlan/cdsp/adsp/ipa/gpu/video 全部盖住；`DXE Heap` 在 `0x63900000` 不受影响，它和 `0x56300000` 之间有 `DBI Dump`/`Sched Heap` 缓冲）。
- `LAST LOG 0x5D000000+0x400000`（tapas 有、我们没有）：**建议加回** `Reserv`，代价只是 4 MB，换回 bootloader 最后日志的排障能力。
- 缓存属性统一用 `UNCACHED_UNBUFFERED_XN`（与 tapas/topaz/我们旧版一致）；`Boot Info` 建议同时把 `BsData` 改成 `Reserv`（它属于 AOP 侧数据，不该进 boot services 池）。
- 预期效果：`RamManagerDxe` 的补洞范围随之缩小，日志里 `conv 0x45D20000/0x46200000/0x60000000` 三条应变成 `Reserv`（可直接用现有 `Tb331fcLogDumpDxe` 的 MEMMAP dump 验证，不必进 Windows）。

### 5.2 P0：让 LU4 不再挡路（三选一，按侵入度从小到大）

1. **补丁（skill 原方案）**：构建时应用 `HideUfsLun4()`（`DeviceBootManagerBeforeConsole` 里卸载 LU4 的 `BlockIo`）。缺点：只在 BDS 的 platform hook 生效，**`BootManagerMenuApp` 自己的 `ConnectAll` 仍可能重新挂上**（exp16 日志的 BMCONN 就是菜单 app 打的）；建议同时在 `BdsDxe` 之前用 Depex/事件卸载更稳。
2. **不装 `EnhancedFatDxe` 对 LU4 的绑定**：在 `Silicon/Qualcomm/QcomPkg/Library/PlatformBootManagerLib` 里对 LU4 的 `BlockIo2`/`SimpleFileSystem` 走 `DriverBinding` 屏蔽。
3. **最省事**：`UFSDxe` 只暴露 LU0–LU3（改 `UFSDxe` 的 LUN 掩码/PCD），从根上不让 LU4 出现。需要确认 UFSDxe 是否有现成 PCD（本任务未展开，属 t2/t3 范围）。

**验收**：串口日志里 `BMCONN: [58/239] VenHw(D33F1985…)` 之后必须出现 `returned`，且不再出现 `Installed Fat filesystem on <LU4 handle>`；`handles` 总数应从 239 降到 ~230。

### 5.3 P1：ACPI 归属

- 要么在 `Silicium-ACPI` 里新增 `Platforms/Lenovo/tb331fc/AcpiTables.inf`（长期正解），要么至少在 `tb331fc.dsc`/`tb331fc.fdf` 里把 `tapas/AcpiTables.inf` 换成明确注释"临时借用 tapas 表"并把 `AcpiPlatform.efi` 的启动失败（日志 185–186 行）当成 blocker 排查。
- 短期判据：从 exp16 的 FV 里看 `ACPI` 段是否存在（`RuleOverride = ACPITABLE` 产物），以及 `AcpiPlatformDxe` 的返回码 1 是"找不到表 GUID"还是"表校验失败"。

### 5.4 P2：把"内存图来源"写死成可复核的脚本

- stock `uefiplat.cfg` 是"高通自家 UEFI 的图"，**不含 TZ/XPU carveout**。建议把"DT `reserved-memory` ∪ `uefiplat.cfg` 取并集"做成脚本（输入 `fdt0.dts` + `uefiplat.cfg`，输出 `gMemoryDescriptor[]` 片段），这样下次换 DT 能自动重算，而不是手工抄一半。

---

## 6. 附录：证据路径与复现命令

| 证据 | 路径 / 行号 |
|---|---|
| tapas 上游内存图 | `Mu-Silicium/Platforms/Xiaomi/tapasPkg/Library/MemoryMapLib/MemoryMapLib.c:9-23,62` |
| 我们的内存图（构建版） | `tb331fc_overlay/Platforms/Lenovo/tb331fcPkg/Library/MemoryMapLib/MemoryMapLib.c:9-26,65` |
| 我们的内存图（树内过期副本） | `Mu-Silicium/Platforms/Lenovo/tb331fcPkg/Library/MemoryMapLib/MemoryMapLib.c:9-25,64` |
| 我们的内存图（旧版，含 Removed Region） | `E:\rom\work\woa\tb331fc\uefi-tb128fu\Platforms\Lenovo\tb331fcPkg\Library\MemoryMapLib\MemoryMapLib.c:1-32,40-58` |
| stock XBL 图 | `E:\rom\work\woa\v8-src\TB331FC_UEFI\uefiplat.cfg:11,14-15,20,66,148-150` |
| PIL 载入区间 | `Binaries/tb331fc/RawFiles/uefipil.cfg` 的 `[CORE_MPSS]/[CORE_ADSP]/[CORE_CDSP]/[SPSS]`（`0x4AB00000+0x04B00000`、`0x52200000+0x01C00000`、`0x51A00000+0x00800000`、`0x58800000+0x100000`；`[AUTO]` 只有 `ABL`） |
| 本机 DT carveout | `E:\rom\work\vboot_work\fdt0.dts:491-519`（hyp/xbl_aop/sec_apps/smem/removed）、`:521-567`（modem…video）、`:605-609`（cdsp_sec） |
| TZ apps 区间 | `ConfigurationMapLib.c:26-28`（`SecurityFlag 0xC4`、`TzAppsRegnAddr 0x61800000`、`Size 0x2100000`） |
| RamManager 补洞机制 | `Silicon/Silicium/SiliciumPkg/Drivers/RamManagerDxe/RamManager.c:97-100,155-217` |
| exp16 运行日志 | `E:\rom\work\woa\internal-esp\uefilog_now.txt:5,20,168-179,185-186,202-236,336-363,364-392` |
| UFS LUN GUID | `Silicon/Qualcomm/QcomPkg/QcomPkg.dec:33-40` |
| skill 结论 | `lenovo-tb331fc-uefi-skill/references/01-hardware-memory-map.md:13,21-25,34` |
| 构建树实测 | WSL `ub`：`/root/woa/uefi-tb128fu`（`Mu-tb331fc.img` 3162112 B 12-02 22:26；`PlatformBootManager.c` 1986 B，`grep HideUfsLun4\|D33F1985` = 0；`MemoryMapLib.c` 6279 B md5 `745c3a66…`） |
| 补丁脚本 | `tb331fc_overlay/scripts/{Boot-Manager.patch,patch_hide_lun4.py,pack_v4_uncompressed.py,verify_boot_img.py}`、根目录 `patch_{bm_dbg,menu_dbg,power_confirm,hide_lun4}.py` |

复现命令（只读）：

```powershell
# 1) tapas vs tb331fc 全量 diff（注意用 overlay，不是树内副本）
git -C E:\rom\work\woa\v8-src\TB331FC_UEFI\Mu-Silicium diff --no-index --no-color `
  Platforms\Xiaomi\tapasPkg E:\rom\work\woa\v8-src\TB331FC_UEFI\tb331fc_overlay\Platforms\Lenovo\tb331fcPkg

# 2) 归一化后确认驱动清单一致
(Get-Content ...\Include\DXE.inc) -replace 'Binaries/tb331fc','Binaries/tapas' | ...

# 3) 构建树是否带修复
wsl -d ub -e bash -lc "grep -c 'HideUfsLun4\|D33F1985' /root/woa/uefi-tb128fu/Silicon/Qualcomm/QcomPkg/Library/PlatformBootManagerLib/PlatformBootManager.c"

# 4) 运行期是否还把保留区当 conv
Select-String -Path E:\rom\work\woa\internal-esp\uefilog_now.txt -Pattern "conv 0x60000000|conv 0x46200000|conv 0x45D20000"
```

---

### 附：与 t5 汇总口径的对接（队长要求）

- **连接直接原因**：不是 ConnectAll 机制问题，而是 **exp15/16/17 没带 `HideUfsLun4()`** → 卡 UFS LU4 的 FatDxe 挂卷（日志 362–363 + WSL 实测 grep=0）。
- **平台对比结论的约束**：我们的 `tb331fcPkg` / 构建流程与 skill 已脱节；"构建产物与文档不一致"要作为**长期风险项**（构建脚本缺 apply-quirks + 三个补丁脚本写死旧路径 `/home/pluto/uefi_work`）。
- **并列真实缺陷**：内存图 5 处保留区（removed/TZ apps、CDSP secure、AOP/SecApps、PIL 尾、LAST LOG）未描述 → 运行期 conv；本次未触发，但会在 Windows 引导/大块分配阶段变成崩溃或 TZ 超时卡死。
- **同树事实**：`/root/woa/uefi-tb128fu` 同时有 `Mu-tapas.img`（1312768 B，11-21）与 `Mu-tb331fc.img`（3162112 B，12-02）→ 我们与 topaz 同一棵树、只差 `-d`，上游文件差异可忽略，差异集中在 platform 目录 + overlay + 手工补丁。

---

## 7. 补丁就绪版（给 t5 直接用）

§5.1 那 5 条已整理成**可直接粘进 `MemoryMapLib.c` 的最终形态**，并做过全量冲突自检：

- 文件：**[t1b_memmap_patch_ready.md](E:\rom\work\woa\research\t1b_memmap_patch_ready.md)**
- 结论：新增 4 条 + 改长 1 条（`PIL Reserved` → `0x0B800000`）；22 条 DDR 描述符两两比较 **0 处重叠**；
  `LAST LOG` 与 `Display Reserved` **恰好相邻**（`0x5D000000` 处相交为空）；`PIL` 尾与 `DBI Dump` 之间留 **4,096 KiB 空洞**（真空闲 DDR，可接受，且会与 `DBI Dump` 的 10 MB 合并成 14,336 KiB conv）；
  conv 总量 **−132,992 KiB（−129.875 MiB）**；`0x80000000` 的 5 GiB 大连块与 `0x63900000` 的 DXE 堆**均不变**。
- 验证判据（两条命令即可）：`UEFILOG.TXT` 里 `0x45D20000` / `0x60000000` / `conv 0x60000000` **必须消失**，`conv 0x80000000 + 5242880 KiB` **必须还在**。

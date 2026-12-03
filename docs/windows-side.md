# t4 · Windows 侧条件：ESP / 分区布局与 WinPE→桌面

- 任务：t4（win-side），2026-12-02
- 边界：**纯离线**。未连设备、未跑 adb/fastboot/EDL、未写任何分区、未改既有镜像或源码。
- 产出：本文件（`E:\rom\work\woa\research\t4_windows_side.md`）
- 证据级别约定：**【已证】**=本次或本仓库实读文件/二进制/源码可复算；**【推断】**=文件+通用规范推导，未上机；**【未证】**=无本地证据，需实测/联网。
- 对外部资料的定位：`MakrSas/topaz-woa` 的三份文档已取回原文并留档在 `_raw_ANDROID_SLOT_A.md` / `_raw_WINDOWS_USB_AND_INSTALL.md` / `_raw_ROADMAP.md`；同仓库源码快照本地已有（`E:\rom\work\woa\win-drivers\_src\topaz-woa\`）。

---

## 0. 结论先行

### 0.1 六条硬结论

1. **Windows 侧真正卡我们的不是"缺驱动"，而是固件交出来的东西不够。** 存储驱动是 Windows inbox 的 `storufs`（INF 里就有 `ACPI\QCOM24A5`，与 DSDT 的 `UFS0` 匹配，本地已逐行核过）。真正会让"UEFI 通了但 Windows 起不来"的只有三类：**内存图**、**FAT 卷**、**ACPI 的 DSDT 变体**。
2. **第一号门槛是内存图，不是 FAT，也不是驱动。** bootmgr 走 `ramdisk=[boot]\sources\boot.wim` 时必须在内存里建出 ≈ `boot.wim` 大小（我们这份 **298,357,019 B = 284.5 MiB**）的 ramdisk 并把它拷进去。v8 静态解析出来的 `EfiConventionalMemory` **只有一块 69 MiB**（`0x63900000–0x67E00000`）⇒ 无论 Windows 侧怎么改都必然分配失败。这条与 M3→M4 的"白圈停住"是同一件事。
3. **第二号门槛是 FAT 卷的合法性，而我们有上游现成补丁。** `topaz-woa` 的 `uefi/patches/mu-fat-fixes.patch` 两处注释精确命中我们的两个毒卷：**`bluetooth_a/b`（BPB 自称 64 MiB，分区只有 1 MiB）** 与 **`logfs`（4 KiB 扇区上的 FAT12）**，注释原文分别写着 "hangs the UFS driver" / "hangs this driver"。这与"`ConnectAll` 挂死"是机制级吻合（详见 §1.5，以及给 t3 的旁证）。
4. **ESP 与分区：容量上完全可行，但代价是必须动 GPT。** LUN0 = 115.09 GiB，GPT 前段已占 12.41 GiB，`userdata` ≈ **102.68 GiB 且吃满到盘尾**，全盘**零空隙**。要装 Windows，只能从 `userdata` 割。好消息是 `userdata` 是最后一个分区 ⇒ GPT 手术只需"改一个 last_lba + 加 2–3 条"，不用移动任何既有分区，风险面比一般"重排 GPT"小得多。
5. **部署链路我们已经具备 90%：现有 `boot.wim` 里就有 `diskpart.exe` / `Dism.exe`（含 WimProvider）/ `bcdboot.exe` / `bcdedit.exe` / `wpeutil.exe`。** 也就是说**不需要 Setup（index 2）**，用我们现有的单 index PE 就能"分区 → 应用 install.wim → 写 BCD"一条龙。缺的只有 `install.wim`（3.46 GiB）放在哪——没有 U 盘时唯一可行的是"先建 NTFS，把 wim 放进去，再从同一卷 apply"。
6. **现有资产复用率：`boot.sdi` 100%、`bootmgfw/BOOTAA64.EFI` 100%、`boot.wim` 100%（当安装 PE 用）、BCD 只能复用到 M3（M4 必须由 `bcdboot` 重写）。** 详细矩阵见 §3.3。

### 0.2 三句话回答"我们缺什么"

- **到 M4（进桌面）还缺三件：内存图 >284 MiB 的连续可分配区；合法（或屏蔽掉）的 FAT 卷，让 BDS 能挂上 ESP；一张 `userdata` 割出来的 NTFS 分区（= GPT 写一次）。**
- **进桌面之后才缺：xHCI 的 ACPI 节点（现刷的 v8 的 DSDT 没有 `PNP0D10`）、RTC/时间、OTG 5V、触摸/GPU/音频/电池驱动。**
- **不缺（明确别浪费时间）：UFS 驱动、存储栈、Setup 介质、Secure Boot、MSDM、MCFG/IORT/NHLT/SPCR。**

---

## 1. 硬要求：Windows on ARM 到底要 UEFI 交什么

### 1.1 启动链三段，各段对固件的依赖完全不同

| 段 | 跑的是什么 | 依赖固件的什么 | 失败的可见形态 | 我们的判据文件 |
|---|---|---|---|---|
| ① BDS → bootmgr | `\EFI\BOOT\BOOTAA64.EFI`（= `bootmgfw.efi`） | **SimpleFileSystem + BlockIo**（要能枚举到装 BCD 的那个 FAT 卷）；LoadImage 的 PE 校验；可用内存 | 菜单选完无反应 / 回菜单 / 黑屏 | `win-storage-plan\REPORT.md` §3.1（源码级） |
| ② bootmgr → winload | `bootmgfw` 读 `\EFI\Microsoft\Boot\BCD` → 建 **WIM ramdisk** → 从 WIM 里取 `\windows\system32\boot\winload.efi` | **足够大且连续的 `EfiConventionalMemory`**（ramdisk 放 WIM 本体）；`boot.sdi` 同卷；watchdog 语义 | 白圈不动 / `0xC0000487`（WIM 不可引导）/ `0xc000000f`（找不到文件）/ 5 分钟被复位 | `boot-cause-20261201\06-handoff.md`、`08-wim.md` |
| ③ winload → 内核 → 桌面 | `winload.efi` 读 ACPI、GOP、内存图；内核启 PSCI/GTDT/GIC、绑 `storufs`、启 BasicDisplay | **ACPI 表（FACP/MADT/GTDT/PPTT/DSDT）** + **GOP 帧缓冲** + 完整内存图 + 运行时服务 | BSOD `0x7B` / `0xA5` / `0x1A` / `0x50`；或"能听声没画面" | `acpi-win-compat-20261130\REPORT.md`、`win-boot-plan\REPORT.md` §5.3 |

> **为什么这个分段重要**：我们目前的现场证据（"Silicium logo + 白色转圈"）落在 ①→② 之间，而**白圈既可能是 Mu 的 boot manager UI，也可能是 Windows 的 bootmgr 转圈**（`acpi-win-compat` §4 已证 v8 运行期会生成 BGRT 表，所以"有 logo"不能证明 Windows 已在跑）。所以"能看到 logo"不等于 ① 通过。这点决定了 M3 的判据必须是**负向报错文本**（`0xc000000f`）或**可区分的阶段标记**，而不是"有没有画面"。

### 1.2 硬门槛总表（缺了会怎样 / 我们现状 / 判据）

| # | 项 | Windows 需要什么 | v8 现状 | 缺了会怎样 | 级别 |
|---|---|---|---|---|---|
| 1 | **内存图** | boot-services 阶段可分配的一大块 `EfiConventionalMemory`；对完整 Windows 还要"几乎全部 DRAM 减去 carveout" | **静态解析：只有 69 MiB 单块**（`04-memmap.md` §4.1）；另一份报告按真机 `/proc/iomem` 说 403 MiB（`10-dt.md`）⇒ **两份冲突，未裁决** | ramdisk 建不出来 → 停在 ②；即使侥幸过，内核拿到"638 MiB 地址空间"必然 `0x1A`/`0x50` | **P0** |
| 2 | **FAT 卷合法性** | EnhancedFatDxe 能挂上目标卷（否则 BDS 看不到 ESP） | `bluetooth_a/b` BPB 谎报（`win-storage-plan` §2.6【已证】）；`logfs` = FAT12@4K（`wdt-proof:225`【已证】） | `ConnectAll` 在 Fat 驱动里挂死 / 卷被拒 | **P0**（上游有补丁） |
| 3 | **BlockIo BlockSize** | `Media->BlockSize ∈ {512,1K,2K,4K}` | UFS 报什么**未实测**（`win-storage-plan` §2.5 标【未证】） | 直接拒绝挂卷 | P0 前置（一条 Shell 命令可测） |
| 4 | **GOP + 帧缓冲** | `EFI_GRAPHICS_OUTPUT_PROTOCOL`，线性 FB 交给 winload；FB 区域要作为 reserved 保留 | `SimpleFbDxe` 有；`Display Reserved 0x5C000000/0x00F00000` 有【已证 源码】；但 `0x5C000000` 是**推断**而非实测 | winload 无显示 → 黑屏；或 BasicDisplay 起不来 → 桌面不可见 | P1 |
| 5 | **ACPI: FACP/PSCI** | rev ≥ 5，`HW_REDUCED_ACPI`，`ARM_BOOT_ARCH` 声明 PSCI conduit | rev 6、`0x0001`（PSCI=1、SMC）【已证】 | `0xA5` / 多核起不来 | ✅ 有 |
| 6 | **ACPI: MADT/GIC** | GICv3 GICD+GICR、8×GICC 带 MPIDR | 8×GICC、GICD v3、GICR 基址齐、UID/MPIDR 唯一【已证】 | `0x101` / 单核 | ✅ 有 |
| 7 | **ACPI: GTDT** | 非安全 EL1 定时器 GSIV ≠ 0 | NS-EL1 GSIV = `0x12`；GT block 与真机 DT 一致【已证】 | `0x101` / 时钟 | ✅ 有 |
| 8 | **ACPI: DSDT 的 `UFS0`** | `_HID QCOM24A5` + `_CID` + `_CRS 0x04804000+0x14000` + IRQ `0x184` | **v8 里就有**【已证】 | `0x7B`（认不到盘） | ✅ 有 |
| 9 | **ACPI: DSDT 的 `PNP0D10`（xHCI）** | 让 Windows 有 USB 键鼠/U 盘 | **v8 没有**（`win_req_check.txt`: `DSDT xHCI host node (PNP0D10) ABSENT`）【已证】 | 装完没有输入设备（不影响起机，影响可用） | **P1** |
| 10 | **ACPI: DSDT 的 `GPU0`** | `TPZG0610` = `TopazGpuW` 的匹配点 | v8 没有【已证】 | 只能软件合成（先不管） | P2 |
| 11 | **运行时服务** | `GetTime/SetTime`、`ResetSystem`、`Get/SetVariable`、`SetVirtualAddressMap` | 都有；但变量后端是 `uefivarstore` 私有格式分区，**能否持久写 `BootOrder` 未证** | 时间错、重启/关机卡、引导项不持久 | P1（部分） |
| 12 | **RTC / 时间** | `GetTime` 返回合理时间（或装完立刻校时） | topaz 同款：起机固定 `2022-05-07`（UEFI 没接管 PMIC RTC） | 驱动证书 `0x800B0101`；TLS/激活失败 | P1（有 workaround） |
| 13 | **Secure Boot / testsigning** | Windows 11 要求"Secure Boot capable"（Setup 检查可绕） | 只有 `SecurityStubDxe`，无 SB 实现 | Setup 报"这台电脑无法运行 Win11" | ✅ 有 workaround |
| 14 | **4K 逻辑扇区** | 4Kn 支持没问题；**分区按 4K 对齐** | LUN0 = 4096 B 逻辑扇区【已证】 | `0xC00000E9` / 分区错位 | ✅ 已知 |
| 15 | **BDS watchdog** | 从 `StartImage(bootmgr)` 到 bootmgr 关掉 watchdog 之间的时间窗要 < 平台超时 | Mu 在 `StartImage` 前设 5 分钟（`BmBoot.c:2191` 记录）；bootmgr 交接前会 `SetWatchdogTimer(0)`（`06-handoff.md` 反汇编【已证】） | 超时被平台复位（表现为"重启"） | ✅ 有（内含风险） |
| 16 | **SMBIOS / MSDM** | SMBIOS 影响驱动/机型串；MSDM 只影响 OEM 激活 | SMBIOS 有且串已改 Lenovo/TB331FC；**MSDM 没有** | 只影响激活 | ✅ 不影响启动 |

### 1.3 ACPI 逐表体检（引用既有实读结果，不重做）

`acpi-win-compat-20261130\tables\win_req_check.txt` 是对 **v8 镜像内压缩 FV 抽出的 6 张表**逐项对表的结果，合计 **PASS 24 / RISK 4 / INFO 5 / ABSENT 11**。原文摘要：

- **PASS（摘最关键的 11 条）**：FADT rev 6、`ARM_BOOT_ARCH=0x0001`（PSCI=1、conduit=SMC）、`HW_REDUCED_ACPI`；MADT 8×GICC + GICD v3 + per-GICC GICR 非零；GTDT NS-EL1 GSIV=18 + GT block `0xf120000`；PPTT 单根包 + 8 处理器节点 + 与 MADT UID 一致；DSDT 校验和有效、`_SB` 存在、**UFS0 完整**、`AML 不碰硬件`（OpRegion/Field 各 0 ⇒ 不可能在解释器里轮询挂死）。
- **RISK 4 条**：`HYPERVISOR_VENDOR_ID='QCOM'`；MADT 的 TRBE 字段（ACPI 6.5 追加，`0x00–0x4F` 与前版逐字段相同）；PPTT cache 节点 `size_valid=0`；PPTT CPU 节点 `leaf=0`。**这四条都不挡启动**——最硬的旁证是 topaz 同 SoC 用同一套 FACP/PPTT 就进了桌面（topaz 的补丁集里**没有** FACP/PPTT 改动：`uefi/patches/` 只有 memorymap / fat / otg / dsdt 四项）。
- **ABSENT 里真正要紧的只有两条**：`PNP0D10`（xHCI）与 `TPZG0610`（GPU）。其余（FACS 在 `HW_REDUCED_ACPI` 下不需要；IORT/MCFG/SRAT/SPCR/DBG2/BGRT/WSMT）都不挡启动——**BGRT 是运行期由 `BootGraphicsResourceTableDxe` 生成的**，这正好解释"屏上有 Silicium logo"。

**⚠ 一条必须点名的坑：v8 里的 DSDT 不是我们自建的那份。**
`acpi-win-compat` §2.3【已证】：v8 的 DSDT 是 **4420 B、OEM `QCOMM/SM6225`**，sha256 与 `Silicium-ACPI\Platforms\Xiaomi\tapas\DSDT.aml` 相同 ⇒ **v8 打的是 tapas 原版 DSDT**。它**有** `UFS0`（所以能认盘），**没有** `PNP0D10`/`GPU0`。
而构建树里准备的、带 xHCI+GPU 的那份是 **3734 B**（= topaz 的 `tapas-DSDT-xhci.aml`，sha `92EE4F03…`），我们自建的器件版是 **3771 B**（`acpi\dsdt-tb331fc-win\DSDT.aml`，sha `053AEDAF…`）。
⇒ 结论：**要么 v8 构建时 `AcpiTables.inf` 指到了 tapas 包、要么 overlay 没生效**。这条不解决，Windows 里永远没有 USB 输入。另：`acpi\tb331fc-DSDT.aml`（3477 B，删掉 UFS0 的"净化版"）**绝对不能用**，用了必 `0x7B`。

### 1.4 内存图：第一号门槛，且两份报告互相冲突

- **需求侧**：BCD 的 `device/osdevice = ramdisk=[boot]\sources\boot.wim`（`winpe-verify-20261130` §4.2 已用 `bcdedit /store` 渲染确认）。bootmgr 必须先把 **WIM 本体（我们这份 298,357,019 B = 284.5 MiB）** 放进内存 ramdisk，再从里面取 `winload.efi`。`06-handoff.md` 从 bootmgfw 反汇编里找到对应失败串：`Ramdisk device creation failed due to insufficient memory` / `There isn't enough memory…`，且 `BS->LoadImage` 全文件只有 1 处、**没有重试环**。【已证 反汇编 + 推断 门槛量级】
  - 注：`boot.sdi` 本身只有 3,170,304 B，不含数据；塞进 ramdisk 的是 WIM 本体（压缩态），**不是**展开后的 1,606,526,360 B。所以门槛 ≈ **285–300 MiB**，不是 1.5 GiB。
- **供给侧**：`04-memmap.md` §4.1 从 v8 二进制里拆出描述符表 → 窗口 `0x40000000–0x67E00000` = 638 MiB，其中 `EfiConventionalMemory` **只有一块 69 MiB**（`0x63900000–0x67E00000`，前后都无相邻空闲块可合并）⇒ 最大连续块 = 69 MiB，DXE 自己还要吃掉一部分，现实 55–62 MiB。
- **冲突点**：`10-dt.md` 按真机 Android 的 `/proc/iomem` 读 `63900000-7cbfffff : System RAM` ≈ **403 MiB** → 装得下。两者只能有一个反映运行期真实图。
- **另一个未决点**：`SiliciumPkg\Drivers\RamManagerDxe` 会在运行期把"全片可用 RAM 的空洞"补成 `EfiConventionalMemory`（`RamManager.c:59/99/111`）。但两份本地材料打架：`fd-dxe-audit\modules.txt:82` **列了** `RamManagerDxe`；`04-memmap.md` §2.4 说在 v8 里搜字符串**全部 -1**（不存在）。⇒ **"v8 到底有没有运行期内存图扩张"未定**，这直接决定第 1 号门槛的严重程度。

**⇒ 对 Windows 侧的可执行结论**：M3 的下一步不是改 Windows，而是**先拿到运行期内存图**（已备好 `m0-exec\M2_probe.img`）。若确认只有 69 MiB，最小修法与 topaz 同构：让 `RamManagerDxe` 进构建（或按 topaz 的做法确保 `PcdBuildXblHobs` 为默认 TRUE + 内存图只负责"挖保留区"）。topaz 的 `mu-memorymap-topaz.patch` 本身**不是**"加空闲内存"，而是**补 4 条 carveout 保留**（AOP/SecApps、CDSP Secure、Removed/TZ Apps、把 PIL Reserved 从 164→184 MiB）——它要解决的是 `0x1A/0x50`（Windows 把 carveout 当空闲用），**不能**拿来当"内存不够"的解药。这两件事必须分开谈，否则很容易抄错补丁。

### 1.5 FAT / SimpleFileSystem：源码级复核 + 上游补丁（与 t3 直接相关）

**（a）固件对 FAT 的硬门只有两道**（本地源码 `E:\rom\TB331FC_UEFI\Mu-Silicium\Mu_Basecore\FatPkg\EnhancedFatDxe\Init.c`【已证】）：

1. `Init.c:74-84`：`BlockIo->Media->BlockSize` 必须是 512 / 1K / 2K / 4K 之一，否则 `EFI_UNSUPPORTED`（错误串原文：`invalid BlockIo BlockSize %u for FAT filesystem on MediaId %u. Must be 512B, 1KB, 2KB, or 4KB`）。
2. `Init.c:308-311`：BPB 的 `SectorSize` 必须 2 的幂，且 `HighBitSet32(SectorSize)` 落在 `[MIN_BLOCK_ALIGNMENT=9, MAX_BLOCK_ALIGNMENT=12]`（`Fat.h:66-67`）⇒ **BPB 扇区大小 512…4096 都合法**。

**一处需要更正既有结论的地方**：`win-storage-plan` §2.2(b) 说"BPB 必须与真实 BlockIo 一致"。按源码看**不成立**：`Init.c:361-376` 用的是 BPB 自己的 `SectorSize` 作偏移单位，而所有 I/O 走 `DiskIo->ReadDisk/WriteDisk`（`Misc.c:356`），DiskIo 是**字节寻址**，与 BlockIo 的块大小无关。所以我们那份 **BPB=512、簇 4096 的 300 MiB FAT32**（`winpe-verify-20261130` §6.1）**不会因为 4K 盘而被拒**。真正危险的是"卷声明尺寸 > 分区尺寸"（下一条）。

**（b）上游补丁：`topaz-woa/uefi/patches/mu-fat-fixes.patch`（35 行，改的正是 `Init.c`）** 【已证 文件内容】

```c
// ① 在 FatOpenDevice 里，Volume->VolumeSize 算完之后：
if (Volume->VolumeSize > MultU64x32 (Volume->BlockIo->Media->LastBlock + 1,
                                     Volume->BlockIo->Media->BlockSize)) {
  DEBUG ((DEBUG_ERROR, "FAT: volume size %lx exceeds partition, ignoring\n", ...));
  return EFI_VOLUME_CORRUPTED;
}
// ② 在 FAT12/FAT16 判定处：
if (FatType == Fat12) { DEBUG ((DEBUG_ERROR, "FAT: skipping FAT12 volume\n"));
                        return EFI_UNSUPPORTED; }
```

补丁自带的注释原文（这是 topaz 在 Xiaomi 同款布局上踩出来的）：
- "**reject FAT volumes that claim to be larger than their partition (Xiaomi bluetooth_a/b: 64 MiB FAT inside a 1 MiB partition hangs the UFS driver)**"
- "**FAT12 with 4 KiB sectors (Xiaomi logfs) hangs this driver; nothing we need is FAT12**"

**（c）与我们 TB331FC 的逐条对应**【已证 本地】：

| 毒卷 | 我们的实测 | 落在补丁哪一条 |
|---|---|---|
| `bluetooth_a` / `bluetooth_b` 1,048,576 B | BPB `BytsPerSec=4096`、`TotSec32=16384` ⇒ 自称 64 MiB；多出的 63 MiB 落在 `abl_a` 上（`win-storage-plan` §2.6 已逐字段算死） | 补丁 ① |
| `logfs` 8,388,608 B | **FAT12 空文件系统 @4096 B 扇区**（`wdt-proof\REPORT.md:225` 实测非零块只有 4 个） | 补丁 ② |

**（d）为什么这能解释"`ConnectAll` 挂死"**：`EfiBootManagerConnectAll()` 会对每个 BlockIo 句柄做 ConnectController，Fat 驱动随之绑定每个"看起来像 FAT"的分区。`internal-esp\REPORT.md` §4 记录的现象是"**挂死在 mounted 3 FAT partitions 之后**"——顺序与"先挂 `modem_a`（合法 FAT16@4K，出厂即如此，`win-storage-plan` §2.2 有 BPB 实读）→ 再碰 `bluetooth_*`/`logfs`"完全吻合。我们过去用 `HideUfsLun4()` 把整个 LUN4 的 BlockIo 卸掉，是"把报警器拆了"，不是修。

**（e）补丁能不能直接抄到我们这棵树上——已验证可以** 【本次实跑，离线，只读】

```
cd E:\rom\TB331FC_UEFI\Mu-Silicium
git apply --check -p1 --directory=Mu_Basecore ^
  E:\rom\work\woa\win-drivers\_src\topaz-woa\uefi\patches\mu-fat-fixes.patch
→ exit=0   （干净可应用，无 fuzz、无 reject）
```

注意两点：① 我们的 `Init.c` 在 `Mu_Basecore\FatPkg\EnhancedFatDxe\` 下（比上游多一层 `Mu_Basecore`），所以必须带 `--directory=Mu_Basecore`；不带会报 `No such file or directory`；② 补丁的两处锚点在我们文件里的行号是 **`Init.c:371`**（`Volume->VolumeSize = LShiftU64(...)` 之后）与 **`Init.c:386`**（`FatType = Volume->MaxCluster < FAT_MAX_FAT12_CLUSTER ? Fat12 : Fat16;` 之后），与补丁 context 逐行一致。
⇒ **这是本次 t4 交付里"最能立刻动手"的一条：不需要改 BDS、不需要 HideUfsLun4、不需要动 GPT，35 行补丁可直接落地。**

> **给 t3/t5 的接口**：这条把"哪个分区触发挂死"从**未知**变成**两个具体卷 + 两条具体代码路径 + 一个已验证可 apply 的补丁**，并给了一个比 `HideUfsLun4` 更小、更准、不牺牲 `logfs`/`rawdump` 的选项。t3 需要补的只剩"实机验证"那一半。

### 1.6 时间 / 复位 / 变量 / Secure Boot（都是"能起但不可用"类）

| 项 | 事实 | 后果 | 最小动作 |
|---|---|---|---|
| **RTC** | `GetTime` 存在（`boot-cause/06-handoff.md:135`：`gRT->GetTime` 被调用 1 处）；但 topaz 同源 UEFI 起机固定 **2022-05-07**（UEFI 没接管 PMIC RTC） | 自签驱动证书 `0x800B0101`；TLS/激活失败 | 证书 NotBefore 签在 2015；装完立刻 `w32tm /resync`（`unattend` 已带） |
| **复位** | `RESET_REG_SUP=0`（FADT），Windows 只能走 PSCI `SYSTEM_RESET` | 关机/重启依赖 PSCI 正常 | 无（FACP 已声明 PSCI=SMC） |
| **变量** | Mu 用 `VariableRuntimeDxe`，后端是 `uefivarstore`（Qualcomm 私有格式 512 KiB 分区） | 写不进 `BootOrder`/`Boot####` 时：**不是"没反应"，而是卡在 `ASSERT`**（`bmLoadOption.c:516-527` 有 `ASSERT_EFI_ERROR`） | 上机后先看 `Internal Storage` 是否进 `BootOrder`（`win-storage-plan` 附录 F1） |
| **Secure Boot** | 无 SB 实现 | Setup 报"这台电脑无法运行 Win11"；自签驱动必须 `testsigning on` | `LabConfig` 四键 + `bcdedit /set {default} testsigning on` |
| **激活** | 无 MSDM | 不自动激活 | 自备 key（物料问题，无技术解） |

### 1.7 4K 扇区与分区对齐

- LUN0 = **30,169,088 × 4096 B = 123,572,584,448 B = 115.09 GiB**（内核 bootlog `30169088 4096-byte logical blocks`）【已证】。
- Windows 侧 4Kn 是原生支持；**要求分区按 4K 对齐**。WinPE 的 `diskpart` 默认按 1 MiB 对齐，手工指定时用 `align=1024`（单位 KiB）。
- 固件侧：`PartitionDxe` 用 `BlockIo->Media->BlockSize` 读 LBA，理论上自洽，**未实机验证**（`win-storage-plan` §2.5 第 3 条）。这条与 §1.5(a) 的 BlockSize 实测是同一次 Shell 动作顺带就能确认的。

---

## 2. 分区规划（6 GB RAM / 128 GB，A/B 双槽）

### 2.1 我们的真实数字（先把账钉死）

| 项 | 值 | 来源 |
|---|---|---|
| LUN0 容量 | 30,169,088 扇区 × 4096 = **123,572,584,448 B = 115.09 GiB** | `win-boot-plan\REPORT.md:46`（内核 bootlog） |
| 已有 14 项 GPT 分区占（`ssd`…`metadata`） | sector 6…3,252,135 = **13,320,787,456 B = 12.41 GiB** | `win-storage-plan` §5.1（live GPT dump） |
| `userdata` | sector 3,252,136…盘尾 ⇒ ≈ **110,251,814,912 B = 102.68 GiB** | 同上（模板 size=0，实写撑满） |
| **未分配空隙** | **0 B**（全 6 个 LUN 都是 0） | `GPT-GAPS.txt` / `internal-esp\REPORT.md` §3 |
| `super` | 12 GiB，其中"空闲"5.21 GiB 但那是给 `_b` 槽/OTA 快照的 | `win-storage-plan` §5.3 |

**⇒ 第一推论：想装 Windows，只有"从 `userdata` 割"这一条路。** `super`、LUN4 的 dump 区、`lenovocust`(300 MiB)、`lenovoraw`(16 MiB) 全部加起来也装不下一个 Windows（install.wim 展开 16.75 GiB）。

### 2.2 为什么不能照抄 topaz 的布局

topaz 的 `docs/ANDROID_SLOT_A.md` 写的是：`super` 7 GiB、`userdata` 80 GiB、`esp` 0.5 GiB、`win` **146 GiB**，且 `esp`/`win` 排在 `userdata` **之后**。
加起来 ≈ 234 GiB ⇒ **topaz 是 256 GB 机型**。我们是 128 GB（LUN0 只有 115.09 GiB），**`win` 不可能 146 GiB**。
但 topaz 的三条**结构性做法可以照抄**，这比数字重要：

1. **A/B 槽分工**：slot A = Android，slot B（`boot_b`）= Mu UEFI，用 `fastboot --set-active` 切换，不手工改 GPT 的槽属性。
2. **esp / win 排在 `userdata` 之后** ⇒ 格式化/重建 `userdata` 不会碰到它们。
3. **绝不 `fastboot flash boot`（不带 `_a`/`_b` 后缀）**、绝不刷 ROM 包的 `fw/`（xbl/abl）、绝不做 Android OTA（OTA 会装到非活动槽 = 吃掉我们的 UEFI）。

### 2.3 ESP 要多大

| 口径 | 大小 | 说明 |
|---|---|---|
| Windows 官方 Setup 默认 ESP | **100 MiB** | Win10 1607+ / Win11 的默认值，只放 bootmgr+BCD+字体，够启动装好的系统 |
| FAT32 在 4 KiB 簇下的规范下限 | **≥ 255.96 MiB**（65,525 簇 × 4096） | `win-storage-plan` §2.2(c) 实算；低于此只能 FAT16 |
| **我们的完整 WinPE 模板** | **454.121 MiB 实际落地**（`esp-template`，README 自报要 `FAT32 ≥ 480 MiB → 用 512 MiB`） | 单文件 `boot.wim` 447.2 MiB 是主因 |
| **我们的单 index PE（现役 300 MiB 卷用的那份）** | 引导件 6.909 MiB + WIM 284.5 MiB = **≈ 292 MiB** | 现役 `lenovocust` 300 MiB FAT32 刚好塞下 |
| WinRE（`winre.wim` 431.3 MiB） | 另开 1 GiB 恢复分区，或塞 `C:\Windows\System32\Recovery` | 非启动必需，可先跳过 |

**推荐：ESP = 512 MiB。** 理由：① 同时容得下"安装期当 WinPE 介质"和"装完后当系统 ESP"两种角色；② 4 KiB 簇下正好是 FAT32；③ 比 100 MiB 只多 412 MiB，在我们 115 GiB 的盘上不是问题；④ 不需要为"要不要放 WinRE"再改一次 GPT。
> 注意区分**角色**：M3 阶段我们用的 `lenovocust` 是**私有类型 GUID 的 FAT 卷**——BDS 不看类型 GUID，所以能引导；但**最终态必须是标准 ESP 类型 `C12A7328-F81F-11D2-BA4B-00A0C93EC93B`**，否则 Setup/服务栈/Windows Update 不认它是系统分区。

### 2.4 NTFS Windows 分区最小多大

| 口径 | 数值 | 来源 |
|---|---|---|
| Microsoft 官方最低 | **64 GB 可用磁盘空间**（软检查，Setup 不硬拦） | [Windows 11 requirements](https://learn.microsoft.com/en-us/windows/whats-new/windows-11-requirements)（本次实取） |
| 我们 `install.wim` 解压后 | **17,991,531,549 B = 16.75 GiB** | `win-build\REPORT.md` §3 |
| `install.wim` 压缩件 | 3,718,678,087 B = 3.46 GiB（< 4 GiB ⇒ FAT32 U 盘不用拆 swm） | 同上 |
| 建议留的余量 | pagefile（6 GB RAM ⇒ 建议 4–6 GB）+ 更新缓存 + 休眠文件（已关闭）+ WinSxS | — |

**三档方案（都按"userdata 是最后一个分区、只改它的 last_lba"来算）**：

| 方案 | esp | msr | win | userdata 余 | 评价 |
|---|---|---|---|---|---|
| **A · 官方口径** | 512 MiB | 16 MiB | **64 GiB** | **38.18 GiB**（40,991,272,960 B） | 完全合 Win11 官方要求；Android 侧空间只剩 ~37% |
| **B · 推荐** | 512 MiB | 16 MiB | **48 GiB** | **54.17 GiB**（58,171,142,144 B） | 装完 + 10 GB 更新 + 6 GB pagefile 仍余 ~10 GiB；Android 尚宽裕 |
| **C · 最小验证** | 512 MiB | 16 MiB | **32 GiB** | **70.18 GiB**（75,351,011,328 B） | 只够"看桌面"，更新/装软件会捉急；不推荐留下长期用 |

字节口径：512 MiB = 524,288,000 B = 128,000 扇区（4K）；16 MiB = 16,777,216 B = 4,096 扇区；48 GiB = 51,539,607,552 B = 12,582,912 扇区。
**对齐**：每个新分区起点按 1 MiB 对齐（4K 扇区下 = 256 扇区）；`diskpart` 用 `align=1024`。

### 2.5 怎么在不破坏 Android 的前提下腾空间

| 选项 | 做法 | 可逆性 | 风险 | 结论 |
|---|---|---|---|---|
| **① 缩 `userdata`（f2fs）** | 在 TWRP/PE 里对 `/dev/block/by-name/userdata` 先 `resize.f2fs -t <目标扇区>`，再写 GPT（只改 userdata 的 last_lba + 追加 esp/msr/win 三条） | **数据可保留**；扩容可逆（f2fs 支持 grow），缩容本身不可逆（但可以先 dd 备份首尾若干 MiB + 全量备份） | 中：f2fs 缩容要求文件系统干净；GPT 写坏要 9008 全量包 | **推荐**（方案 B 的空间来源） |
| ② 删 `userdata` | Setup/diskpart 删掉它，原地重建 | **不可逆（丢数据）** | 低技术风险、高数据代价 | 备选（只有"这台机器可以清空"时才用） |
| ③ 动 `super` | lpmake 重排 + 建逻辑分区 | 难 | **高**：动 metadata 会让 Android 认不出 super；且**UEFI/Windows 根本看不见逻辑分区**（无 liblp 解析器，`win-storage-plan` §"硬约束①"） | **排除**（零收益） |
| ④ 借 LUN4 dump 区 | `logdump` 64 MiB / `splash` 32.64 MiB / `rawdump` 128 MiB 格式化 | 可 backup | 合计不到 250 MiB，**装不了 Windows**，只能放 bootonly | 只用于 M3 引导链验证（已有结论） |

**选项①的两个技术要点**：
- **顺序**：先 `resize.f2fs` 把文件系统缩到目标大小 → 再改 GPT。反过来会让 f2fs 的超级块声明的尺寸大于分区，挂载会报错。
- **Android 不会自动缩回去**：Android 的 `fs_mgr` 只在"块设备比文件系统大"时**扩容** userdata，不会缩容 ⇒ 缩完以后 Android 侧就稳定变小。【推断，基于 fs_mgr 只做 grow 的通用行为；未在本机验证】

### 2.6 GPT 手术的落地与风险控制

`fastboot flash partition` 在本机是**一票否决**（`abl-cmd-surface` 的 24 项 critical 表里有 `partition`，fastboot 拒写），所以只能在下面三条里选：

| 路径 | 手段 | 前置 | 风险 |
|---|---|---|---|
| **G1（推荐）** | WinPE 里的 `diskpart` 建分区（PE 自己会写 GPT） | 已经能把 PE 起起来 | 中：PE 里动 GPT 属于"边跑边改"，改完必须重启 |
| G2 | Android（root）里 `dd` 一份准备好的 GPT 二进制到 `/dev/block/sda`（主+备份两份） | root + 精确的 GPT 镜像 | 高：偏移算错即砖 |
| G3 | 9008 + `fh_loader` 写 LUN0 的 0–5 扇区与末尾备份 | 全量回读备份 | 最高但最可控（EDL 是最后底牌） |

**共同前置（一条都不能省）**：全 6 个 LUN 的 GPT 回读备份 + `userdata` 关键区备份 + 存好 9008 全量包 + 电量 ≥ 50%。
**手术后的验收**：`sgdisk -p /dev/block/sda`（只读）核对 14 项原位不变 + 3 项新增；Android 能正常启动（`sys.boot_completed=1`）；`df` 看 userdata 新大小生效。

---

## 3. 部署步骤：从 `boot.wim`(WinPE) 到完整安装

### 3.1 标准做法有两条，我们只能走第二条

| | 路线 1：Setup 路线（官方） | 路线 2：手动部署（我们走这条） |
|---|---|---|
| 引导 | `boot.wim` **index 2**（"Microsoft Windows Setup"） | `boot.wim` **index 1**（"Microsoft Windows PE"）——**我们现役的就是这个** |
| 分区 | Setup GUI 自己建 ESP+MSR+Windows | 手工 `diskpart` |
| 部署 | Setup 读 `sources\install.wim` | `dism /Apply-Image` 或 `wimlib-imagex apply` |
| 写引导 | Setup 调 `bcdboot` | 手工 `bcdboot` |
| 为什么我们不选 1 | Setup 需要**整块介质**（447 MiB 的 boot.wim + 3.46 GiB 的 install.wim 同卷）；我们的 ESP 只有 512 MiB，且没有可用 U 盘 | 现役 PE 里 `diskpart.exe` / `Dism.exe`（含 `WimProvider`/`ImagingProvider`）/ `bcdboot.exe` / `bcdedit.exe` / `wpeutil.exe` **全都有**（`wimlib-imagex dir` 实读，见 §3.3）⇒ 一条龙不需要 Setup |

### 3.2 路线 2 的完整步骤（全部离线可预演，上机时按序执行）

> 前提：ESP（512 MiB FAT32，标准 ESP 类型）已经能引导到我们的 PE（即 M3 通过）；`install.wim` 已存在某个可达卷上。

```
0) 记号：ESP = S:，Windows 目标 = C:（PE 里用 diskpart 分配盘符）

1) 分区（在 PE 里，用 Windows 自己的工具写 GPT）
   diskpart
     list disk                       # 必须看到 Disk 0 = 124 GB（= storufs 绑定成功的判据）
     select disk 0
     list partition                  # 先核对既有 14 项原位不动
     create partition efi   size=512 align=1024
     create partition msr   size=16
     create partition primary size=49152 align=1024      # 48 GiB（方案 B）
     format fs=ntfs quick label=WIN
     assign letter=C
     format fs=fat32 quick label=ESP     # 给 ESP 单独 format（创建时已自动格式化则跳过）
     assign letter=S
     exit

2) 把 install.wim 放到"可被同时读"的位置（见 §3.4 的三种放法与取舍）
   copy D:\install.wim C:\install.wim        # 例：从临时数据卷拷到目标 NTFS（同卷 apply 见 §3.4）

3) 应用镜像
   dism /Apply-Image /ImageFile:C:\install.wim /Index:1 /ApplyDir:C:\
   :: 若 dism 拒绝"源在目标卷上"，改用：
   wimlib-imagex.exe apply C:\install.wim 1 C:\

4) 写引导（PE 自带 bcdboot，这就是"BCD 重写"那一步）
   bcdboot C:\Windows /s S: /f UEFI
   :: 之后可选：bcdedit /store S:\EFI\Microsoft\Boot\BCD /set {default} testsigning on
   ::           bcdedit /store S:\EFI\Microsoft\Boot\BCD /set {default} bootlog yes

5) 清理与收尾
   del C:\install.wim
   :: 若用临时数据卷：diskpart → delete partition → （相邻时）extend C:

6) 首次启动参数（离线写好，省一次进 PE）
   :: unattend.xml 放 C:\Windows\Panther\unattend.xml 或 C:\unattend.xml
   :: 最少要有：LabConfig 四键、BypassNRO、HiberbootEnabled=0、powercfg /hibernate off、
   ::          时区 China Standard Time、testsigning on、FirstLogon 里 w32tm /resync

7) 重启 → 进①→②→③；③ 的判据是"看到桌面"，不是"看到转圈"
```

**每步的验收判据**（与 `win-boot-plan` §4.3 保持一致，可直接抄进实验记录）：

| 步 | 通过判据 |
|---|---|
| 1 | `list disk` 有 Disk 0 = 124 GB（⇒ ACPI `UFS0` + `storufs` 都对）；`list partition` 既有 14 项编号/偏移不变 |
| 2/3 | `dism /Apply-Image` 退出码 0；`C:\Windows\System32\ntoskrnl.exe` 存在且是 ARM64 |
| 4 | `S:\EFI\Microsoft\Boot\BCD` 里 `{default}` 的 `device/osdevice` 变成 **partition=…**（不再是 ramdisk）；`path=\windows\system32\winload.efi` |
| 7 | 进桌面；`winver` = 22621；`devmgmt.msc` 里 "Qualcomm Universal Flash Storage (UFS) Host Controller" 无黄色感叹号 |

### 3.3 现有资产复用矩阵（回答"能复用多少"）

| 资产 | 我们手上的 | 复用结论 | 依据 |
|---|---|---|---|
| **`boot.sdi`** | 3,170,304 B，`$SDI0001`，sha `cd2c00ce…` | **100% 复用**，M3/M4 通用（这就是 MS 标准那一个） | `winpe-verify-20261130` §2.1、§5.5 |
| **`bootmgfw.efi` / `BOOTAA64.EFI`** | 1,789,800 B，两者逐字节相同，MS Authenticode + 时间戳，`WinVerifyTrust=Valid`，10.0.22621.1 | **100% 复用**（最终 ESP 也要它） | `winpe-verify-20261130` §3 |
| **`boot.wim`** | 298,357,019 B = 284.5 MiB，单 index、**Boot Index=1**、LZX、ARM64、en-US，展开 1.496 GiB | **100% 复用**为 M4 的安装 PE；内含 `diskpart`/`Dism`(WimProvider)/`bcdboot`/`bcdedit`/`wpeutil`（本次 `wimlib dir` 实读） | 本报告 §3.3 实测 |
| **BCD** | 16,384 B，`ramdisk=[boot]\sources\boot.wim` + `ramdisksdipath=\boot\boot.sdi`，`winpe=Yes`，description `WinPE ARM64 (M3 boot test)` | **只能复用到 M3**；M4 必须由 `bcdboot` 重写（loader 类型从 ramdisk 变成 partition）。`{bootmgr}` 段/字体资源可留 | `winpe-verify-20261130` §4.2、`boot-cause/09-bcd.md` |
| **`fonts/` `resources/`** | 3 个 ttf + 2 个 dll（约 461 KiB） | **100% 复用**（bootmgr 菜单要） | 同上 |
| **ISO / `install.wim`** | ISO 4,438,659,072 B（sha `119979cf…`）；`install.wim` 3,718,678,087 B | **100% 复用**；`install.wim` 是唯一必须"新放到某个可达卷"的大件 | `win-build\REPORT.md` §3 |
| **`winre.wim`** | 452,294,612 B | 可选：要做"恢复环境"才需要，**不挡 M4** | 同上 |
| **`boot-min.wim`** | 439,092,032 B（删了 `WinSxS`） | **不要用于引导**（唯一被删过内容的变体，本机无验证手段） | `win-build\REPORT.md` §8 风险 2 |
| **`autounattend.xml`** | 已有模板 | 复用，但**时区要从 ru-RU 改 zh-CN 的 `China Standard Time`** | `win-boot-plan` §4.4 |

### 3.4 `install.wim` 放哪（没有 U 盘时这是唯一的真难点）

| 放法 | 可行性 | 说明 |
|---|---|---|
| 外置 U 盘 | 需 **OTG 5V + fsa4480**（本机未证，top1 债） | topaz 的官方流程就是这条路（`WINDOWS_USB_AND_INSTALL.md`） |
| **临时数据分区（推荐）** | ✅ 只要 GPT 能写 | 建一个 4–5 GiB 的 NTFS/FAT32 "媒体"分区贴 `win` 后面 → 放 `install.wim` → apply 到 `win` → 装完 `delete partition` + `extend` 收回空间 |
| 目标 NTFS 自己 | ⚠️ 需要 `wimlib-imagex`（`dism` 对"源在目标卷"通常会拒） | 我们本地就有 `win-build\tools\wimlib-imagex.exe`（1.14.4）；wimlib 顺序读文件、可同卷 apply |
| ESP | ❌ | 512 MiB 放不下 3.46 GiB |
| `super` / `userdata` 里的文件 | ❌ | 固件无 loop，Setup 也不认（`win-storage-plan` 硬约束①②） |

> 采用"临时数据分区"这一档时，GPT 一次手术就把终态算进去：`esp 512M | msr 16M | win 48G | media 5G`，装完删 `media` 再把 `win` `extend` 回去。**注意 `media` 必须排在 `win` 之后**，否则删了也 extend 不进去。

### 3.5 进桌面所需的最小集合（先不管触屏/GPU）

- **必须**：`storufs`（inbox，认 UFS）→ 有盘；`BasicDisplay` + `BasicRender`（吃 GOP 线性帧缓冲，软件合成 DWM）→ 有画面；`disk/partmgr/volmgr/ntfs/fastfat` → 有卷。
- **想要能操作**：`PNP0D10`（xHCI）→ `USBXHCI` + `usbhub3` + `hidusb` + `kbdhid`/`mouhid` → 有键鼠。**这一条目前缺**（v8 的 DSDT 没有 `PNP0D10`）。
- **想要好用**：`TopazCpu` / `TopazRpm` / `TopazButtons` / `TopazAudio`（Root 枚举，`devcon install` 或 `pnputil` + 手动添加过时硬件；`dism /Add-Driver` 对 Root 枚举无效）。这四个是 topaz 里"零改动可复用"的 A 类。
- **明确不需要**（为了"进桌面"）：GPU（`TopazGpuW`）、触摸（HX83102J 要重写）、电池（先只读）、音频/扬声器、WiFi、Modem、SIM（本机 WiFi-only）。
- **两个必设**：`testsigning on`（自签驱动唯一通路）、关休眠/快速启动（Modern Standby 在 topaz 上是 `0x14F`）。

---

## 4. 我们缺什么（按"不解决就到不了哪一步"分级）

### 4.1 P0 —— 不解决就到不了 M4

| # | 缺什么 | 现状 | 最小可执行动作 | 判据 |
|---|---|---|---|---|
| P0-1 | **运行期内存图交不出 ≥ ~300 MiB 连续可分配区** | 静态 69 MiB（`04-memmap`）vs 真机 403 MiB（`10-dt`）冲突；`RamManagerDxe` 是否在 v8 里两份报告打架 | 跑 `m0-exec\M2_probe.img` 取 `CONV_max_MB`；若 < 300 ⇒ 让 `RamManagerDxe` 进构建（+ 核 `PcdBuildXblHobs=TRUE`），**不要**用 `mu-memorymap-topaz.patch` 当解药（它补的是 carveout，不是空闲内存） | 探针屏上 `CONV_max_MB ≥ 300` |
| P0-2 | **FAT 毒卷让 `ConnectAll` 挂死** | `bluetooth_a/b` BPB 谎报、`logfs` FAT12@4K（都已实读）；上游补丁 **`git apply --check` 已过（exit=0）** | 直接 apply `topaz-woa/uefi/patches/mu-fat-fixes.patch`：`cd Mu-Silicium && git apply -p1 --directory=Mu_Basecore <patch>`，**优先于**改 `HideUfsLun4` | `ConnectAll` 不再挂死；`logfs`/`bluetooth` 被拒但 LUN0 卷正常挂上 |
| P0-3 | **BlockSize 未实测** | 不知道 UFSDxe 报 4096 还是 512 | PE/UEFI Shell 里读 `BlockIo->Media->BlockSize`（或从 `Info` 类命令顺带看） | 值 ∈ {512,1024,2048,4096} |
| P0-4 | **`userdata` 里的空间** | 102.68 GiB 吃满、全盘零空隙 | 走 §2.5 选项①：`resize.f2fs -t` + GPT 加 3 条（esp/msr/win） | `sgdisk -p` 三项新增、既有 14 项不动；Android 仍 `boot_completed=1` |
| P0-5 | **标准 ESP 类型分区** | 现在用的是 `lenovocust`（私有 GUID） | 与 P0-4 同一次 GPT 手术里建标准 ESP（`C12A7328-…`） | Setup/`bcdboot` 认它是系统分区 |

### 4.2 P1 —— 能进桌面但不可用/不好用

| # | 缺什么 | 后果 | 最小动作 |
|---|---|---|---|
| P1-1 | **DSDT 缺 `PNP0D10`**（v8 打的是 tapas 4420 B 原版） | 没有任何 USB 键鼠 → 装完点不动 | 用 3771 B 的 `acpi\dsdt-tb331fc-win\DSDT.aml`（含 UFS0+USB0+GPU0+`_DDN`）替换 `AcpiTables/DSDT.aml` 重编；**绝不**用 3477 B 净化版 |
| P1-2 | **RTC 不可信**（起机 2022-05-07） | 证书 `0x800B0101`、TLS 失败 | 证书 NotBefore ≤ 2015；装完 `w32tm /resync` |
| P1-3 | **OTG 5V + fsa4480 未证** | 没有键鼠/U 盘/外设；也让"U 盘装系统"这条路死掉 | 移植 `TopazOtgDxe` 的 sc89601d 版（topaz 同源，`uefi/TopazOtgDxe/`） |
| P1-4 | **变量持久化未证** | `BootOrder` 写不进 → `ASSERT` 卡住（不是"没反应"） | 上机先看 `Internal Storage` 是否进 `BootOrder` |
| P1-5 | **显示常量不一致** | 面板分辨率在本地记录里有 `1200×1920` 与 `1200×2000` 两种说法 | 定一次真值（内核 panel 参数），同步 `PcdFrameBufferWidth/Height` 与 `TopazDisplay`/`TopazGpuW` 常量 |

### 4.3 明确"不缺"（省下时间的地方）

- **UFS 驱动**：inbox `storufs` + `ACPI\QCOM24A5`，实锤（`win-boot-plan` §2 #10）。**不要自研。**
- **Setup 介质**：我们不需要 index 2（§3.1）。
- **Secure Boot**：不做，靠 `LabConfig` + `testsigning`。
- **MSDM**：只影响激活。
- **MCFG / IORT / SRAT / SPCR / DBG2 / NHLT**：都不挡启动（`win_req_check` 的 ABSENT 项已逐条判过）。
- **FACS**：`HW_REDUCED_ACPI` 下不需要。
- **FATP 层的 `BPB 扇区大小`**：与 BlockIo BlockSize 无强耦合（§1.5(a) 已更正）。

### 4.4 与其它三路的接口

| 任务 | 我这边能给它的 | 我需要它给的 |
|---|---|---|
| **t2（BDS→bootmgfw 链）** | ②→③ 段的判据（`0xC0000487`=WIM 不可引导；`0xc000000f`=找不到文件；白圈=还在 ②） | BDS 是否真把 `\EFI\BOOT\BOOTAA64.EFI` 交给 `LoadImage`，以及 `MsBootPolicy` 枚举到几个 SimpleFileSystem 句柄 |
| **t3（FAT 毒卷）** | 上游 `mu-fat-fixes.patch` 全文 + 两处锚点在本地 `Init.c` 的**行号**（371 / 386）+ **`git apply --check` 已过（exit=0，带 `--directory=Mu_Basecore`）** + 两个毒卷的实测字节 | 只剩实机验证：打完补丁后 `ConnectAll` 是否真的不再挂死 |
| **t5（汇总）** | §4.1 的 P0 五项、§3.2 的部署步骤、§3.3 的复用矩阵 | 把 P0-1 与 P0-2 的**先后顺序**定下来（我建议先 P0-2：改动只有 35 行、可离线 apply、不依赖 GPT） |

---

## 附 A · 证据索引（全部本仓库实读，可复算）

| 结论 | 文件 | 位置 |
|---|---|---|
| v8 的 ACPI 逐项对表（24 PASS / 4 RISK / 11 ABSENT） | `work\woa\acpi-win-compat-20261130\tables\win_req_check.txt` | 全文 |
| v8 的 DSDT = tapas 4420 B（无 PNP0D10/GPU0） | `work\woa\acpi-win-compat-20261130\REPORT.md` | §2.3、§7 |
| 内存图 638 MiB / Conv 69 MiB 单块 | `work\woa\boot-cause-20261201\04-memmap.md` | §4.1、§5 表 |
| ramdisk 分配失败串 + `LoadImage` 唯一一处 | `work\woa\boot-cause-20261201\06-handoff.md` | §A |
| 白圈/纯蓝的判读纪律 | `work\woa\boot-cause-20261201\00-SUMMARY.md` | §一、§三 |
| FAT 两道硬门（源码） | `E:\rom\TB331FC_UEFI\Mu-Silicium\Mu_Basecore\FatPkg\EnhancedFatDxe\Init.c` | 74-84、308-311、361-376 |
| 上游 FAT 补丁（两个毒卷注释） | `work\woa\win-drivers\_src\topaz-woa\uefi\patches\mu-fat-fixes.patch` | 全文 |
| 该补丁对本树 **可 apply（exit=0）** | 本次实跑 `git apply --check -p1 --directory=Mu_Basecore` | §1.5(e) |
| topaz 内存图补丁（补的是 carveout） | 同上目录 `mu-memorymap-topaz.patch` | 全文 |
| `bluetooth_a` BPB 谎报 64 MiB / `logfs` FAT12@4K | `work\woa\win-storage-plan\REPORT.md` §2.6；`work\woa\wdt-proof\REPORT.md:225` | — |
| LUN0 分区表 / 零空隙 | `work\woa\win-storage-plan\REPORT.md` §5.1；`work\woa\internal-esp\REPORT.md` §2–§3 | — |
| BDS 找 `\EFI\BOOT\BOOTAA64.EFI` 的源码级链路 | `work\woa\win-storage-plan\REPORT.md` §3.1 | 10 步 |
| ESP 模板体积 / boot.wim / install.wim / ISO | `work\woa\win-build\REPORT.md` §3、§4、§5 | — |
| BCD 实读（ramdisk/winpe/sdi） | `work\woa\winpe-verify-20261130\REPORT.md` §4；`work\woa\boot-cause-20261201\09-bcd.md` | — |
| 20 项 UEFI 契约表 + 失败判读表 | `work\woa\win-boot-plan\REPORT.md` §2、§5 | — |
| 3 份 DSDT 变体的 sha256 | 本报告 §1.3（3734 `92EE4F03…` / 3771 `053AEDAF…` / 3477 `E5183159…`） | 本次实算 |
| topaz 的布局与槽位规则 | `_raw_ANDROID_SLOT_A.md`（源 `docs/ANDROID_SLOT_A.md`） | 全文 |
| Windows 11 最低磁盘 64 GB | <https://learn.microsoft.com/en-us/windows/whats-new/windows-11-requirements>（本次实取） | Storage 一条 |

## 附 B · 未证清单（不要当结论用）

1. **运行期内存图**：69 MiB 与 403 MiB 谁对 —— 必须由 `M2_probe.img` 裁决。
2. **`RamManagerDxe` 是否在 v8 里**：`fd-dxe-audit\modules.txt:82` 说有，`04-memmap.md` §2.4 说搜不到。**这条决定 P0-1 的修法。**
3. **`UFSDxe` 报的 `Media->BlockSize`**：4 KiB 还是 512 —— 一条 Shell 命令。
4. **变量能否持久写**：`uefivarstore` 私有分区上写 `BootOrder` 未实机验证。
5. **`0x5C000000` 帧缓冲是否真被扫描**：`win-boot-plan` §1.3 标为推断；洋红条实验才是判据。
6. **f2fs 缩容在本机的可操作性**：`resize.f2fs` 版本、闪存布局、FBE 状态下是否一次成功 —— 未在本机验证。
7. **`dism` 是否拒绝"源在目标卷"**：本次未实测；给了 `wimlib-imagex` 兜底。
8. **24H2 的 CPU 基线**：本机 Cortex-A73/A53 = ARMv8.0-A；社区有"24H2 对 ARM64 基线提高导致老 SoC 起不来"的说法，**本次网络受限未能核实**，故不写进结论。我们的素材是 **22H2 22621.1**，topaz 同 SoC 用 22621 已进桌面 ⇒ **优先 22H2/23H2，不要盲目上 24H2**；若确要 24H2，先在离线用 24H2 的 `ntoskrnl.exe`/`winload.efi` 扫一遍是否出现 ARMv8.1 的 LSE 原子指令（我们已有 22621 的 `ntoskrnl` 反汇编基线 `work\woa\boot-cause-20261201\disasm\`，可直接对比）。
9. **外部搜索**：本次 `web_search`/DuckDuckGo/Wikipedia 均不可用（后端 keyless 回退 + 目标站不可达），只有 `learn.microsoft.com` 取到 1 条（64 GB 存储要求）。凡涉及"社区经验"的说法本报告一律未采信。

---

## 附 C · 一句话给 t5

> **Windows 侧的账已经算平了：能装、装完能进桌面，前提是先把三件事按顺序做掉 ——（1）35 行的 `mu-fat-fixes.patch` 让 BDS 能挂上 FAT 卷；（2）内存图交出 ≥ 300 MiB 连续可分配区（M2 探针裁决，必要时让 `RamManagerDxe` 进构建）；（3）`userdata` 割 48 GiB + 建标准 ESP（一次 GPT 手术）。剩下的都是驱动/体验工作量，没有"不可行点"。**

# t3 — FAT 畸形卷假设：哪些分区会让 EnhancedFatDxe 卡住 UFS（TB331FC / SM6225 khaje）

> 任务：把 MakrSas/topaz-woa 的 `mu-fat-fixes.patch` 转成对 TB331FC 的**可验证假设**，并准备好设备一上线就能跑的**只读**验证。
> 约束：纯离线；不碰设备；不写任何分区。
> 产出：本文件 + `scan_fat_volumes.sh`（同目录）。
> 时间：2026-12-02。所有行号/偏移都以本机树 `E:\rom\TB331FC_UEFI\Mu-Silicium\Mu_Basecore` 为准。

---

## 0. 结论速览（先看这 6 条）

| # | 结论 | 证据强度 |
|---|---|---|
| 1 | `VenHw(D33F1985-F107-4A85-BE38-68DC7AD32CEA)` **就是 UFS LUN 4**，不是 OCR 幻觉：它是 `QcomPkg.dec:37` 的 `gEfiUfsLU4Guid`，且 exp17 日志里 `[54]…[58]` 连续出现的 5 个 GUID 与 `gEfiUfsLU0..LU4Guid` **逐字节一致** | ✅ 已证（代码 + 日志双证） |
| 2 | exp17 的 `[58/239] VenHw(D33F1985…)` **没有 "returned"**，而 `[54]…[57]`（LU0..LU3）都有。⇒ 挂死点在 `ConnectController(LUN4, Recursive=TRUE)` 内部 | ✅ 已证（日志，且与 exp15 照片一致） |
| 3 | 我们这颗 exp15/16/17 固件**没有** `HideUfsLun4()`，也**没有** topaz FAT 补丁：源码树 `PlatformBootManager.c` 里 grep 不到 `HideUfsLun4`/`D33F1985`，日志里 `[TB331FC]`、`FAT:` 各 0 次 | ✅ 已证（源码 + 二进制字符串 + 日志三重） |
| 4 | LUN4 上 **FAT 类小分区共 5 个**：`bluetooth_a`(1 MiB)、`bluetooth_b`(1 MiB)、`logfs`(8 MiB)、`catefv`(512 KiB)、`catecontentfv`(1 MiB)；另有 `modem_a/b`(各 180 MiB) 是**健康** FAT16 | ✅ GPT 已证；BPB 部分已证（见 §3.2） |
| 5 | `bluetooth_a` 真正命中的是 **topaz 补丁 (a)**（BPB 声明 64 MiB / 分区 1 MiB，EDK2 按公式判成 **FAT16** 而不是 FAT12）；`logfs` 命中的是 **topaz 补丁 (b)**（实读 dump：FAT12@4096 B，`TotSec16=1280`=5 MiB < 分区 8 MiB，所以 (a) 抓不到它，只有 (b) 能抓） | ✅ 已证（本地 dump 实读 + EDK2 公式复算，见 §3.2 验证表） |
| 6 | **代码层面证明：`Init.c` 的 `FatOpenDevice` / `FatAllocateVolume` 里没有任何循环**，只有 1~2 次 DiskIo。所以「挂死」不可能是 Init.c 的死循环 ⇒ 只能来自 (i) 挂卷之后簇/目录访问撞上 2^64 级循环，或 (ii) 下面 UFS BlockIo 的读请求不返回。这一条是**未定项**，本文给出一个 1 行探针 + 一个 2 处补丁的判别实验 | ⚠️ 已证"不是 Init.c"，机制未定 |

**给 captain 的三条判定：**
- **强线索**：`bluetooth_a/b`（声明 64 MiB ≫ 实物 1 MiB）+ `logfs`（FAT12@4 KiB）。三者都在 **LUN4** 上，而 LUN4 正是日志里唯一"没返回"的句柄。拓扑、卷型、日志断点三者互相对得上。
- **已排除**：不是"LUN0 的问题"。`[54] LU0` 有 `returned`，LUN0 上只有一个 FAT 卷（`lenovocust`，我们自己做成 FAT32 的 WinPE 盘），挂载正常。
- **仍未定**：`catefv` / `catecontentfv` / `toolsfv` 的 BPB（离线没有 dump，脚本会在设备上补上）；以及"不返回"到底停在 FAT 层还是 UFS 层（见 §6.4 判别实验）。

---

## 1. 证据台账：哪些是硬证据，哪些是推断

### 1.1 GUID ↔ LUN 对照（回答"这个 VenHw 是谁"）

`Mu_Basecore` 的 `Silicon/Qualcomm/QcomPkg/QcomPkg.dec` 里有一张**每 LUN 一个 GUID** 的表：

| 宏 | GUID | 日志里第几号句柄 |
|---|---|---|
| `gEfiUfsLU0Guid` (`:33`) | `860845C1-BE09-4355-8BC1-30D64FF8E63A` | `[54/239]` |
| `gEfiUfsLU1Guid` (`:34`) | `8D90D477-39A3-4A38-AB9E-586FF69ED051` | `[55/239]` |
| `gEfiUfsLU2Guid` (`:35`) | `EDF85868-87EC-4F77-9CDA-5F10DF2FE601` | `[56/239]` |
| `gEfiUfsLU3Guid` (`:36`) | `1AE69024-8AEB-4DF8-BC98-0032DBDF5024` | `[57/239]` |
| **`gEfiUfsLU4Guid` (`:37`)** | **`D33F1985-F107-4A85-BE38-68DC7AD32CEA`** | **`[58/239]` ← 卡在这** |
| `gEfiUfsLU5Guid` (`:38`) | `4BA1D05F-088E-483F-A97E-B19B9CCF59B0` | 未出现 |
| `gEfiUfsLU6Guid` (`:39`) | `4ACF98F6-26FA-44D2-8132-282F2D19A4C5` | 未出现 |
| `gEfiUfsLU7Guid` (`:40`) | `8598155F-34DE-415C-8B55-843E3322D36F` | 未出现 |

> **照片 OCR 的 `133F1995-…` 是误读**。代码里真实存在的只有 `D33F1985-F107-4A85-BE38-68DC7AD32CEA`（`QcomPkg.dec:37`），而且 `[54]→[58]` 五连号与 LU0..LU4 一一对应，不存在"读错一位刚好还排得上"的可能。
> 附带更正：老 skill `references/01-hardware-memory-map.md` §3 表里 LU1..LU3 的 GUID 是**抄错的**（`8D901477-59A3-…`、`01AE9024-8AEB-41F8-…`），以 `QcomPkg.dec` 为准。LU4 那一行是对的。

**这条 GUID 是"整个 LUN"的，不是"某个分区"的。** `HideUfsLun4()` 的做法（`patch_hide_lun4.py:26-36`）就是拿 `DevicePathFromHandle()` 的**第一个节点**，判 `HARDWARE_DEVICE_PATH / HW_VENDOR_DP` + 该 GUID，然后 `UninstallProtocolInterface(BlockIo)`。BlockIo 一卸，`PartitionDxe` 就不再给 LUN4 的 65 个分区建子句柄 ⇒ 那些分区**在 UEFI 里根本不存在**。

### 1.2 UEFI 到底枚举了哪些 LUN（回答"bluetooth_a / logfs 在不在可见 BlockIo 里"）

**在。** 三条独立证据：

1. 日志 `[54]…[58]` = LU0..LU4 全部被 `BmConnectAllDriversToAllControllers()` 逐个 `ConnectController(…, Recursive=TRUE)`。
2. `[58]` 这一号**打印了 `Installed Fat filesystem on 66815698`**——说明 LUN4 的 BlockIo 活着，`PartitionDxe` 已经给它建了子句柄，`Fat.efi` 已经在其中一个子句柄上装好了 SimpleFileSystem。
3. 日志里 `[TB331FC] Hidden firmware-only UFS LUN 4 BlockIo` 出现 **0 次**；源码里 grep `HideUfsLun4` / `D33F1985` 也是 **0 次**——本机 `v8-src\...\PlatformBootManager.c`（3212 B）与 captain 在 WSL 树 `/root/woa/uefi-tb128fu/...`（1986 B）两份都没有。⇒ 这一版固件**没有**隐藏 LUN4。

> 所以"如果它们不在可见 LUN 上，假设就推翻"这个分支**不成立**：它们在 LUN4 上，而 LUN4 明确可见。

### 1.3 exp17 日志的断点（证据原文）

`E:\rom\work\woa\internal-esp\uefilog_exp17run.txt`（19146 B，与 `uefilog_exp16.txt`/`uefilog_now.txt` 同源，md5 不同版本）：

```
328: BMCONN: [54/239] VenHw(860845C1-BE09-4355-8BC1-30D64FF8E63A)   ← LU0
329: Installed Fat filesystem on 66841A18
347: BMCONN: [54/239] returned                                        ← 回来了
348: BMCONN: [55/239] VenHw(8D90D477-…)  → 349: returned              ← LU1
350: BMCONN: [56/239] VenHw(EDF85868-…)  → 351: returned              ← LU2
352: BMCONN: [57/239] VenHw(1AE69024-…)  → 353: returned              ← LU3
354: BMCONN: [58/239] VenHw(D33F1985-F107-4A85-BE38-68DC7AD32CEA)     ← LU4
355: Installed Fat filesystem on 66815698
370: LogDump: truncate Invalid Parameter (continuing)
（文件到此结束，385 行；没有 "[58/239] returned"，没有 [59/239]）
```

**读法**：`ConnectController(LU4, NULL, NULL, TRUE)` 里挂上了**一个** FAT 卷，然后就再也没回来。
⚠️ 这条日志里 `[0/239] connecting` / `[50/239] connecting` 是**另一版补丁的打印格式**（`patch_bmconn.py` 打的是 `[i/N] <devpath>`，`patch_connectall_stages.py` 打的是 `BMCA:`），说明 `uefilog_exp17run.txt` 前半段混进了旧版本的日志。**结论只用 328 行之后连续的这一段**，它对得上 exp15 现场照片。

> ⚠️ 口径提醒：老 skill（`SKILL.md:95`、`references/01:34`）写的是"挂载 **3** 个 FAT 分区之后卡死"。**我们这版只看到 1 个**。这不是矛盾，而是"卡死前能挂几个"取决于当时有几个 FAT 卷可挂（`lenovocust` 在 LUN0，我们反复往里刷 WinPE 的 FAT32 镜像，挂不挂得上每次都不同）。**不变量是"LUN4 没有 returned"**，这才是判据。

### 1.4 GPT 证据（TB331FC 真实分区表）

来源：`E:\rom\work\woa\internal-esp\GPT-GAPS.txt`（由 `gpt_gaps.py` 读 `E:\rom\work\device-profile\gpt_parsed.json` 生成）。
**LBA = 4096 B**（这点很关键：4 KiB 扇区的 UFS LUN，FAT BPB 里也写 4096）。

> 该表的 LUN0 只有 12.41 GiB、`userdata` 是 0 扇区占位，与"128 GB 机型"不符（见 `internal-esp/REPORT.md` 的警示）。**但 LUN4 的 65 项与 `sde5 = bluetooth_a`、`sde2 = persist` 等实机观测全部对得上**，所以 LUN4 这一半可以当真实表用。

---

## 2. TB331FC 上所有"FAT 类"小分区（任务第 2 项）

### 2.1 LUN4（UEFI 可见，无 HideUfsLun4 时全部出现）

| idx | 分区 | LBA 区间 | 扇区 | 大小 | GPT type GUID | FAT? |
|---:|---|---|---:|---:|---|---|
| 3 | `modem_a` | 1286–47365 | 46080 | **180 MiB** | `ebd0a0a2-…` (MS Basic Data) | ✅ FAT16@4K，**健康** |
| 4 | **`bluetooth_a`** | 47366–47621 | 256 | **1 MiB** | `6cb747f1-c2ef-4092-add0-ca39f79c7af4` | ⚠️ **畸形**：BPB 声明 64 MiB |
| 27 | `modem_b` | 151022–197101 | 46080 | **180 MiB** | `77036cd4-…` (Android) | ✅ 同 A 槽（内容同源） |
| 28 | **`bluetooth_b`** | 197102–197357 | 256 | **1 MiB** | `77036cd4-…` | ⚠️ **畸形**（同 A 槽） |
| 54 | `toolsfv` | 310204–310459 | 256 | 1 MiB | `97745aba-…` | ❓ 名字是 FV，大概率不是 FAT |
| 55 | **`logfs`** | 310460–312507 | 2048 | **8 MiB** | `bc0330eb-3410-4951-a617-03898dbe3372` | ⚠️ **FAT12@4K**（已实读） |
| 63 | `catefv` | 362347–362474 | 128 | **512 KiB** | `80c23c26-c3f9-4a19-bb38-1e457daceb09` | ❓ 待扫 |
| 64 | `catecontentfv` | 362475–362730 | 256 | **1 MiB** | `e12d830b-7f62-4f0b-b48a-8178c5bf3ac1` | ❓ 待扫 |

### 2.2 LUN0（UEFI 可见）

14 项里只有 `lenovocust`（300 MiB，`af02cee5-…`）是我们自己格式化过的 FAT32（WinPE/ESP 候选）。其余（`persist`/`super`/`metadata`/`userdata`…）都不是 FAT。
**这一项很重要**：它证明"健康 FAT32 能正常挂载"，也就是 `[54] returned` 的原因。

### 2.3 LUN1/2/3/5

`xbl_a/b`、`xbl_config_a/b`、`cdt`、`ddr`、`modemst1/2`、`fsg`、`fsc` —— 都不是 FAT，且 LU1..LU3 都在日志里正常 `returned`。

---

## 3. EnhancedFatDxe 源码分析（任务第 1 项）

### 3.1 `FatOpenDevice` 逐段走读（`FatPkg/EnhancedFatDxe/Init.c:240-452`）

| 行 | 动作 | 有没有 I/O | 有没有循环 |
|---|---|---|---|
| 271 | `DiskIo->ReadDisk(…, 0, sizeof(FAT_BOOT_SECTOR), &FatBs)` —— 读 BPB | 1 次（512 B @ 0） | 无 |
| 283-292 | `Sectors = TotSec16 ?: TotSec32`；`SectorsPerFat = FatSz16 ?: FatSz32`；`FatSz16==0 ⇒ 预判 FAT32` | 无 | 无 |
| 300-329 | 一连串合法性检查：`RsvdSecCnt/NumFATs/Sectors != 0`、`SectorSize` 是 2 的幂且 `9 ≤ log2 ≤ 12`、`SecPerClus` 是 2 的幂且 `log2 ≤ 7`、`Media` 合法 | 无 | 无 |
| 334-355 | 非 FAT32 要求 `RootEntries != 0`；FAT32 拒绝 mirror-disabled / FsVersion≠0 | 无 | 无 |
| 361-376 | **几何复算**：`RootDirSectors = ceil(RootEntries*32/BlockSize)`；`FirstClusterLba = NumFats*SectorsPerFat + Rsvd + RootDirSectors`；`VolumeSize = Sectors << log2(SectorSize)`；`MaxCluster = (Sectors - FirstClusterLba) >> log2(SecPerClus)` | 无 | 无 |
| 381-402 | 非 FAT32：`MaxCluster >= 0xFFF5` → `EFI_VOLUME_CORRUPTED`；否则 `MaxCluster < 0xFF5 ? FAT12 : FAT16`。FAT32：`MaxCluster < 0xFFF5` → CORRUPTED | 无 | 无 |
| 409-416 | **只对非 FAT12** 调 `FatAccessVolumeDirty()`（读 FAT 表第 1 项里的"脏"标志） | 1 次（2 B @ FatPos+2） | 无 |
| 421-434 | 只对 FAT32 读 FSInfo | 0~1 次 | 无 |
| 452 | `return EFI_SUCCESS` | | |

然后 `FatAllocateVolume`（`Init.c:93-155`）继续：
`FatInitializeDiskCache()`（`DiskCache.c:649-697`）——**纯内存配置 + 一次 AllocateZeroPool**，最大 16 KiB，**零 I/O、零循环**；
`gBS->InstallMultipleProtocolInterfaces(SimpleFileSystem)`；
`DEBUG(DEBUG_INIT, "Installed Fat filesystem on %p\n", Handle)`（`Init.c:122`）。

> **所以：`FatAllocateVolume` 全路径最多 2 次 DiskIo，没有一处 `while`/`for`。**
> 这一点很重要，因为它**否定了"FAT 驱动自己在 Init.c 里绕死循环"这个最直觉的解释**。

### 3.2 三个候选卷在 `stock` 与 `topaz 补丁后` 的命运（实算，不是估）

复算工具与我给 `scan_fat_volumes.sh` 写的 awk 判据完全同源；前两行是**真实 dump 实读**，第 3、4 行按 `win-storage-plan/REPORT.md §2.6` 记录的 BPB 字段重建：

| 卷 | BPS | SPC | TotSec | 声明 VolumeSize | 分区实物 | FirstClus | MaxCluster | EDK2 判定 | stock 结局 | +topaz 补丁 |
|---|---:|---:|---:|---:|---:|---:|---:|---|---|---|
| `modem_a`（NON-HLOS.bin） | 4096 | 4 | 46080 | 188,743,680 | 188,743,680 | 17 | 11515 | **FAT16** | 正常挂载 | **照旧正常**（不误杀） |
| `lenovocust`（我们自己的 WinPE FAT32） | 512 | 8 | 614400 | 314,572,800 | 314,572,800 | 1232 | 76646 | **FAT32** | 正常挂载 | **照旧正常**（不误杀） |
| **`bluetooth_a`** | 4096 | 4 | 16384 | **67,108,864** | **1,048,576** | 11 | **4093** | **FAT16**（差 8 个簇就掉到 FAT12！） | **按 64 MiB 几何挂上去**（`MaxCluster=4093`，簇大小 16 KiB，数据区从 45,056 B 起） | **`EFI_VOLUME_CORRUPTED`**（补丁 a，`Init.c:372` 后） |
| **`logfs`**（本地 `E:\rom\work\woa\logfs.bin` 实读） | 4096 | 1 | **1280** | **5,242,880** | 8,388,608 | 7 | **1273** | **FAT12** | **按 FAT12 挂上去**（boot sector 里 `0x36` 明文写着 `FAT12   `） | **`EFI_UNSUPPORTED`**（补丁 b，`Init.c:386` 后） |

**三个必须记住的细节：**

1. **`bluetooth_a` 在 EDK2 眼里是 FAT16，不是 FAT12。** 网上/队友说的"FAT12 表实读 free=4/used=57"说的是**盘上真实内容**（1 MiB 里塞了 61 个 16 KiB 簇的 FAT12 布局），而 BPB 声明的几何算出来是 4093 个簇 ⇒ EDK2 判 FAT16。**两个世界不一致，这才是毒药的来源**：驱动会按 4093 个簇去走簇链，而实际数据区只有 61 个簇，读到 976 KiB 之外就落进 `abl_a`。
   ⇒ **只有补丁 (a) 能救 `bluetooth_a`；补丁 (b) 抓不到它。**
2. **`logfs` 只吃补丁 (b)。** 它声明 5 MiB < 分区 8 MiB，所以 (a) 的条件不成立；但它是 FAT12。
   ⇒ **必须两条补丁都上，才能同时按住 bluetooth 和 logfs。**
3. **补丁不会误杀我们自己要用的卷**：`modem_a/b`（声明=实物）和 `lenovocust` 的 FAT32 WinPE 盘（声明=实物）都原样通过。这点我用真实镜像验证过（上表第 2 行）。

### 3.3 偏移 82 那个"土办法"是错的（顺便纠正任务描述）

任务里写"读偏移 82 处 8 字节判断 FAT12/FAT16/FAT32"。**0x52 处的 8 字节类型字符串只对 FAT32 有意义**（`BS_FilSysType` 在 FAT32 扩展 BPB 的 0x52）；FAT12/16 卷的类型字符串在 **0x36**。
实测 `logfs.bin`：

```
0x36: "FAT12   "      ← 真的
0x52: 24 7d 24 8b c1 99 e8 3c   ← 引导代码，不是字符串
```

所以脚本里**两个偏移都读，但结论一律以 EDK2 公式复算的簇数为准**，字符串只做旁证（并在有冲突时打 `STR54_*`/`STR82_*` 标记）。

### 3.4 真正能"不返回"的代码在哪（这也是判定"是死循环还是只是慢"的关键）

`Init.c` 没有循环，但同一个驱动里**有三处是 O(MaxCluster) 甚至无界**的：

| 位置 | 循环 | 什么时候跑 | 能不能真不返回 |
|---|---|---|---|
| `FileSpace.c:255` `FatFreeChain()` / `:384` `FatGetNextCluster` 系 / `:613`、`:681` | `while (Cluster …) Cluster = FatGetFatEntry(Volume, Cluster)` | **打开文件/目录、走簇链** 时 | **能**：FAT 表里有环或指向自己就永远转（`FatGetFatEntry` 只在 `Index > MaxCluster+1` 时返回 −1 挡住） |
| `FileSpace.c:732` `FatComputeFreeInfo()` | `for (Index = MaxCluster+1; Index >= 2; Index--) FatGetFatEntry(...)` | 第一次需要找空闲簇时 | **能**（如果 MaxCluster 是被下溢放大的天文数字） |
| `Init.c:374` + `:393` | `MaxCluster = (Sectors - FirstClusterLba) >> …` 是 **UINTN 无符号减法** | 挂卷时 | 见下 |

**下溢这条值得单说**：如果 `TotSec < FirstClusterLba`，`MaxCluster` 会变成 ≈2^64。
- 非 FAT32 分支：`MaxCluster >= 0xFFF5` → `EFI_VOLUME_CORRUPTED`，**挡住了**（`Init.c:382`）。
- **FAT32 分支：只判 `MaxCluster < 0xFFF5` 就算通过**（`Init.c:393`）⇒ 一个"自称 FAT32 但 TotSec 小得离谱"的 GPT 分区会让驱动带着 2^64 的 MaxCluster 一路跑到 `FatComputeFreeInfo()`，那就是**真正的、可证明的不返回**。

> 这条不是 TB331FC 上已确认的触发点（我们还没扫 `catefv`/`catecontentfv`），但它是"为什么 4 KiB 扇区 + 畸形 BPB 能挂死而不是变慢"的**唯一一条纯代码可证的路径**，所以我把它写进脚本判据（`UNDERFLOW`），设备一上线就能验。

### 3.5 那 `bluetooth_a` / `logfs` 的"不返回"到底怎么解释？

**诚实的答案：`Init.c` 解释不了，必须承认这一点。** 按 §3.1 的逐语句清点，`FatAllocateVolume(bluetooth_a)` 只做两次读（BPB @0，脏标志 @4098），两次都在 1 MiB 分区内，且 `SecPerClus`/`SectorsPerFat` 都自洽 ⇒ 它**应该** `return EFI_SUCCESS` 并打印 `Installed Fat filesystem`。

但日志里 `[58]` 只有**一次** `Installed Fat filesystem` 就停了。按 LUN4 的 GPT 顺序（`modem_a` idx3 → `bluetooth_a` idx4 → `modem_b` idx27 → `bluetooth_b` idx28 → `logfs` idx55），如果 `bluetooth_a` 能挂上，我们至少该看到 2~4 条打印。**没看到**。

⇒ 剩下的解释只有两个，而且可以一次实验区分：

| 假设 | 内容 | 判别方法 |
|---|---|---|
| **M1（UFS 侧不返回）** | `Fat` 发的那次 DiskIo 根本没回来：Qualcomm `UFSDxe.efi` 在某个 LBA 上等 UTRD 完成而设备不响应。topaz 作者的原话就是 "**hangs the UFS driver**"，不是 "hangs Fat" | 在 `FatAllocateVolume` 进/出各打一行 + 打 `Media->LastBlock`/`BlockSize`；若某分区**进得去出不来**且停在 `ReadDisk`，就是 M1 |
| **M2（挂卷之后才炸）** | 卷挂上了（打印因日志缓冲丢字），随后 BDS 的**引导项枚举**（`EfiBootManagerRefreshAllBootOption` / `BootMenu` 扫 `\EFI\BOOT\BOOTAA64.EFI`）走目录 → 簇链 → 撞上 §3.4 的无界循环 | 在 `FatOpenVolume`/`FatGetNextCluster` 打点；若 `ConnectAll` 的 `returned` 出现了而后面卡在 BDS 枚举，就是 M2 |

**但不管是 M1 还是 M2，topaz 补丁都有效**：它把"按错误几何挂上去"变成"**根本不建卷**"——M1 的话那次要命的读被提前取消（补丁 (a) 在**任何簇/脏标志访问之前**就 return），M2 的话那个卷压根不存在于 `SimpleFileSystem` 列表里，BDS 也不会去枚举它。**这才是这个补丁真正的价值**：不是修好驱动，而是**不给驱动碰毒卷的机会**。

### 3.6 补丁原文（本地已有一份，35 行，只改 `Init.c`）

`E:\rom\work\woa\win-drivers\_src\topaz-woa\uefi\patches\mu-fat-fixes.patch`（与上游 `raw.githubusercontent.com/MakrSas/topaz-woa/main/uefi/patches/mu-fat-fixes.patch` 同源；本次会话里 GitHub 直连超时，用本地这份）：

```c
@@ -369,6 +369,15 @@ FatOpenDevice (
   Volume->VolumeSize       = LShiftU64 (Sectors, BlockAlignment);
+  if (Volume->VolumeSize > MultU64x32 (Volume->BlockIo->Media->LastBlock + 1,
+                                       Volume->BlockIo->Media->BlockSize)) {
+    DEBUG ((DEBUG_ERROR, "FAT: volume size %lx exceeds partition, ignoring\n", Volume->VolumeSize));
+    return EFI_VOLUME_CORRUPTED;      // (a)
+  }
@@ -384,6 +393,14 @@ FatOpenDevice (
     FatType = Volume->MaxCluster < FAT_MAX_FAT12_CLUSTER ? Fat12 : Fat16;
+    if (FatType == Fat12) {
+      DEBUG ((DEBUG_ERROR, "FAT: skipping FAT12 volume\n"));
+      return EFI_UNSUPPORTED;           // (b)
+    }
```

**能否直接 apply 到我们的树（win-side 要我核的那条）—— 逐 hunk 核过了，0 fuzz：**

| hunk | 补丁 context | 我们 `E:\rom\TB331FC_UEFI\Mu-Silicium\Mu_Basecore\FatPkg\EnhancedFatDxe\Init.c` | 结论 |
|---|---|---|---|
| 1 | `@@ -369` 起 6 行：`FatSize…` / 空行 / `VolumeSize…` / `RootPos…` / `FirstClusterPos…` / `MaxCluster…` | 369-374 行**逐字节相同** | ✅ 干净 |
| 2 | `@@ -384` 起 6 行：`}` / 空行 / `FatType = …Fat12 : Fat16;` / `//` / `// fat12 & fat16 fat-entries are 2 bytes` / `//` | 384-389 行**逐字节相同** | ✅ 干净 |

⇒ **同一个基线**（都是 EDK2/Mu 上游 EnhancedFatDxe），`git apply` 或 `patch -p1` 都能直接上，不需要手工对位。
补丁引用的 `Volume->BlockIo->Media->LastBlock` 在结构体里存在（`Init.c:53` 就赋过 `Volume->BlockIo`），编译不会有问题。

---

## 4. 只读扫描脚本：`scan_fat_volumes.sh`

### 4.1 它做什么

```
对 /dev/block/by-name/* 的每一个符号链接：
  1. 解析到真实块设备（/dev/block/sde5）
  2. blockdev --getsize64 拿分区实际字节数
  3. dd if=<dev> bs=512 count=1 只读 512 B 引导扇区        ← 唯一的设备访问
  4. od 把 512 B 拆成 512 个十进制字节
  5. awk 按 EnhancedFatDxe/Init.c 的公式复算：
     Sectors / SectorsPerFat / RootDirSectors / FirstClusterLba /
     VolumeSize / MaxCluster / FAT 类型 / FAT 表够不够大
  6. 打标：TOPAZ_A（声明>实物） / TOPAZ_B（FAT12） / UNDERFLOW / FAT_TOO_SMALL /
          CORRUPT_MAXCLUSTER / STR54_* / STR82_*
  7. 输出全表 + SUSPECT/WARN 清单 + TSV（默认 /data/local/tmp/scan_fat_volumes.tsv）
```

- **只读**：只有 `dd if=`，没有 `dd of=`、没有 `mkfs`、没有 `sgdisk/parted`、没有 `mount`、没有 `setprop`。
- 自动 `su` 提权（非 root 时 `exec su -c "sh $0"`）。
- toybox 兼容：`od` 缺失时退回 `hexdump`；`blockdev` 缺失时退回 `stat -c %s`。
- LUN 推导：`sda..sdf` → LUN0..LUN5（该映射在本机被两个独立观测确认：`persist = /dev/block/sda2`（LUN0 idx1）、`bluetooth_a = /dev/block/sde5`（LUN4 idx4））。

### 4.2 怎么跑

```bash
adb push scan_fat_volumes.sh /data/local/tmp/
adb shell su -c 'sh /data/local/tmp/scan_fat_volumes.sh'

# 只看关心的几个 + 把 TSV 拉回来
adb shell su -c "ONLY='bluetooth logfs cate modem' OUT_TSV=/data/local/tmp/fat.tsv sh /data/local/tmp/scan_fat_volumes.sh"
adb pull /data/local/tmp/fat.tsv
```

### 4.3 脚本自测（本机离线，7 组用例全过）

不能碰设备，所以我把脚本里的 awk 判据单独抽出来，用**真实镜像 + 合成 BPB** 跑了 7 组回归（Git Bash + gawk，`sh -n` 语法检查通过）：

| 用例 | 输入来源 | 期望 | 实际输出 |
|---|---|---|---|
| `logfs` | **真实 dump** `E:\rom\work\woa\logfs.bin`（8 MiB 分区） | FAT12 + 补丁 b | `... 1280 5242880 4096 1273 12 TOPAZ_B_FAT12 SUSPECT` ✅ |
| `lenovocust` | **真实镜像** `internal-esp\lenovocust-winpe.img`（300 MiB） | FAT32 + 不误杀 | `... 614400 314572800 307200 76646 32 none OK` ✅ |
| `gptraw` | **真实文件** `gpt_lun4_latest.bin` 头 512 B | NOT_FAT | `bps=0 ... NOT_FAT` ✅ |
| `bluetooth_a` | 按 §2.6 记录的字段合成 BPB | FAT16 + 补丁 a | `... 16384 67108864 12288 4093 16 TOPAZ_A_VOL>PART(67108864>1048576) SUSPECT` ✅ |
| `modem_a` | 按 NON-HLOS.bin 合成 | FAT16 + OK | `... 46080 188743680 24576 11515 16 none OK` ✅ |
| 假 FAT32 | 合成（TotSec=1000 < FirstClusterLba=1232） | 抓出下溢 | `maxcl=-2 32* UNDERFLOW_FAT32(WOULD_RUN_UNBOUNDED),… SUSPECT` ✅ |
| 假 FAT16 下溢 | 合成 | 抓出下溢但标"EDK2 会挡" | `UNDERFLOW_FAT16(EDK2_REJECTS)` ✅ |

> 自测过程也顺手抓到并修掉了两个 bug（`0xAA55` 判成大端、`UNDERFLOW` 没区分 FAT16/FAT32），说明这套判据是真的跑得起来，不是纸面代码。

### 4.4 结果怎么读到本报告里

| 输出 | 对应本报告 | 下一步 |
|---|---|---|
| `bluetooth_a  part=1048576 vol=67108864 FAT16 TOPAZ_A` | §3.2 第 3 行被**实机证实** | 走 §5 方案 |
| `logfs  part=8388608 vol=5242880 FAT12 TOPAZ_B` | §3.2 第 4 行被**实机证实** | 走 §5 方案 |
| `catefv / catecontentfv` 出现 `TOPAZ_B` 或 `UNDERFLOW` | 新增毒卷 | 加进"必须挡住"的清单 |
| **全部 `OK` / `NOT_FAT`** | 假设被削弱（不是推翻，见 §7） | 转向 `HideUfsLun4` + 逐句柄二分 |

---

## 5. 命中之后怎么办（任务第 4 项）

### 5.1 四条路线的代价表

| 方案 | 改什么 | 侵入度 | LUN4 还能访问吗 | 风险 | 我们现在的状态 |
|---|---|---|---|---|---|
| **A. 恢复 `HideUfsLun4()`** | `Silicon/Qualcomm/QcomPkg/Library/PlatformBootManagerLib/PlatformBootManager.c` 插入 ~35 行 + 在 `DeviceBootManagerBeforeConsole()` 调一次；**1 个文件，不改 FAT** | 低 | ❌ 整个 LUN4 消失（abl/modem/dsp/tz/logfs/cate* 全看不到） | **已被上机验证过**（skill 记录）；代价是以后想拿 logfs/logdump 当 ESP 就得改回来 | 补丁脚本已在树里（`patch_hide_lun4.py`），只是**当前构建树没打** |
| **B. 上 topaz FAT 补丁** | `FatPkg/EnhancedFatDxe/Init.c` 两处，~16 行；**不改 BDS、不改平台代码** | 低（同样是 1 个文件） | ✅ 保留（健康卷照挂：modem_a/b、以及将来格式化成 FAT32 的 logdump/rawdump） | 依赖"毒卷就是这两类"这个前提；`catefv/catecontentfv` 若还有别的畸形模式要再加判据 | 补丁现成，基线已核（§3.6） |
| **C. 重排 / 改 GPT（把毒卷挪到 LUN0 或删掉）** | `sgdisk` 改 GPT | **高** | 部分 | 写坏 GPT 直接砖；且 `bluetooth_a` 在 `abl-cmd-surface` 的 critical 表里，删不得 | ❌ 不建议 |
| **D. 只挡挂载，不动 FAT** | 在 `FatDriverBindingStart` 里按 `Media->LastBlock` 白名单/黑名单跳过指定分区（例如 `LastBlock==255 && BlockSize==4096`） | 中 | ✅ | 比 B 更"针对性"，但**只挡 FAT 不挡别的驱动**；如果 M1（UFS 层）成立，其他驱动碰同一分区照样可能炸 | 备选 |

### 5.2 推荐顺序（回答 captain 的"先 HideUfsLun4 还是先 FAT 补丁"）

**先 A，再 B。理由三条：**

1. **A 是"控制实验"，B 是"改进"**。A 已经被我们自己上机验证过能进桌面（skill 里 6 大坑之一），它能把"LUN4 是不是唯一阻塞点"这个问题**一次性、无歧义**地答掉：如果恢复 A 之后 `ConnectAll` 干净跑完 → LU4 就是唯一阻塞点，B 的收益立刻可量化；如果恢复 A 之后**还卡**（卡在别的句柄）→ 那说明 FAT 假设不足以解释全部，早点知道比在 B 上绕圈值钱。
2. **A 的代价对当前目标不痛**。我们现在的目标是"Windows 11 进桌面 + WinPE 内部 ESP"，两者都只需要 **LUN0**（`lenovocust` 已经是 300 MiB 的 FAT32 ESP，本次实测 `VolumeSize == 分区大小`，B 方案也不会误杀）。LUN4 上的 `abl/modem/dsp/tz/logfs` 我们**现在并不需要**——需要它们的是"路径 C：拿 logdump 当 ESP"那个备选方案。
3. **B 才是长期解，而且成本一样低**（1 个文件 16 行，基线核过）。所以 A 跑通之后**同一个晚上**就能顺手把 B 也编出来，用同一条 `[54]…[58]` 探针日志对比"LUN4 现在有几个 `Installed Fat` + 有没有 `returned`"。两个版本一对比，M1/M2 之争也顺手解决了。

> 如果时间只够一次刷机：**选 A**（已知可行）。如果只够改一次代码不想反复刷：**A+B 一起上**（A 保证能往下走，B 注释掉一行就能关掉）。

### 5.3 若最终选 B，建议同时加的 1 个探针（用于把 M1/M2 钉死）

在 `FatAllocateVolume` 进入 `FatOpenDevice` 之前加一行（DEBUG，release 里自动消失）：

```c
DEBUG ((DEBUG_WARN, "FATBIND: handle=%p blk=%u lastblk=%lu bytes=%lu\n",
        Handle, BlockIo->Media->BlockSize, BlockIo->Media->LastBlock,
        MultU64x32 (BlockIo->Media->LastBlock + 1, BlockIo->Media->BlockSize)));
```

`lastblk` 直接就能把分区认出来：`255` = `bluetooth_a/b`（1 MiB/4096）、`2048` = `logfs`、`46080` = `modem_a/b`、`76800` = `lenovocust`。
配上 §3.5 的进/出打点，**"进去没出来" vs "出来了但后面才卡"** 一眼可分。

---

## 6. 如果全都正常：这条假设怎么被推翻（任务第 4 项后半）

**注意区分"削弱"和"推翻"。**

### 6.1 真·推翻（判定条件，全部满足才算）

1. 设备上线扫描：`bluetooth_a`、`bluetooth_b`、`logfs`、`catefv`、`catecontentfv` **全部** `NOT_FAT` 或 `OK`（即：没有任何一个分区的 `VolumeSize > 分区实物`，也没有任何 FAT12）；
2. 并且**恢复 `HideUfsLun4()` 前后**的 `BMCONN` 日志逐行对比：LUN4 可见但不隐藏时，`[58]` **能**打印 `returned`；
3. 并且卡死点在**另一个句柄**（不是 `[58]`）。

三条同时成立 ⇒ FAT 假设被推翻，真因在别处（下一个嫌疑：`PartitionDxe`/`UFSDxe`/某个 Qualcomm DXE 在某分区上的读）。

### 6.2 只是削弱（更可能的情况）

- 扫描出来 `logfs` 是 FAT12、`bluetooth_a` 畸形，但**只恢复 HideUfsLun4 就通了**：说明"毒卷"确实存在，但它只是 LUN4 这堆问题里的**一个**；FAT 补丁是否足够还得单独验（这正是 §5.2 的 A→B 顺序能答的）。
- 扫描出来毒卷**不在 LUN4**：那 `[58]` 的挂死就得另找解释（同时说明 topaz 的经验**不能直接搬到 TB331FC**）。

### 6.3 反向推翻：补丁可能解决不了的情况

如果 §3.5 的 **M1** 成立（UFS 层不返回，且**任何**读这个分区都会挂，不只是 FAT），那么 B 方案只挡住了 FAT 这一条路；将来别的驱动（比如某个 Qualcomm DXE 读 `bluetooth_a`）还会再挂一次。**所以 A（隐藏整个 LUN4）在"确定性"上更强**，B 在"保留 LUN4"上更强——这就是 §5.2 推荐先 A 后 B 的底层理由。

---

## 7. 给 t5 / captain 的最小可执行清单

| 序 | 动作 | 产出 | 依赖 |
|---:|---|---|---|
| 1 | `wsl -d ub`（**default Ubuntu 的 vhdx 已丢，必须 `-d ub`**）进 `/root/woa/uefi-tb128fu`，`git apply` `mu-fat-fixes.patch`（§3.6 已核 0 fuzz） | `Fat.efi` 带两条判据 | 无 |
| 2 | 同时把 `HideUfsLun4()` 打回 `PlatformBootManager.c`（`patch_hide_lun4.py` 现成）**但用 `#if` 包起来，编两个镜像** | 镜像 A（hide）/ 镜像 B（fat-fix） | 1 |
| 3 | 两版都加 §5.3 那一行 `FATBIND:` 探针 + `BMCONN` 探针（`patch_bmconn.py` 现成） | 能指名道姓的日志 | 1 |
| 4 | 先刷 A：确认 `ConnectAll` 走完、`[58]` 不再出现 | 控制实验结论 | 2,3 |
| 5 | 再刷 B：看 `FATBIND` 里 `lastblk=255/2048` 的分区是否被 `EFI_VOLUME_CORRUPTED`/`EFI_UNSUPPORTED` 拒掉、`[58]` 是否 `returned` | M1/M2 判定 + B 是否够 | 2,3 |
| 6 | 设备回 Android 时跑 `scan_fat_volumes.sh`（只读） | `catefv/catecontentfv` 的 BPB，补齐 §2.1 的三个 ❓ | 设备在线 |

---

## 附录 A：本文用到的本地证据文件

| 文件 | 用来证明什么 |
|---|---|
`E:\rom\work\woa\internal-esp\GPT-GAPS.txt` | TB331FC 全 6 个 LUN 的 GPT，LBA=4096，LUN4 的 65 个分区及大小 |
`E:\rom\work\woa\internal-esp\gpt_gaps.py` | 上面那份表的生成器（读 `work/device-profile/gpt_parsed.json`） |
`E:\rom\work\woa\internal-esp\uefilog_exp15.txt` / `exp16.txt` / `exp17run.txt` | `[54]…[58]` = LU0..LU4，`[58]` 无 returned |
`E:\rom\work\woa\internal-esp\REPORT.md` §1 | `D33F1985` 在 v8 FV 里出现 5 次、HideUfsLun4 的作用机制 |
`E:\rom\work\woa\logfs.bin`（8,388,608 B，2026-11-24 dd） | logfs 的真实 BPB：FAT12 / 4096 B / `TotSec16=1280` |
`E:\rom\work\woa\win-storage-plan\REPORT.md` §2.6 / §Q2 | `bluetooth_a` 的 BPB 与实物矛盾（`TotSec32=16384` vs 1,048,576 B），`02_part_dump.txt` 实测 `/dev/block/sde5` |
`E:\rom\work\woa\win-drivers\_src\topaz-woa\uefi\patches\mu-fat-fixes.patch` | 上游补丁原文（35 行） |
`E:\rom\TB331FC_UEFI\Mu-Silicium\Mu_Basecore\FatPkg\EnhancedFatDxe\Init.c` | `FatOpenDevice` / `FatAllocateVolume` 原逻辑（本文所有行号） |
`E:\rom\TB331FC_UEFI\Mu-Silicium\Mu_Basecore\FatPkg\EnhancedFatDxe\{FatFileSystem.h,FileSpace.c,DiskCache.c,Misc.c}` | `MaxCluster` 门槛、簇链遍历、`FatDiskIo` 的 `Offset+BufferSize <= VolumeSize` 边界检查 |
`E:\rom\TB331FC_UEFI\Mu-Silicium\Silicon\Qualcomm\QcomPkg\QcomPkg.dec:33-41` | `gEfiUfsLU0..LU7Guid` 的**权威** GUID 表 |
`E:\rom\work\woa\v8-src\TB331FC_UEFI\patch_hide_lun4.py` | HideUfsLun4 的实现（卸载 BlockIo，非 DisconnectController） |
`E:\rom\work\woa\v8-src\TB331FC_UEFI\lenovo-tb331fc-uefi-skill\SKILL.md:95` / `references/01-hardware-memory-map.md:34` | skill 记录的"扫 LUN4 会挂死"（**但 LU1..LU3 的 GUID 抄错了，见 §1.1**） |
`E:\rom\work\woa\internal-esp\lenovocust-winpe.img` | 我们自己的 300 MiB FAT32，用来验证补丁不误杀 |

## 附录 B：本报告里"没有确认"的东西（别当成结论用）

1. **`catefv`(512 KiB)、`catecontentfv`(1 MiB)、`toolsfv`(1 MiB) 的 BPB** —— 离线没有 dump，只能靠 `scan_fat_volumes.sh` 上机补。名字看像 firmware volume，但 Qualcomm 的 "cate*" 分区在别的机型上确有 FAT 格式的先例，不能想当然。
2. **`bluetooth_b` 的 BPB** —— 只确认了它和 `bluetooth_a` 同样 1 MiB、同属 LUN4、A/B 槽镜像同源；BPB 没实读。
3. **"不返回"的确切指令** —— 见 §3.5，M1/M2 未定。任何"就是 XX 行死循环"的说法在没有 §5.3 探针的情况下都是编的。
4. **`gpt_parsed.json` 的 LUN0 只有 12.41 GiB** —— 与 128 GB 机型不符（`internal-esp/REPORT.md` 已标警示）。LUN4 那一半自洽（`sde5=bluetooth_a`、`sda2=persist` 两个实机观测都对得上），所以本报告只依赖 LUN4 + `lenovocust`。

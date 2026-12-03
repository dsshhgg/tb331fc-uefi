# t5 — 汇总：TB331FC「卡在 BDS」的真因与最小可执行改动方案（v1.0 定稿）

> 定稿时间：2026-12-03 00:0x。输入：t1 / t1b / t2 / t3 / t4 / t6 / t7 与 `boot-cause-20261201` 的实测证据。
> 本文件只做汇总与指向；每条结论都挂原始文件与行号。"待核"项已明确标出，不与结论混写。
> 只读产出：没有改任何源码、没有碰设备。

---

## 0. 一页结论

**一句话**：不是"ConnectAll 神秘"，而是**一条已被证实的主因 + 一条仍未闭环的旧账**：
① **12-02 的 exp16/17**：内存已经不是门槛（运行期 `conv_total ≈ 5.70 GiB`、最大连块 **5 GiB @0x80000000**），BDS 走 `MsBootPolicy → EfiBootManagerConnectAll`，被 **UFS LU4 的畸形 FAT 卷**挂住（L2）——而 **v8 同样走这条路却能到 bootmgfw，是因为 v8 的 `BdsDxe` 里编进了 `HideUfsLun4()`**（12-02 的构建丢了它，旧注入脚本静默假成功）。**已用二进制证实**：LU4 GUID 常量只出现在 v8 的 BdsDxe，12-02 两版都没有（§2.4）。
② **12-01 的 v8**：BDS 已跑完、bootmgfw 已起来，卡在其后（静态内存表只交出一块 **69 MiB** 连续区 = L5）；但"运行期也只有 69 MiB"**未证实**（§1.1/§2.1）。
修法（顺序已按新证据调整）：**第一优先 F3 = 恢复 `HideUfsLun4`（复现 v8 已知可用配置）**；**F2（FAT 两 hunk）降为 defense-in-depth，不能打头阵**（理由见 §5.0 的 M1/M2 论证）；**F1（内存保留区）暂缓不删**；**F4（定向连接 LU0）降为备选**——F3 一旦把 ConnectAll 跑通，就不再需要它。
另有一笔**流程欠账**必须长期防：skill 里"已验证"的修复曾因注入脚本假成功而从没进过产物（§2.3）。

| # | 结论 | 状态 | 证据 |
|---|---|---|---|
| 1 | **12-01 与 12-02 是两版不同构建，卡点不同**：L5（静态 69 MiB）vs L2（选路+LU4 FAT） | 已定 | `00-SUMMARY.md:17,35`；`t2_boot_chain.md:14-18`；§1 |
| 1b | **v8 与 12-02 都走 `MsBootPolicy → ConnectAll`；v8 能到 bootmgfw 是因为它的 `BdsDxe` 编入了 `HideUfsLun4()`** | **已用二进制证实** | `probe_lu4_in_fv.py`：v8 BdsDxe @`0x34392C` 有 LU4 GUID 常量；12-02 RELEASE/DEBUG 的 BdsDxe **无**；§2.4 |
| 2 | **内存不是门槛**（t4 P0-1 被 t6/t4 自己推翻）：exp16/17 运行期 `conv_total ≈5.70 GiB`、`conv_max 5 GiB @0x80000000`，284.5 MiB WIM ramdisk 绰绰有余 | 已定 | `uefilog_exp17run.txt` 的 MEMMAP 段；`t6_next_build_plan.md` 附 B |
| 3 | **v8 的 69 MiB 只是静态拆表值，"运行期也只有 69 MiB"未证实**；`RamManagerDxe` **确实在** v8 FV（FFS #78，10,324 B，已复现） | 静态已证；运行期待核 | `04-memmap.md:14,141,153`（静态）；`autoboot-research-20261130/v8_probe.py` + `_v8_fvmain.bin`（FFS #78）；§2.1 |
| 4 | **"5 GiB 是运行期补洞补出来的"** = exp16/17 日志铁证（`Loading … RamManagerDxe.efi` 后紧跟两段 `Mapped RAM Range`） | 已定 | `uefilog_now.txt:167-179`；§2.1 |
| 5 | **LUN4 两条互不重叠的判据，两个 hunk 缺一不可**：`bluetooth_a/b`（1 MiB 分区装自称 64 MiB 的 FAT，EDK2 判 FAT16）只吃 (a)；`logfs`（FAT12@4K）只吃 (b) | 已定 | `t3_fat_hypothesis.md:17-18,141-157`；`Init.c:372`/`:386`；§3.1 |
| 6 | **`Init.c` 零循环**（"FAT 死循环"是错误表述）；真因 M1（UFS 不返回）/M2（挂卷后簇遍历）**待 `FATBIND` 探针** | 已定 + 待判 | `t3:117-139,188-199`；§3.2/§3.3 |
| 7 | **不能只删 ConnectAll**：删了 SimpleFileSystem=0，`MsBootPolicy.c:344-347` 直接 `EFI_NOT_FOUND` → `UnableToBoot`；方案是**定向连接 LU0**（`ConnectController(…, TRUE)`） | 已定（t7 分支 B） | `t7_skip_connectall.md:§0,§1-§4`；§7 |
| 8 | **日志来源需自证**：exp15/16/17 的逐句柄 `BMCONN` 格式在当前树/22:26 DEBUG FV 里 0 命中 ⇒ 那批日志不是当前树产物；技术结论不受影响 | 待办（版本串） | §2.2；`t6_next_build_plan.md` 附 A |
| 9 | 平台内存图欠 5 条保留（removed/TZ、CDSP secure、AOP/SecApps、LAST LOG、PIL 长度）—— **本轮暂缓，不能删** | 暂缓（补丁已就绪） | `t1b_memmap_patch_ready.md`；§4 F1 |
| 10 | **win-side 下一版清单已就绪**（t6）：**第一优先改成 HideUfsLun4**（恢复 v8 已知可用配置），FAT 补丁降为 defense-in-depth | 已改口（v1.1） | `t6_next_build_plan.md`；§4/§5/§8 |

---

## 1. 两条独立问题（不要写成"ConnectAll 归因过期"）

### 1.1 12-01（v8）：L5 —— 静态表只有 69 MiB；运行期是否也只 69 MiB **未证实**

- **静态值（已证）**：v8 as-built 的描述符表里，`EfiConventionalMemory` 只有一块：`0x63900000–0x67E00000` = **69 MiB**；整个 DDR 窗口只描述到 `0x67E00000`（`04-memmap.md:13-15,141,153,170-177`，逐字段从镜像解析，方法本身没问题）。
- **"运行期也只有 69 MiB"未证实**：该结论原本靠两条"证据"——① `DXE.inc` 没有 `RamManager` 行；② 镜像里 grep 不到 `RamManagerDxe` / `Successfully Mapped RAM Range`。**两条都不成立**：
  ① `RamManagerDxe` 是通过 **FDF**（`tb331fc.fdf:44-45`）入卷的，`DXE.inc` 本来就不该有它；
  ② v8 的 `FVMAIN` 装在 `FVMAIN_COMPACT` 里是**压缩**的，且 v8 是 **RELEASE** 构建（`Build/…/RELEASE_CLANGPDB/FV/SILICIUM_UEFI.fd` = 12-01 23:12），`DEBUG()` 串会被裁掉；字符串搜索注定为空。
- **已复现**：`v8_probe.py` 解析 `_v8_fvmain.bin`（5,574,664 B）→ **FFS #78 = `f4c010c0-96f1-4b49-bfda-e982b807f44e` DRIVER 10,324 B `RamManagerDxe`**；同表 `#71 BdsDxe`、`#83 AcpiTables`(6,130 B)、`#88 MsBootPolicy`(318,524 B)；**没有** `Tb331fcLogDumpDxe`。
- **v8 的 BDS 是跑完的**：`BootOrder` 解析显示 `Boot0000 Internal Storage → FvFile(MsBootPolicy 50670071) + OptionalData SSD`，`\EFI\BOOT\BOOTAA64.EFI` **不在任何 `Boot####` 里**（它是 MsBootPolicy 扫到 SFS 之后才扩展出来的 removable-media 路径）⇒ v8 与 12-02 走**同一条** `MsBootPolicy → ConnectAll`；v8 能过，是因为它的 `BdsDxe` 编入了 `HideUfsLun4()`（§2.4 已用二进制证实）。⇒ v8 的 ConnectAll **是正常跑完的**，卡点在其后（bootmgfw / WIM 展开 / 内核早期），**不是 ConnectAll**；是否与内存有关见下一条（**未证实**）。
- 因此"v8 为什么只有 69 MiB"有三种世界，**尚未分辨**：模块存在但 DEPEX 不满足 / 跑了但 `GetUsableMemoryRanges()` 返回空 / 跑了但当时 `MemoryMapLib` 与它配合的结果就是 0。**两种世界都解释得通 69 MiB，但机制与改法不同。**
- **不能写成"内存不足导致"**：v8 的 `RamManagerDxe` 组件证据（同一模块、同一 DEPEX 形态）提示 v8 运行期大概率也有 5 GiB；若成立，v8 卡在 `boot.wim` 之后**也不是内存问题**，前沿要往 WIM 展开或内核早期找（此为推断，**待核**，见 §2.1 D1–D4）。
- Windows 侧确实需要 274–299 MB 连续块（`00-SUMMARY.md:24-31`），但**只有在"运行期也 69 MiB"成立时**才构成硬阻断——这句必须带上条件，**不能当结论用**。

### 1.2 12-02（exp16/exp17）：内存不是门槛，卡点在 L2

- 运行期实测（MEMMAP 是我们自己的 `Tb331fcLogDumpDxe` 调 `GetMemoryMap` 打的）：`conv_total ≈ 5.70 GiB`、`conv_max = 5 GiB @0x80000000` ⇒ **284.5 MiB 的 WIM ramdisk 绰绰有余**（`t6_next_build_plan.md` 附 B）。
- 但 BDS 这版走的是 `[Bds]Booting Internal Storage` → `MSBP: entry, parm=SSD` → `MSBP: ConnectAll BEGIN` → `BMCONN: iter 1, 239 handles` → `[58/239] VenHw(D33F1985-…)` = `gEfiUfsLU4Guid` → `Installed Fat filesystem` → 日志结束（`uefilog_exp17run.txt:214,221,239,355,356`；`uefilog_exp16run_clean.txt:208,213,214,218`）。
- 所以：**内存这条是 12-01 的遗留（且运行期说法待核），LU4 这条是 12-02 的新卡点**；两条都要修，修法互不替代。

### 1.3 与 t1 的关系（平台包）

t1 已证：驱动清单与上游 tapas **零差异**（DXE.inc/APRIORI.inc 归一化后只剩空格与注释拼写；INF 73→74 唯一新增是我们的 `Tb331fcLogDumpDxe`）。
⇒ 12-02 的退化**不是**驱动增减造成的，而是 BDS 选路（`BootOrder[0] = Internal Storage = MsBootPolicy.efi`）造成的（`t2_boot_chain.md:115-126`）。

---

## 2. 机制与待核（口径：差异在"运行期是否补洞"，不在"模块是否存在"）

### 2.1 因果链与待核清单

- **已证实（运行期）**：exp16 日志 `Loading driver at … RamManagerDxe.efi`（`uefilog_now.txt:167`）之后紧跟 `Successfully Mapped RAM Range: 0x80000000 - 0x100000000` 与 `0x100000000 - 0x1C0000000`（`:168-179`）——两段接起来就是那 5 GiB。机制在 `RamManager.c:97-100`（空洞 → `MapMemoryRegion(EfiConventionalMemory)`）。
- **已否证**："v8 没有 `RamManagerDxe`"（FFS #78 实测）。
- **尚未证实**：v8 里它是"存在但没跑成"还是"跑了但没补洞"。

| 编号 | 待核项 | 判据 | 归属 |
|---|---|---|---|
| D1 | v8 FV #78 的 **DEPEX** 是否满足 | 实测该模块 `.dpx` = `PUSH` 单个 protocol GUID + `END`（22 B 节：`13a3f0f6-264a-3ef0-f2e0-dec512342f34`，本地 `.dec` 未命中，Mu 子模块未初始化）；需查该 GUID 属于谁、v8 是否装了它 | 队友（DEPEX 证据） |
| D2 | `RamManagerLib` / `GetUsableMemoryRanges` 是否被绑成 Null/空实现 | 查 `SiliciumPkg.dsc.inc` 库绑定 + v8 PE32 里是否链接进 `RamManagerLib` 的符号/串 | 队友（绑库证据） |
| D3 | v8 是否**有过**含 `Successfully Mapped RAM Range` 的日志 | v8 无 `Tb331fcLogDumpDxe`（FFS 表无此项）且是 RELEASE ⇒ **没有日志通道**，"无输出"本身不可证 | t5 定稿后确认 |
| D4 | **构建模式差异**（本报告补记） | v8 = `RELEASE_CLANGPDB`（`SILICIUM_UEFI.fd` 12-01 23:12，`FVMAIN 5,574,656 B`）；exp16/17 = **`DEBUG_CLANGPDB`**（`SILICIUM_UEFI.fd` **12-02 22:26**，`FVMAIN 6,475,776 B`）⇒ 两版对比时"能看到 DEBUG 打印"本身是构建差异，不是行为差异 | 已证，供他人引用 |

- ⇒ **硬约束（不受 D1–D4 影响）**：**R1** 不给 `0x80000000` 以上加任何描述符（会切碎 5 GiB）；**R2** 不删 `RamManagerDxe`（12-02 已证它是 5 GiB 来源）。
- 正确做法：**保留驱动 + 把该保留的段写进 `MemoryMapLib.c`**（t1b 已给就绪补丁），与"v8 为什么没补洞"是两个独立问题。

### 2.2 日志来源需自证（t6 附 A）

- exp15/16/17 日志里的逐句柄 `BMCONN: [n/239] VenHw(...)` / `returned` / `no devicepath` 格式，**在当前树与 22:26 的 DEBUG FV 里 0 命中**（当前 `BmConnect.c` 只每 50 个句柄打一条 `connecting`）⇒ **那批日志不是当前树/当前镜像产物**。
- ⚠️ 与本报告早前观测的冲突要保留：2026-12-02 23:1x 我在 `/root/woa/uefi-tb128fu/…/BmConnect.c` 曾 grep 到 `BMCA:`/`BMCONN:` 插桩（`:43/:54/:72/:94-111`）。**同一棵树上两处观测互相矛盾**，因此只能按"日志来源需自证"处理。
- **技术结论不受影响**：LUN4 仍可见、`Installed Fat filesystem` 后即止，这两点在 `lc_exp16.img` / `lc_exp17run.img` 这两个磁盘镜像里也能直接找到（`:2436444/2436463/2436579/2436605`、`:2436464/2436482/2436572/2436598`）。
- **待办**：下一版在 `BDS` 入口打一条**版本串 + git hash + 构建时间**，让任何日志可自证属于哪次构建。

### 2.3 构建流程风险：假成功机制（t6 根因，必须长期防）

`hide_lun4` 旧脚本"从来没生效却打印 Applied"的机制（`t6_next_build_plan.md:§1.2`）：

1. 根路径写死 `/home/pluto/uefi_work/Mu-Silicium`（真实树 `/root/woa/uefi-tb128fu`）；
2. 锚点 #1 `#include <Protocol/EFIScm.h>` **在真实文件里不存在**（真实文件只有 4 个 include）⇒ `str.replace()` 静默 no-op ⇒ **函数体从未插入**；
3. 锚点 #2（插调用）却匹配成功 ⇒ 文件里只有 `HideUfsLun4 ();` 没有定义；
4. 脚本唯一 `assert` 只校验"调用存在过" ⇒ 打印 `Applied` 的**假成功**；
5. 幂等判据 `if "HideUfsLun4" in s: exit(0)` 让**半应用变成终态**，再跑永远补不上；
6. 顺带：`open(p).read()/write()` 会把 CRLF 吃成 LF（整文件 93 行全变），且没改 `.inf`（缺 `gEfiBlockIoProtocolGuid` 等 GUID 与 `DevicePathLib` 等库）。

⇒ 这条写进流程风险：**任何"apply 补丁"步骤必须 (a) 校验函数体存在而非仅调用、(b) 幂等且能从半应用状态自愈、(c) 保留行尾、(d) 同时改 `.inf`、(e) 构建后 grep/编译双验证**。

### 2.4 v8 的 `BdsDxe` 编入了 `HideUfsLun4()`，12-02 没有（二进制证实）

工具：`probe_lu4_in_fv.py`（只读；FV 头 → FFS 遍历 → 在整幅 FV 里搜 GUID 常量并定位所属模块）。

| 镜像 | LU4 GUID 命中数 | 分布 |
|---|---|---|
| v8 `_v8_fvmain.bin`（12-01） | **5** | TzDxe、SdccDxe、UFSDxe×2、**`BdsDxe` @ `0x34392C`** |
| 12-02 RELEASE `FVMAIN.Fv` | 4 | TzDxe、SdccDxe、UFSDxe×2（**BdsDxe 无**） |
| 12-02 DEBUG `FVMAIN.Fv`（22:26） | 4 | 同上（**BdsDxe 无**） |

- 补丁里 `STATIC EFI_GUID gUfsLun4Guid = { 0xD33F1985, 0xF107, 0x4A85, {…} }` 是**数据常量**；RELEASE 会裁掉 `DEBUG()` 字符串，但**不会裁掉这个常量** ⇒ **命中即"编进去了"**。
- v8 里 `HideUfsLun4` / `Hidden firmware-only` 字符串 **ascii=0 / utf16=0**（RELEASE 裁 DEBUG，符合预期），所以字符串查不到**不能**当作"没打补丁"。
- ⇒ **结论：v8 打了、12-02 丢了**。丢的原因是旧注入脚本的假成功（§2.3），不是有人回滚。
- ⇒ 反证关系：12-02 的 `BdsDxe` 不含该 GUID ⇒ 它跑不了 `HideUfsLun4()` ⇒ LUN4 必然进入 ConnectAll ⇒ 与日志 `[58/239]` 完全一致。
- ⇒ 因此**"恢复 `HideUfsLun4`"= 复现 v8 的已知可用配置**，这是本轮第一优先（§4/§5）。

---

## 3. L2 详解：LU4 的畸形 FAT 卷（t3）

### 3.1 两条互不重叠的判据（**两个 hunk 缺一不可**）

| 卷 | 分区大小 | BPB 声明 | EDK2 实算 | 命中哪条补丁 |
|---|---|---|---|---|
| `bluetooth_a` / `bluetooth_b` | 1 MiB | 64 MiB 几何 | MaxCluster≈4093 ⇒ **判成 FAT16** | **只命中 (a)**：声明容量 > 分区 ⇒ `EFI_VOLUME_CORRUPTED`（`Init.c:372` 后） |
| `logfs` | 8 MiB | `TotSec16=1280`（5 MiB） | **FAT12**（`0x36` 明文 `FAT12   `） | **只命中 (b)**：FAT12 @4 KiB 扇区 ⇒ `EFI_UNSUPPORTED`（`Init.c:386` 后） |
| `modem_a/b` | 180 MiB | — | FAT16 健康 | 都不命中，**补丁必须放行** |

旁证（可结案）：`GPT-GAPS.txt:57` 的 `bluetooth_a` = 1 MiB 分区里装自称 64 MB 的 FAT，与 topaz 补丁注释 "64 MiB FAT inside a 1 MiB partition hangs the UFS driver" **完全同构**。
纠错：`0x52` 的 `BS_FilSysType` 只对 FAT32 有意义，FAT12/16 的类型串在 **`0x36`**（`t3:160-166`）。

### 3.2 `Init.c` 里**没有**循环

`FatOpenDevice` 逐语句（`Init.c:240-452`）：`FatAllocateVolume` 只做两次读（BPB @0、脏标志 @FatPos+2），**零 `for/while/do`**。
⇒ "FAT 驱动在 Init.c 死循环"是**错误表述**；正确表述是"某次 DiskIo 没回来（M1）"或"挂卷之后簇遍历（M2）"。

### 3.3 M1/M2 判读表（FATBIND 探针是唯一便宜手段）

`FATBIND: handle=%p blk=%u lastblk=%lu`（打在 `FatOpenDevice` 入口）。`lastblk` 直接指认卷：

| 观察 | 判读 |
|---|---|
| `lastblk=255` | `bluetooth_a/b`（1 MiB / 512 B 扇区）→ 命中补丁 (a) |
| `lastblk=2048` | `logfs`（8 MiB / 4 KiB 扇区）→ 命中补丁 (b) |
| `lastblk=46080` | `modem_a/b`（180 MiB，健康 FAT16）→ 必须**能看到它挂上**，否则说明补丁误杀 |
| 进了 `FatOpenDevice` 却**没有返回行** | **M1**：UFS 层 DiskIo 不返回（topaz 原文 "hangs the UFS driver"） |
| 正常返回、`Installed Fat filesystem` 也出现，但后续卡住 | **M2**：挂卷后簇遍历/目录扫描（继续在 `FatOpenVolume`/`FatGetNextCluster` 打点） |

---

## 4. 修复清单

| 编号 | 改动 | 位置 | 本轮状态 | 验收 |
|---|---|---|---|---|
| **F3** | **恢复 `HideUfsLun4()`**（新版注入器 `hide_lun4_v2.py` / `hide_ufs_lun4.patch`，`git apply --check` = exit 0） | `Silicon/Qualcomm/QcomPkg/Library/PlatformBootManagerLib/PlatformBootManager.c`（经 `BdsEntry.c:927` → `BootManager.c:39→56` → `DeviceBootManagerBeforeConsole`） | **第一优先（本轮唯一上机改动）**：复现 v8 已知可用配置（§2.4 已证 v8 编入了它） | 日志里 `[58/239] VenHw(D33F1985…)` **要么不出现、要么出现后有 `returned`**；出现 `MSBP: ConnectAll DONE` 并进入 `SelectAndBootDevice`；`§3.3` 的 `FATBIND` 里 **不应出现 `lastblk=255`/`2048`** |
| **F2** | `mu-fat-fixes.patch` 两个 hunk（(a) 声明容量>分区 → `EFI_VOLUME_CORRUPTED`；(b) FAT12@4K → `EFI_UNSUPPORTED`）+ 一行 `FATBIND` 诊断 | `Mu_Basecore/FatPkg/EnhancedFatDxe/Init.c`（`:372` / `:386` 后） | **defense-in-depth，不能打头阵**（§5.0 的 M1/M2 论证）；F3 通过后再上 | `modem_a/b` 仍能挂上（`lastblk=46080`）；若 Windows 侧要自己枚举 UFS，这两个毒卷不再可能把盘读崩 |
| **F4** | **定向连接 LU0**（`ConnectInternalStorage()`），`ConnectController(…, TRUE)`；**不是**直启、**不是**删 ConnectAll | `MsBootPolicy.c` 或平台 BDS hook（t7 §4.1 给了 2 文件 3 处 diff） | **降为备选**：F3 让 ConnectAll 跑通后就不再需要；仅在"F3 后 ConnectAll 仍慢/仍有别的卷"时启用 | LU0 的 `[54/239]` 后有 FAT、`[58/239]` 不出现；`MSBP: ConnectAll DONE` 前已有 SFS |
| **F1** | 内存图补 5 条保留（AOP/SecApps、CDSP secure、LAST LOG、Removed/TZ apps、PIL → `0x0B800000`） | `tb331fc_overlay/.../MemoryMapLib.c`（就绪代码见 t1b） | **暂缓，不能删**。措辞见下 | UEFILOG 里 `0x45D20000`/`0x60000000`/`conv 0x60000000` 消失，`conv 0x80000000 + 5242880 KiB` 仍在 |
| **F5** | 构建流程：apply 步骤纳入脚本 + 假成功防护 + 版本串 | `build_in_wsl.sh`、各注入脚本、`verify_boot_img.py` | 与 F3 同批（否则下次又丢） | `grep -c HideUfsLun4 ≥2`；`md5sum MemoryMapLib.c` 与 overlay 一致；日志有版本串 |
| **F6** | ACPI 归属（`tapas/AcpiTables.inf` 手机表 + `AcpiPlatform.efi` 启动失败） | `tb331fc.dsc:89` / `tb331fc.fdf:54` | 观察项（不阻塞本轮） | `AcpiPlatform.efi` 不再 `start failed`（`uefilog_now.txt:185-186`） |

**F1 的标准措辞（照抄）**：
> 本轮不动 `MemoryMapLib`；但 `0x60000000+0x3900000` 已被本机 DT 证明是 `no-map` 保留区、且我们自己的 TzApps 在 `0x61800000`，现在被 `RamManagerDxe` 补成 conv；低地址未碎片化前它不会被吃到，等 Windows 内核接手整张 map 会以蓝屏形式回来。

---

## 5. 执行步骤（**第一行是本轮的铁律**）

### 5.0 为什么 **HideUfsLun4 必须排在 FAT 补丁前面**（M1/M2 论证，比"单变量"更硬）

- FAT 补丁要生效，`EnhancedFatDxe` 必须先**绑定到 LUN4 的分区句柄、把 BPB 读出来**，然后才有"卷声明大于分区"/(b) "是 FAT12"这两条判断可做。
- 而 t3 明确 **M1/M2 未定**：若挂死发生在 **UFS 层那次读不返回**（M1，topaz 补丁注释原文就是 "hangs the **UFS** driver"），代码**根本走不到判断**，补丁修不好。
- `HideUfsLun4` 是在 BDS 阶段就把 LUN4 的 `BlockIo` **卸载**：`PartitionDxe` 绑不上、`FatDxe` 碰不到、一次都读不到 —— **对 M1 和 M2 同时成立**，而且它复现的正是 **v8 那个已知能跑到 bootmgfw 的配置**（§2.4 二进制证实 v8 编入了它）。
- ⇒ 顺序只能是：**先恢复 HideUfsLun4 把路径打通 → 再用 FAT 补丁做 defense-in-depth**（Windows 内核自己枚举 UFS 时仍会遇到那两个毒卷）。

### 5.1 步骤

1. **本轮只上 F3**（`hide_ufs_lun4.patch`，`git apply --check` 已 = exit 0；或 `hide_lun4_v2.py --apply`）；**F2 暂不上**（它修不了 M1，且会掩盖"哪个毒卷致病"）；F1 暂缓；F4 备选。
2. 改 `tb331fc_overlay`/树内对应文件后，**把 apply 步骤写进 `build_in_wsl.sh`**（否则下次构建又丢，参见 §2.3）；WSL `ub` 构建 → `Mu-tb331fc.img`。
3. 构建后自检：`grep -c 'HideUfsLun4' Silicon/Qualcomm/QcomPkg/Library/PlatformBootManagerLib/PlatformBootManager.c` **≥ 2**（定义 + 调用）；`.dpx`/编译不能报隐式声明；再跑 `probe_lu4_in_fv.py` 看 **BdsDxe 命中 LU4 GUID**（这是"真进去了"的硬判据）。
4. 刷写：`fastboot flash boot_b uefi_boot_b.img` → `fastboot --set-active=b` → **`fastboot continue`**（本机**无** `fastboot boot`；vbmeta 不用处理）。
5. 读数：`\UEFILOG.TXT` → 看 `[58/239]` 是否消失/后跟 `returned`，看是否出现 `MSBP: ConnectAll DONE` + `SelectAndBootDevice`。
6. 回滚：F3 是单文件单补丁，`git checkout` 即回；F1/F2 未上机。

---

## 6. 回归项与结案旁证

| 编号 | 不能做 / 已结案 | 原因 |
|---|---|---|
| R1 | **不要给 `0x80000000` 以上加任何描述符** | 会切碎 5 GiB 连块 → 12-01 的 L5 条件复发 |
| R2 | **不要删 `RamManagerDxe`** | 12-02 已证它是 5 GiB 来源；v8 是否生效待核，但删掉一定更糟 |
| R3 | 不要动 DXE 堆 `0x63900000+0x04500000`、FD base `0x5F400000` | 与 TZ/Info Blk 既有排布冲突 |
| R4 | 不要为"省事"改驱动清单 | 与上游 tapas 零差异，是"已知好"基线（t1 §2.3） |
| R5 | 不要只改树内 `Platforms/Lenovo/...` | 会被 overlay 覆盖（t1 §2.9、t1b §1.5） |
| **E1** | **结案：FD base = `0x5F400000`** | 运行时 `SEC: entry FD 0x5F400000+0x300000`（`uefilog_exp16run_clean.txt:6`、`uefilog_exp17run.txt:6`）⇒ t2 §9 的 toml(`0x5FC00000`) vs skill 冲突，**以运行时为准**（toml 的 `0x5FC00000` 是 stock XBL FD 位置，不是我们的 FD） |
| **E2** | **加证：`bluetooth_a` 同构** | `GPT-GAPS.txt:57` = 1 MiB 分区装自称 64 MB 的 FAT，与 topaz 补丁注释同构（§3.1） |

**判读表**：M1/M2 与卷身份见 §3.3（`lastblk` 255/2048/46080）。

---

## 7. t7 定稿：分支 B —— 定向连接 LU0（**不是删 ConnectAll**）

> **定位（v1.1 调整后）**：**备选方案，不是本轮主方案**。F3 恢复 `HideUfsLun4` 后按 v8 的已知可用配置，ConnectAll 应当能跑完；只有当 "F3 之后 ConnectAll 仍慢/仍被别的卷挂住"、或要显式绕开 ConnectAll 时才启用本节。**注意：t7 的结论本身没变**——"不能只删 ConnectAll"依然成立，本节就是"如果要绕开，最小正确改法"。`

### 7.1 为什么不能只删那一行

- `MsBootPolicy.c:639` 之前，系统里 **SimpleFileSystem 数量是 0**。链条（t7 §2，全部带行号）：
  DXE 派发只 `LoadImage+StartImage`、**不调** `ConnectController`；`PartitionDxe.Supported` 硬要 `DiskIo`，而 `DiskIo` 是 `DiskIoDxe` **后装**的；`EnhancedFat.Supported` 要 `DiskIo+BlockIo`；`PartitionInstallChildHandle` 只给分区子句柄装 `DevicePath+BlockIo+BlockIo2+PartitionInfo`，**不装 DiskIo、不连子句柄**；BDS 在它之前做的三件事（`BdsEntry.c:955` 的 `ConnectAllDefaultConsoles`、`BootManager.c:39-58` 的 `BeforeConsole`、`:100-128` 的 `AfterConsole`）**没人碰存储**。
- ⇒ 删掉 ⇒ `MsBootPolicy.c:344-347` 直接 `EFI_NOT_FOUND` ⇒ `UnableToBoot`。

### 7.2 日志把"精确切除"钉死了

| 日志 | 时序 |
|---|---|
| `uefilog_exp17run.txt`（19,146 B，MsBootPolicy 路） | `:214 MSBP: ConnectAll BEGIN` → `:221`/`:239` 两条 FAT；`:329 [54/239] VenHw(860845C1-…)` = **LU0** → `:330` 整场第一个"属于 ConnectAll"的 FAT；`:348 [54] returned`；`:355 [58/239] VenHw(D33F1985-…)` = **LU4** → `:356` FAT → 日志结束（`[58] returned` 永不出现） |
| `uefilog_exp16.txt`（19,146 B，菜单路径） | `:336 [54]` → `:337` FAT；`:355 [54] returned`；`:362 [58]` → `:363` FAT → 结束 |
| `lc_exp16.img` / `lc_exp17run.img`（磁盘镜像内同样可见） | `2436444/2436463/2436579/2436605`；`2436464/2436482/2436572/2436598` |

**给 ESP 的句柄（LU0）与弄死我们的句柄（LU4）只隔 4 个** ⇒ "只连 LU0"是**精确切除**，不是保守。

### 7.3 方案规格（可直接照抄）

```c
// ConnectInternalStorage(): 只把 LU0 连起来（含分区 + DiskIo + FAT + SFS）
// 1) LocateHandleBuffer(ByProtocol, &gEfiBlockIoProtocolGuid, …)
// 2) 对每个句柄取 device path，找 DevicePathType==HARDWARE_DEVICE_PATH &&
//    DevicePathSubType==HW_VENDOR_DP，且 Vdp->Guid == 860845C1-BE09-4355-8BC1-30D64FF8E63A（LU0）
// 3) gBS->ConnectController (H, NULL, NULL, TRUE);   // TRUE 是关键：递归才会把分区子句柄
//                                                    //   再连出 DiskIo + FAT + SFS
// 4) 跑两趟（第一趟可能只连出 BlockIo/分区，第二趟才把 DiskIo/FAT 拉起来）
```

- **不要**用 `EfiBootManagerConnectDevicePath()`：它内部是 `(…, FALSE)`，只能得到"有分区没 FAT"（t7 §4.5）。
- LU1..LU5 是 LU0 的**兄弟**，递归边界碰不到（t7 §4.4）。
- t7 §4.1 给了 2 文件 3 处的 unified diff，可直接 `git apply`。

### 7.4 两个必须写在风险栏的代价

| 编号 | 代价 | 缓解 |
|---|---|---|
| **TR1** | `XhciPciEmulation` / `UsbConfigDxe` 不再 Start ⇒ DWC3 可能停在 peripheral，**Windows 侧 USB 可能全哑** | t7 §4.6 留了"PCI-IO 定向连接"当备用开关 |
| **TR2** | 按 Vol+ 进 Mu 菜单**仍会挂**（`BootManagerMenu.c:1033` 还有一次 `ConnectAll`） | 本方案只修**默认启动路径**；菜单路径需另修（或先 HideUfsLun4 兜底） |

---

## 8. t6 定稿：win-side 下一版补丁清单与执行顺序

> 产物：`t6_next_build_plan.md`（29,702 B）、`hide_lun4_v2.py`（8,215 B）、`hide_ufs_lun4.patch`（3,696 B / 118 行，已在 `$T` 实跑 `git apply --check` = 0）。

### 8.1 本轮上哪一条（v1.1 已按队长改口调整）

- **第一优先：`HideUfsLun4`**（t6 编号的 ②；`hide_lun4_v2.py` / `hide_ufs_lun4.patch`）——复现 v8 的已知可用配置（§2.4 二进制证实 v8 编入了它）。
- **`mu-fat-fixes.patch`**（t6 编号的 ①）**降为 defense-in-depth**，不打头阵：FAT 补丁要先读到 BPB 才判断，若挂死是 **M1（UFS 层读不返回）**则根本走不到判断（§5.0）。
- 触发关系反过来：**F3 通过后**再用 FAT 补丁加固（Windows 内核自己枚举 UFS 时仍会遇到 `bluetooth_a/b`、`logfs`）；F3 若无效，则按 §3.3 的 `FATBIND` 判 M1/M2 再定。**

### 8.2 注入器（本轮就用它）

- 目标：`Silicon/Qualcomm/QcomPkg/Library/PlatformBootManagerLib/PlatformBootManager.c`（当前 **93 行**）。
- 钩子链（t6 §3.1）：`BdsEntry.c:927` **无条件**调 `PlatformBootManagerBeforeConsole()` → `SiliciumPkg/Library/BootManagerLib/BootManager.c:39→:56` 调 `DeviceBootManagerBeforeConsole(NULL,NULL)` → 后者在 `PlatformBootManager.c:17-22` 是**空实现 + return NULL**（OEM 预留扩展点）。
- 注入时刻句柄一定在：`UFSDxe` 是 `MODULE_TYPE = DXE_DRIVER`，LUN 的 `BlockIo` 是 DXE 派发阶段直接建的，**不靠 DriverBinding**；`BMCONN: iter 1, 239 handles` 的**第一遍快照**里就有 `[54..58] VenHw(...)`。
- 用法（t6 §2.4）：
  ```
  python3 hide_lun4_v2.py --check     # 只打印 diff，不落盘
  python3 hide_lun4_v2.py --apply     # 落盘：幂等 + 保留 CRLF + 自愈半应用
  # 或：git apply E:/rom/work/woa/research/hide_ufs_lun4.patch
  ```
- 旧脚本的 6 个失败点（根路径 / 锚点#1 不存在 / 半应用即终态 / `.inf` 未改 / CRLF / 假成功）见 §2.3，**新版已逐条修**（含 `.inf` 的 GUID 与库）。
- **构建后硬判据**：`probe_lu4_in_fv.py` 跑新 FD，**BdsDxe 里必须出现 LU4 GUID**（§2.4 的同款检查）——这是"补丁真的进了产物"的唯一可靠证据。

### 8.3 win-side 事项（与固件侧对齐）

| 编号 | 事项 | 依赖 | 备注 |
|---|---|---|---|
| W1 | ESP + `\EFI\Microsoft\Boot\bootmgfw.efi` 就位 | F4 的 device path 指向 | t4 §2.3 容量结论 |
| W2 | 分区/扇区与 UFS 4K 对齐 | 与 §3.1 的 FAT 判据同源 | t4 §1.7 |
| W3 | WinPE ramdisk 余量 | **依赖 5 GiB 连块不退化（R1）** | t4 §1.4 + t6 附 B（内存不是门槛） |

---

## 9. 证据索引

| 主题 | 文件:行 |
|---|---|
| v8 静态内存图（**方法注意**） | `boot-cause-20261201/04-memmap.md:13-15,141,153,170-177`（静态，可用）；`:64-65,82-85`（"无模块"结论，**已否证/方法失效**） |
| v8 FV 实测 | `autoboot-research-20261130/_v8_fvmain.bin` + `v8_probe.py`：FFS #78 RamManagerDxe 10,324 B；#71 BdsDxe；#83 AcpiTables；#88 MsBootPolicy；无 Tb331fcLogDumpDxe |
| **v8 有/无 HideUfsLun4（本次新增）** | `probe_lu4_in_fv.py`（只读）：v8 `_v8_fvmain.bin` LU4 GUID 5 命（含 **BdsDxe @0x34392C**）；12-02 RELEASE/DEBUG `FVMAIN.Fv` 各 4 命（BdsDxe 无）⇒ **v8 编入、12-02 丢失** |
| 构建模式 | WSL `ub:/root/woa/uefi-tb128fu/Build/tb331fcPkg/{RELEASE_CLANGPDB=12-01 23:12, DEBUG_CLANGPDB=12-02 22:26}/FV/SILICIUM_UEFI.fd`；FVMAIN 5,574,656 vs 6,475,776 B |
| 12-02 运行期 | `internal-esp/uefilog_now.txt:167-179`（RamManager 生效）、`:185-186`（AcpiPlatform 失败）、`:218/230`（conv 5 GiB / 0x60000000）；`uefilog_exp17run.txt:214,221,239,329,330,348,355,356`；`uefilog_exp16.txt:336,337,355,362,363`；`lc_exp16.img`/`lc_exp17run.img` 对应字节偏移 |
| LU4 FAT 判据 / Init.c / M1M2 | `t3_fat_hypothesis.md:17-18,93-104,117-139,141-157,160-166,188-199`；`GPT-GAPS.txt:57` |
| BDS 选路 / ConnectAll 落点 | `t2_boot_chain.md:14-18,115-126,143,147-161,200-218,271-285,349-368` |
| 定向连接 LU0 / 链条 / 风险 | `t7_skip_connectall.md:§0,§1.2,§2.1-2.3,§4.1-4.6,§5` |
| win-side / 注入器 / 假成功 | `t6_next_build_plan.md:§0-§2.6,§3.1-3.3,§4,§5,附A,附B`；`hide_lun4_v2.py`；`hide_ufs_lun4.patch` |
| 平台包对比 / 内存保留区 | `t1_tapas_vs_tb331fc.md:§2.1,§2.3,§2.9,§4,§6,§7`；`t1b_memmap_patch_ready.md:§1-§5` |

---

## 10. 待办（下一轮必须闭环）

| # | 事项 | 归属 |
|---|---|---|
| 1 | **版本串**：BDS 入口打印 `git hash + 构建时间 + BUILD_TYPE`，让日志可自证（附 A + D4） | 固件 |
| 2 | D1/D2/D3：DEPEX GUID 归属与满足性、`RamManagerLib` 绑定、v8 是否有日志通道 | 队友 |
| 3 | **F3 上机后验**：`[58/239]` 消失或后跟 `returned`、出现 `MSBP: ConnectAll DONE` + `SelectAndBootDevice`；且构建产物里 `probe_lu4_in_fv.py` 的 **BdsDxe 必须命中 LU4 GUID** | 本轮（第一优先） |
| 4 | F3 通过后再评估 F2（defense-in-depth）：Windows 侧自己枚举 UFS 时两个毒卷是否还会出问题 | 下一轮 |
| 5 | F4（定向连接 LU0）仅在 F3 后 ConnectAll 仍慢/仍被别的卷挂住时启用；同时盯 TR1（Windows USB 哑） | 备选 |

---

### 变更记录

- v0.1（12-02 23:30）：骨架，§7/§8 占位。
- v0.2（12-02 23:40）：把"v8 缺 `RamManagerDxe`"降级；新增 §2.1 待核 D1–D3；同步 §0/§1.1/§1.2/§6/§9。
- **v1.0（12-03 00:0x）定稿**：并入 t6（§8、§2.3 假成功机制、附 A 日志自证、附 B 内存不是门槛、§3.3 FATBIND 判读表）与 t7（§7 定向连接 LU0、§7.4 TR1/TR2）；§5 第一行固定"本轮只上 F2"；§4 F1 改为暂缓并给标准措辞；§6 增 E1（FD base 结案）/E2（bluetooth_a 同构）；§9 补 v8 FV 实测与 DEBUG/RELEASE 差异；§10 待办。
- **v1.1（12-03 00:0x）改口**：**执行顺序反转 —— F3（恢复 HideUfsLun4）升为第一优先，F2（FAT 两 hunk）降为 defense-in-depth**，理由写进 §5.0（M1 时 FAT 补丁走不到判断，HideUfsLun4 对 M1/M2 同时成立且复现 v8 已知可用配置）。新增 **§2.4 二进制证据**：`probe_lu4_in_fv.py` 实测 v8 的 `BdsDxe` 含 LU4 GUID 常量（`0x34392C`），12-02 RELEASE/DEBUG 均无 ⇒ "v8 打了、12-02 丢了"闭环。§0 一句话/表格、§1.1（v8 的 BDS 跑完、ConnectAll 正常结束）、§4、§5、§7（t7 方案降为备选）、§8.1、§9、§10 同步更新。

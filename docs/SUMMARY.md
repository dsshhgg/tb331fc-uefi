# SUMMARY — TB331FC 上 Mu-Silicium 卡在 BDS 的真因与最小可执行改动方案

> 汇总 t1–t7。详细推导/补丁就绪版见 `t5_rootcause_summary.md`（v1.1）；本文件是面向决策的压缩版。
> 标签：**[t1]** `t1_tapas_vs_tb331fc.md`(+`t1b_memmap_patch_ready.md`)、**[t2]** `t2_boot_chain.md`、**[t3]** `t3_fat_hypothesis.md`、**[t4]** `t4_windows_side.md`、**[t6]** `t6_next_build_plan.md`、**[t7]** `t7_skip_connectall.md`、**[t5]** `t5_rootcause_summary.md`（本文件的长文版）。
> 上游/外部来源：Mu-Silicium `Platforms/Xiaomi/tapasPkg`（<https://github.com/Project-Silicium/Mu-Silicium>）、`Silicium-ACPI`（<https://github.com/Project-Silicium/Silicium-ACPI>）、topaz-woa（<https://github.com/MakrSas/topaz-woa>）。

---

## 0. 一句话结论

**12-02 的构建在 `EfiBootManagerConnectAll` 里被 UFS LUN4 挂住，是因为这一版把 `HideUfsLun4()` 弄丢了（v8 有、12-02 两版构建都没有，已用二进制证实）；LUN4 上的 `bluetooth_a/b`（1 MiB 分区装自称 64 MiB 的 FAT16）与 `logfs`（FAT12@4K）是毒卷；最小可执行改动 = 先把 `HideUfsLun4()` 恢复回来（复现 v8 已知可用配置），FAT 两 hunk 补丁降为 defense-in-depth。**

---

## 1. 真因：最可能是什么（已证实 / 未证实分开写）

**一段话**：已证实的是——exp15/16/17 这一版在 `MsBootPolicy → EfiBootManagerConnectAll` 的 `[58/239]` 句柄上停住，该句柄是 `VenHw(D33F1985-…)` = `gEfiUfsLU4Guid`（UFS LUN4），它之前的 `[54]…[57]`（LU0–LU3）都有 `returned`，而 `[58]` 只留下 `Installed Fat filesystem` 后日志结束 [t3][t5]；LUN4 上有两类畸形 FAT 卷，按 EDK2 公式实算分别是"1 MiB 分区里声明 64 MiB 的 FAT16"（`bluetooth_a/b`）和"FAT12 @ 4 KiB 扇区"（`logfs`）[t3]；而**为什么这版会撞上它们**：v8 的 `BdsDxe` 里编入了 `HideUfsLun4()`（LU4 GUID 数据常量命中 @`0x34392C`），12-02 的 RELEASE 与 DEBUG 两版 `BdsDxe` 都没有该常量 ⇒ 补丁确实打进去过、后来又丢了 [t5] §2.4（工具 `probe_lu4_in_fv.py`，`_v8_fvmain.bin` / 两个 `FVMAIN.Fv`）。**未证实的是**：挂死发生在 UFS 层那次 DiskIo（M1）还是挂卷之后的簇遍历（M2）[t3]；以及 v8 运行期内存是否也只有静态表里那 69 MiB（"v8 缺 `RamManagerDxe`"已被二进制否证：FFS #78 有它，10,324 B）[t5]。**因此"内存不足导致"不能当结论**：v8 的 BDS 是跑完的、已到 bootmgfw [t2][t5]，若 v8 运行期同样有 5 GiB，则它卡在 `boot.wim` 之后也不是内存问题（推断，待核）[t5] §1.1。

### 1.1 已证实（带证据行）

| # | 结论 | 证据 |
|---|---|---|
| P1 | 停点是 `ConnectAll` 内的 **UFS LUN4**：`[58/239]` 无 `returned`，`[54]–[57]` 都有 | `uefilog_exp17run.txt:329,348,355,356`；`uefilog_exp16.txt:336,355,362,363` [t3][t5] |
| P2 | GUID 身份：`D33F1985-F107-4A85-BE38-68DC7AD32CEA` = `gEfiUfsLU4Guid` | `Silicon/Qualcomm/QcomPkg/QcomPkg.dec:33-40` [t3] |
| P3 | LUN4 上两类毒卷，且**只分别命中不同补丁**：`bluetooth_a/b` 只吃 (a)、`logfs` 只吃 (b)；`modem_a/b` 是健康 FAT16、不能被误杀 | `t3_fat_hypothesis.md:141-157`；`Init.c:372`/`:386` [t3] |
| P4 | `Init.c` 的 `FatOpenDevice`/`FatAllocateVolume` **零循环**（"FAT 死循环"是错误表述）；无界循环在 `FileSpace.c`，且有 `Init.c:374` 无符号下溢入口 | `t3:117-139,188-199` [t3] |
| P5 | **v8 编入过 `HideUfsLun4`、12-02 两版都没有**（LU4 GUID 常量只在 v8 的 `BdsDxe`） | `probe_lu4_in_fv.py`：v8 @`0x34392C`，12-02 RELEASE/DEBUG 均无 [t5] §2.4 |
| P6 | 12-02 丢补丁的机制：旧注入脚本锚点 `#include <Protocol/EFIScm.h>` 不存在 → 静默 no-op → 只插了调用、`assert` 只验调用 → 假成功；幂等判据让半应用成终态 | `t6_next_build_plan.md:§1.2` [t6] |
| P7 | BDS 正常路径**不调** `ConnectAll`；唯一全连接点是 `MsBootPolicy`（`EfiBootManagerConnectAll()` 在 `MsBootPolicy.c:639`，`DEBUG` 在 `:638/:640`） | `t2_boot_chain.md:14,143`；WSL 实测 [t2][t5] |
| P8 | 内存**不是** 12-02 的门槛：运行期 `conv_total ≈5.70 GiB`、`conv_max 5 GiB @0x80000000`；284.5 MiB WIM ramdisk 绰绰有余 | MEMMAP 段（`uefilog_exp17run.txt`）；`t6:附B` [t6] |
| P9 | 本机内存图欠 TZ/XPU carveout：`0x60000000+0x3900000` 被本机 DT 标 `no-map`、TzApps 在 `0x61800000`，运行期却被补成 `conv`（当前未触发） | `fdt0.dts:515-519`；`ConfigurationMapLib.c:27-28`；日志 `:230/:388` [t1][t5] |

### 1.2 未证实（不要写成定论）

| # | 未证实项 | 为什么未证 | 判据 |
|---|---|---|---|
| U1 | **M1 vs M2**（UFS 层读不返回 vs 挂卷后簇遍历） | `Init.c` 里没有循环，两条路径都能解释"FAT 挂着不返回" | `FATBIND: handle=%p blk=%u lastblk=%lu`：`lastblk=255`→bluetooth、`2048`→logfs、`46080`→modem；进了没返回 = M1 [t3][t6] |
| U2 | v8 **运行期**内存是否也 69 MiB | 69 MiB 是静态拆表值；"无 `RamManagerDxe`/无打印"的旧论据方法失效（FV 压缩 + RELEASE 裁 DEBUG + v8 无日志驱动） | 重打一版带 `Tb331fcLogDumpDxe` 的 RELEASE 镜像；或闭环 DEPEX/`RamManagerLib` 绑定 [t5] §2.1 D1–D4 |
| U3 | 日志来源（`BMCONN: [n/239]` 逐句柄格式在当前树/22:26 DEBUG FV 里 0 命中） | 当前树与产物对不上，需版本串自证 | 下一版 BDS 入口打 `git hash + 构建时间 + BUILD_TYPE` [t6 附A] |
| U4 | v8 卡在 `boot.wim` 之后的具体位置 | 12-01 无日志通道；现在只能从 Windows 侧反汇编推断 | 带日志重打 + 串口/ESP dump [t2][t4] |

---

## 2. 候选动作（按优先级；**同一时间只改一个变量**）

| 顺序 | 动作 | 改哪个文件 | 改什么 | 验证方式 | 失败后能推翻什么 |
|---|---|---|---|---|---|
| **A1（第一优先）** | 恢复 `HideUfsLun4()` | `$T/Silicon/Qualcomm/QcomPkg/Library/PlatformBootManagerLib/PlatformBootManager.c`（`$T=/root/woa/uefi-tb128fu`，WSL `ub`） | 用 `hide_ufs_lun4.patch`（`git apply --check`=exit 0）或 `hide_lun4_v2.py --apply`：2 个 include + `IsSameGuid` + `HideUfsLun4` + 在 `DeviceBootManagerBeforeConsole` 里调用 | ① 日志 `[58/239]` **要么不出现、要么出现后有 `returned`**；② 出现 `MSBP: ConnectAll DONE` 并进 `SelectAndBootDevice`；③ **构建后跑 `probe_lu4_in_fv.py`，`BdsDxe` 必须命中 LU4 GUID**（否则等于没打进去） | 若 A1 后仍卡在 `[58]` 且有 `returned` 之外的新停点 → **推翻"LUN4 是唯一阻塞点"**，问题在别处（内存/ACPI/内核早期） |
| **A2（defense-in-depth）** | topaz FAT 两 hunk | `Mu_Basecore/FatPkg/EnhancedFatDxe/Init.c`（`:372`/`:386` 后） | 卷声明 > 分区 → `EFI_VOLUME_CORRUPTED`；FAT12@4K → `EFI_UNSUPPORTED`；再叠加一行 `FATBIND` | A1 通过后再上；`modem_a/b` 仍能挂上（`lastblk=46080`）；Windows 侧自己枚举 UFS 时不再读崩 | 若 A2 后 Windows 起来仍崩/UFS 读错 → 推翻"毒卷只在 BDS 阶段有害"，要查 XPU/UFS 4K 扇区 |
| **A3（备选）** | 定向连接 LU0 | `MsBootPolicy.c` 或平台 BDS hook（t7 给了 2 文件 3 处 diff） | `ConnectInternalStorage()`：枚举 `BlockIo` → 找 `HW_VENDOR_DP` 且 GUID = `860845C1-…`(LU0) → `ConnectController(H,NULL,NULL,TRUE)` 两趟；**不要**用 `EfiBootManagerConnectDevicePath()`（内部 `FALSE`） | LU0 `[54]` 后有 FAT、`[58]` 不出现；`ConnectAll DONE` 前已有 SFS | 若"只连 LU0"仍拿不到 SFS → 推翻"LU0 一个 LUN 就够"，说明分区/DiskIo 链另有依赖 |
| **A4（暂缓，不能删）** | 内存图补 5 条保留 | `tb331fc_overlay/Platforms/Lenovo/tb331fcPkg/Library/MemoryMapLib/MemoryMapLib.c` | 增 `AOP/SecApps`、`CDSP Secure`、`LAST LOG`、`Removed/TZ Apps`；`PIL Reserved` 长度 `0x09400000→0x0B800000`（就绪代码 t1b，0 重叠） | `conv 0x45D20000/0x46200000/0x60000000` 消失；`conv 0x80000000 + 5242880 KiB` **仍在** | 若加完反而启动异常 → 推翻"这些段在本机确需保留"，要回查 DT |
| **A5（流程）** | 构建流程封堵 | `build_in_wsl.sh`、注入脚本、`verify_boot_img.py` | apply 步骤纳入脚本；假成功防护（校验函数体、幂等自愈、保 CRLF、改 `.inf`）；版本串 | `grep -c HideUfsLun4 ≥2`；`md5sum MemoryMapLib.c` 与 overlay 一致；日志有版本串 | 若加了自检仍出现"以为打了" → 推翻"流程是唯一漏点"，要查产物打包链 |
| **A6（观察）** | ACPI 归属 | `tb331fc.dsc:89` / `tb331fc.fdf:54` | 现在仍引用 `tapas/AcpiTables.inf`（手机表），且 `AcpiPlatform.efi` 启动失败 | `AcpiPlatform.efi` 不再 `start failed`；Windows 能枚举 USB/EC | 若 ACPI 修好仍无 USB → 推翻"DSDT 缺 PNP0D10 是唯一 USB 原因"（t4） |

**顺序理由（为什么 A1 在 A2 前面）**：FAT 补丁要生效，`EnhancedFatDxe` 必须先绑到 LUN4 分区并读出 BPB，才有"卷>分区"/"FAT12"两条判断可做；若挂死是 **M1（UFS 层读不返回）**，代码走不到判断，补丁修不好；`HideUfsLun4` 在 BDS 阶段就卸掉 LU4 的 `BlockIo`，**对 M1/M2 同时成立**，并且复现 v8 的已知可用配置 [t3][t5][t6]。

**本表每行的依据**：A1 = [t5] §2.4/§5.0 + [t6] §2-§3；A2 = [t3] §3/§5 + [t4] 额外产出；A3 = [t7] §4.1-§4.6；A4 = [t1] §4 + [t1b] §1-§5；A5 = [t6] §2.3；A6 = [t1] §2.6 + [t4] §1.3。

---

## 3. topaz-woa 的哪些东西可直接搬 / 必须重做 / 不适用

| 类别 | 条目 | 依据 |
|---|---|---|
| **可直接搬** | ① `patches/mu-fat-fixes.patch`（两个 hunk，与本地 `Init.c` 同基线、6 行 context 逐字节相同、0 fuzz；`git apply --check` = exit 0） | [t3] §5、[t4] 额外产出、[t2] 结论 2 |
| | ② `mu_v4pack.sh` 的 ARM64 Image header 三字段（`text_offset=0`/`flags=0xA`/无 ramdisk）——我们已在 `tb331fc_overlay/scripts/pack_v4_uncompressed.py` 里重实现 | [t2] 结论 3 |
| | ③ "在 BDS 之前把不需要的 LUN/设备摘掉"这一**思路**（topaz 用 `TopazOtgDxe` 的 `ReadyToBoot` 回调；我们用 `DeviceBootManagerBeforeConsole`） | [t2] 结论 2、[t6] §3 |
| | ④ 内存图里"TZ/XPU carveout 必须显式保留"的**原则**（不是具体数值） | [t1] §2.1、[t5] §4 F1 |
| **必须重做（同 SoC 也不能照抄数值）** | ① `MemoryMapLib` 各段地址/长度：必须用 TB331FC 自己的 DT（`removed_region@60000000`、`cdsp_sec_regions@46200000`、`xbl_aop_region@45e00000`…）与 `uefiplat.cfg` 取并集 | [t1] §2.1/§4、[t5] §4 F1 |
| | ② ACPI 表：现在沿用 `Silicium-ACPI/Platforms/Xiaomi/tapas`（手机表），需建 `Platforms/Lenovo/tb331fc` | [t1] §2.6、[t4] §1.3 |
| | ③ 分区方案：topaz 的 esp 0.5 GiB / win 146 GiB 是 256 GB 机型；TB331FC 是 128 GB、userdata 吃满、全盘零空隙 | [t4] §2.2 |
| | ④ **直启 bootmgfw 的 Boot####**：topaz 没有可抄代码（全仓 `LoadImage/StartImage/SaveBootOption/bootmgfw` 0 命中），只能自己注册 boot option | [t2] §4.3/§4.4 |
| **不适用于 Lenovo 硬件** | ① `fastboot boot`：联想 ABL 27 条命令表里根本没注册（真机 `unknown command`）⇒ 只能用 `flash boot_b` + `fastboot continue` | [t2] 结论 4、[t5] §5 |
| | ② 小米 ABL 的 v4-only 口味：联想 v0/v1/v2 路径完整可达，v1 只需 `hdr+0x66C==0x670`（我们实测满足）；v4 反而多一条 vendor_boot 依赖 | [t2] 结论 3 |
| | ③ topaz 的显示/USB/触摸等 per-device 驱动与 DT 节点（TopazDisplay/TopazOtgDxe 等） | [t2] §4、[t4] §1 |
| | ④ topaz 的 4G/6G 内存布局与 carveout 尺寸（TB331FC 是 8 GiB，有 `0x80000000` 起 5 GiB + `0x100000000` 起 3 GiB） | [t5] §4 R1、[t6] 附B |

---

## 4. 仍需设备在机才能验证的点

| # | 未知 | 需要的操作 | 成本/风险 |
|---|---|---|---|
| D1 | **M1 vs M2**（UFS 读不返回 vs 挂卷后簇遍历） | 打 `FATBIND: … lastblk=` 探针，看进/出 | 一次刷机；低风险 |
| D2 | A1 是否真把 ConnectAll 走通（`[58]` 消失/`returned`、`ConnectAll DONE`、`SelectAndBootDevice`） | 刷 A1 镜像，取 `\UEFILOG.TXT` | 一次刷机；低风险（补丁只卸 BlockIo） |
| D3 | v8 **运行期**内存图（是否也 5 GiB） | 重打带 `Tb331fcLogDumpDxe` 的 RELEASE 镜像并读取；或闭环 DEPEX/`RamManagerLib` 绑定 | 一次构建+刷机 |
| D4 | 日志来源自证（`BMCONN` 格式与当前树不符） | 下一版打版本串 | 随 A1 一起 |
| D5 | `catefv`(512K)/`catecontentfv`(1M)/`toolsfv`(1M) 的 BPB | `scan_fat_volumes.sh` 上机只读扫 | 只读；低风险 |
| D6 | v8 卡在 `boot.wim` 之后的真实位置（WIM 展开 / 内核早期 EL-PSCI） | 串口/ESP 日志 + Windows 侧反汇编对照 | 需要日志通道 |
| D7 | Windows 到桌面后 USB 键鼠是否可用（DSDT 缺 PNP0D10） | 装完进桌面看设备管理器 | 依赖 A6/ACPI |
| D8 | 4K 扇区 + 分区对齐是否影响 Windows 侧 UFS 读 | 装完跑 `chkdsk`/读盘测试 | 依赖 Windows 装成 |

**D1–D8 的出处**：D1 = [t3] §3.3；D2 = [t5] §4/§5；D3 = [t5] §2.1（D1–D4）；D4 = [t6] 附A；D5 = [t3] §2.1；D6 = [t2] §0.1 + [t4] §1.1；D7 = [t4] §1.3；D8 = [t4] §1.7。

---

## 5. 证据索引（逐条可复核）

| 主题 | 位置 |
|---|---|
| 停点与句柄时序 | `internal-esp/uefilog_exp17run.txt:214,221,239,329,330,348,355,356`；`uefilog_exp16.txt:336,337,355,362,363`；`lc_exp16.img`/`lc_exp17run.img` 同内容字节偏移 [t3][t5] |
| LU4 GUID | `Silicon/Qualcomm/QcomPkg/QcomPkg.dec:33-40` [t3] |
| 毒卷实算 | `t3_fat_hypothesis.md:141-157`；`logfs.bin` 实读 `0x36`="FAT12" [t3] |
| v8/12-02 构建对比 | `probe_lu4_in_fv.py`（v8 `_v8_fvmain.bin` BdsDxe@`0x34392C`；12-02 `FVMAIN.Fv` ×2 无）；`v8_probe.py`（FFS #78 RamManagerDxe 10,324 B）[t5] §2.4 |
| 12-02 运行期内存 | `uefilog_now.txt:167-179`（`Mapped RAM Range 0x80000000-0x100000000`、`0x100000000-0x1C0000000`）、`:218/230` [t5] |
| 旧注入脚本假成功 | `t6_next_build_plan.md:§1.2` [t6] |
| BDS 选路与 ConnectAll 落点 | `t2_boot_chain.md:14,143,154-155,200-218,349-368` [t2] |
| 定位连接 LU0（备选） | `t7_skip_connectall.md:§0,§2.1-2.3,§4.1-4.6,§5` [t7] |
| Windows 侧硬门槛/分区/部署 | `t4_windows_side.md:§1.2,§2.2-2.6,§3.2,§4` [t4] |
| 平台包差异与内存保留区 | `t1_tapas_vs_tb331fc.md:§2.1,§2.3,§2.9,§4`；`t1b_memmap_patch_ready.md:§1-§5` [t1] |
| 本机 DT carveout | `vboot_work/fdt0.dts:491-519,605-609` [t1] |

---

### 变更记录

- v1.0（2026-12-03 00:0x）：首版；结论与 `t5_rootcause_summary.md` v1.1 一致；已按队长最终口径把 §1 的"内存"一句固定为**运行期未证**、不写成"内存不足导致"。

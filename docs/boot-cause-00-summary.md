# TB331FC WinPE 起不来 — 12 路并行调查汇总（2026-12-01）

> 现场现象：UEFI(v8) → BDS 自动启动内部 FAT 的 `\EFI\BOOT\BOOTAA64.EFI`(bootmgfw 10.0.22621.1 ARM64) → 读 BCD → 加载 `\sources\boot.wim` → 屏幕停在 **Silicium logo + 白色转圈**（曾观察到一次"转圈停止"、一次"快速纯蓝"）。
> 关键限制：**本机显示层不渲染文字**（BasicDisplay 失败静默），所以看不到任何 STOP 码；"没有蓝屏文字"不等于"没有 bugcheck"。

## 一、已排除的方向（每条都有硬证据，别再重复投入）

| # | 假设 | 结论 | 证据 |
|---|---|---|---|
| 1 | GIC/MADT 描述错误 | **不成立** | MADT 724B 自洽；8×GICC 82B 是 ACPI 6.5 尾部追加 TRBE，`0x00–0x4F` 与前版逐字段相同；反汇编 ntoskrnl `0x140455DFC` 证明 Windows **纯按 Length 步进**；`0x1404565C0 cbnz` 证明 GICRbase 非零就短路，缺 GICR 结构无害（报告 03） |
| 2 | 定时器/GTDT 不对 | **不成立** | 真机 FDT 的 PPI 17/18/19/16 与 GTDT 逐值相同；`0x0F120000` GT block 也与 `/proc/iomem` 的 `arch_mem_timer` 一致（报告 02/10） |
| 3 | CPU/MPIDR/DSDT 地址不符 | **不成立** | 8 核 MPIDR `0,1,2,3,0x100..0x103` 与真机 8/8 相同；UFS `0x04804000`/GSI 0x184 全对（报告 10） |
| 4 | 缺存储驱动 | **不成立** | `storufs.sys` 在镜像里（75,624B、0xAA64）；内部存储实测为 **Kioxia UFS**（`KLUDG2R1DE-B0F1`，6 LUN），HWID `ACPI\QCOM24A5` 能匹配（报告 t47/t54 + 实机） |
| 5 | 驱动里有 SMC 卡死源 | **不成立** | 334 个 ARM64 PE 全扫（1340 万条指令）：驱动包内 PSCI SMC **0 条**（仅 tpm.sys 2 条非 PSCI）；`hal.dll` **没有代码**（75 导出全转发）；全镜像唯一 PSCI 出口是 `ntoskrnl!0x2000A8`（报告 07） |
| 6 | 显示驱动缺失导致起不来 | **不成立**（但它解释了"无字"） | `BasicDisplay` 的 `ImagePath` 指向 DriverStore 里**存在**的文件；失败路径只写 ETW、一行不写屏、`ErrorControl=0` 静默忽略（报告 05/SUMMARY） |
| 7 | WIM 本身不可启动 | 对**重新捕获的那份**成立 | DISM 重捕获丢了头 `0x78 dwBootIndex`（1→0）与 boot-metadata → bootmgr 在打开阶段直接返回 **`0xC0000487 STATUS_WIM_NOT_BOOTABLE`**。这解释了那次"秒级纯蓝"，**不是内核崩**（报告 08） |
| 8 | 内存类 BCD（truncatememory 等） | **空操作/有毒** | v8 只描述 `0x40000000–0x67E00000`（全在 2 GiB 以下），截断不裁掉任何已描述内存；落在窗口内则会切掉 ramdisk/DXE 堆（报告 09） |
| 9 | USB 相关驱动缺失 | 与"起不来"无关 | 无 `PNP0D10`、无 PCI 根桥、`Ucx01000` 服务缺失 → Windows 侧 USB 必然不可用，但 WIM 已由 UEFI BlockIo 读完，不影响启动（报告 t51/t55） |

## 二、仍未决的两个方向

### A. WIM → ramdisk "材料化"（06-handoff 判为第一嫌疑，与内存图是同一件事）

BCD 里 `device` 是 `ramdisk=[boot]\sources\boot.wim`，而 `winload.efi` 本身就在 WIM 里 ⇒ **bootmgr 在 `LoadImage` 之前必须先建 ramdisk、把 WIM 放进去**。反汇编已证：

- `BS->LoadImage` 全文件**只有 1 处**（`0x10039ce4`）、`BS->StartImage` 只有 1 处（`0x100cc8a4`），**没有重试环**；
- 交接前已 `SetWatchdogTimer(0,0,0,NULL)` 关掉看门狗；
- 相关失败路径有专名函数 `TcbLaunchRamDiskAllocationRetry` 与错误串 `Ramdisk device creation failed due to insufficient memory` / `There isn't enough memory…`；
- WIM 298 MB（LZX）**展开 1.6 GB**——"20 MB/s 读完压缩流"与"ramdisk 里装下"是两件事。

⇒ 若 ramdisk 分配不出约 300 MB，就会停在这一步（表现为转圈不动或无限重试），与"内存图只有 69 MB"完全吻合。**这就是为什么内存图探针是决定性的。**

### A2. 内存图（两份报告冲突，必须实测）

- 04-memmap（拆 v8 二进制里的描述符表）：窗口 `0x40000000–0x67E00000` = 638 MiB，`EfiConventionalMemory` **只有一块 69 MiB**（`0x63900000`）→ 274–299 MB ramdisk **确定性分配失败**。
- 10-dt（读真机 `/proc/iomem`）：`63900000-7cbfffff : System RAM` ≈ **403 MiB** → 装得下。
- 两者只能有一个反映运行期真实内存图 → **M2 探针实测**（`RAM_total_MB` / `CONV_total_MB` / `CONV_max_MB`）。
- **2026-12-03 实测更正（GLM）**：M2 已有运行期答案——exp17 实机日志（`internal-esp\uefilog_exp17run.txt` 末尾 MEMMAP 段，探针自打摘要行）给出 `conv_blocks=13 conv_total_kb=5980580 conv_max_kb=5242880 at=0x80000000`，即常规内存合计 ≈ **5.7 GiB**、最大单块 **5 GiB**（`0x80000000 + 0x140000000`）。04-memmap 的 69 MiB 与 10-dt 的 403 MiB 均不反映运行期全图 → **「ramdisk 300 MB 确定性分配失败」的第一嫌疑排除**，白圈卡死的主嫌疑转方向 B（EL2 / `ICC_SRE_EL2` / PSCI）。

### B. 内核早期初始化（EL 级别 / PSCI 返回形态）

- 反汇编确认：GIC version==3 时 ntoskrnl 会 `mrs ICC_SRE_EL2`（`0x14045670C`），**该指令要求 EL2**；若 Mu 交接时 CPU 在 EL1，这里就是 undefined → 静默死（报告 03 §⑤）。
- PSCI 只有三种失败形态：**NOT_SUPPORTED 会走失败出口**（降单核或 bugcheck，不静默）；**只有 EL3 收到但永不返回（TZ 死锁）才会"定格"**（报告 07 §四）。
- v8 的 FADT 实测：`revision=6`（≥5）、`ARM_BOOT_ARCH=0x0001`（PSCI=1、USE_HVC=0 → **SMC**），与真机 DT `psci.method="smc"` 一致 → **声明本身是对的**。
- QEMU 那次 `smc #0` UNDEF 已定位到 **winload.efi**（RVA `0x118C` = `BlArchSmcccCall`），只能证明"QEMU 无 EL3"，对真机无外推力。

## 三、立即可用的判据

| 观测 | 判读 |
|---|---|
| 转圈**在动** | bootmgr 仍在 `StartImage` 里，内核可能已跑；PSCI 早期卡死基本可排除 |
| 转圈**静止一帧** | bootmgr 最后帧，与早期卡死相容 |
| 约 **300 秒**后自己重启 | Mu 在 `StartImage` 前设了 5 分钟看门狗（`BmBoot.c:2191`），Windows 正常启动永不返回 → 被平台复位 |
| 快速纯蓝（秒级） | 只可能是 bootmgr 阶段失败（如 `0xC0000487`），**不是**内核 bugcheck |

## 四、就绪的验证镜像

| 镜像 | 内容 | SHA256 |
|---|---|---|
| `E:\rom\work\woa\m0-exec\M2_probe.img` | 内存图 + CurrentEL + PSCI_VERSION/FEATURES 探针，屏上 14 行 + 写 `\MEMAP.TXT` | `167ae5a6…` |
| `E:\rom\work\woa\m0-exec\M_memmap.img` | 纯内存图探针（v1） | `32d5f687…` |
| `E:\rom\work\woa\m0-exec\A_numproc1_rebuilt.img` | **原始可启动 WIM** + `numproc 1`（修正了之前 WIM 不可启动的问题） | `886f1d9c…` |

回滚镜像：`E:\rom\work\woa\internal-esp\lenovocust_now.img`（`26f1e0c7…`，300 MiB 原始分区内容）。

## 五、产物索引

- 报告：`E:\rom\work\woa\boot-cause-20261201\01..12-*.md`（10 份）
- 驱动全量反汇编：`E:\rom\work\woa\winpe-disasm-20261201\`（254 个 PE、423 MB、`index.csv`）
- 驱动分析总表：`E:\rom\work\woa\winpe-drivers-20261201\SUMMARY.md`
- 参考移植（同 SoC 已跑通 Windows 桌面）：`https://github.com/MakrSas/topaz-woa` —— 其 `uefi/patches/mu-memorymap-topaz.patch` 是内存图修法的模板

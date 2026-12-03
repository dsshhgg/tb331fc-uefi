# 04 — UEFI 内存描述符 / 内存图分析（TB331FC · Mu-Silicium v8）

> 只读离线分析。**全程未连设备、未刷写**。所有结论只用本机文件与二进制复算得出，命令在 §1.3 可复现。
> 对象：`E:\rom\TB331FC_UEFI\uefi_boot_b_release_v8.img`（= `uefi_boot_b.img`，SHA256 前 16 位 `C30A651F3265DFD5`，3153920 B；v4 头 4096 B + FD 0x300000 B）。

---

## 0. 结论（先给答案）

| 问题 | 结论 | 证据强度 |
|---|---|---|
| 两份 `MemoryMapLib.c` 有差异吗 | **有，5 处**；overlay 版才是 v8 里实际生效的那份 | **已证**（二进制逐字段解析） |
| v8 描述的 DDR 地址空间 | 只有 `0x40000000–0x67E00000` = **638 MiB**（设备物理上是 4/6 GiB） | **已证** |
| 其中 EfiConventionalMemory 总量 | **69 MiB，且只有一块**（`0x63900000–0x67E00000`） | **已证**（源码 + 二进制） |
| 最大连续可分配块 | **69 MiB 名义 / ≈55–62 MiB 现实可用** | 名义已证，现实部分为估算 |
| 274–299 MiB WIM ramdisk 能否分配成功 | **不能。确定性的 `EFI_OUT_OF_RESOURCES`** —— 差 4 倍，不是"紧张"而是"结构上没有" | **已证**（上限可算死） |
| 所以"内存图有问题"这个假设 | **成立，而且比假设更严重**：它不是"RAM 不完整"而是"根本没把 DRAM 交出来"，属于 WinPE 的**硬阻断**，与 winload 之后的任何问题都不在同一层 | **已证** |
| 它是否是本次"读完 WIM 后卡住"的**主因** | **有一个硬矛盾没解决**（§6.2）：若 WIM 274 MB 真的被完整读入并保留在 RAM，则这份固件不可能做到；两者只能有一个成立 | 见 §6.3 的三种解释与判别法 |
| `acpi-win-compat-20261130/REPORT.md` 是否提到内存图 | **提到了 `MemoryMapLib`，但只做 MMIO/GIC 地址三方对齐（§5.3），完全没有 DDR 容量 / Conventional 内存 / ramdisk 分配的分析**（§7 逐行给出） | **已证** |

**一句话**：v8 的内存图只把 638 MiB 地址空间、255.97 MiB 真实区域交给 DXE，其中 `EfiConventionalMemory` 只有一块 69 MiB；无论 Windows 侧再怎么修，**任何 ≥69 MiB 的连续分配都必然失败**。这已足够单向判定"WinPE 走不通"，但**要把它认定为"本次卡住"的直接原因，还需要先解释掉 §6.2 那个矛盾**。

---

## 1. 方法与证据链

### 1.1 读过的文件（全部在本地）

| 文件 | 行数/字节 | 用途 |
|---|---|---|
| `TB331FC_UEFI\Mu-Silicium\Platforms\Lenovo\tb331fcPkg\Library\MemoryMapLib\MemoryMapLib.c` | 77 行 / 6170 B | 基线版描述符表（Mu-Silicium 树内） |
| `TB331FC_UEFI\tb331fc_overlay\Platforms\Lenovo\tb331fcPkg\Library\MemoryMapLib\MemoryMapLib.c` | 78 行 / 6279 B | overlay 版描述符表 |
| `...\SiliciumPkg\Library\MemoryInitPeiLib\MemoryInitPei.c` | 158 行 | **表的唯一消费者**：建 HOB + 配 MMU |
| `...\SiliciumPkg\Include\Library\MemoryMapLib.h` | 123 行 | 结构体布局、HobOption / MemoryType / ArmAttribute 取值 |
| `...\Platforms\Lenovo\tb331fcPkg\tb331fc.dsc` | 84 行 | `PcdSystemMemoryBase=0x40000000`、`MemoryMapLib` 绑定 |
| `...\tb331fcPkg\Include\DXE.inc` | — | **判断 RamManagerDxe 是否参与构建** |
| `...\SiliciumPkg\Drivers\RamManagerDxe\RamManager.c` | 231 行 | "运行期扩张内存图"的唯一机制（本平台**未启用**，§2.4） |
| `...\Resources\Configs\tb331fc.toml`（基线）与 `tb331fc_overlay\Resources\Configs\tb331fc.toml` | 25 行 | FD base：基线 `0x5FC00000` / overlay `0x5F400000` |
| `Platforms\Xiaomi\tapasPkg\Library\MemoryMapLib\MemoryMapLib.c` | 前 40 行 | 同 SoC（SM6225/Divar）兄弟机型横向对照 |
| `uefi_boot_b_release_v8.img` | 3 153 920 B | **as-built 真值**（下面 §1.2） |
| `work\woa\acpi-win-compat-20261130\REPORT.md` | 692 行 / 42 920 B | ④ 的查证对象 |

### 1.2 关键一步：不从源码推断，直接从 v8 镜像里把描述符表拆出来

`EFI_MEMORY_REGION_DESCRIPTOR` 的布局（`MemoryMapLib.h:42-51`）= `CHAR8 Name[32]` + `UINT64 Address` + `UINT64 Length` + 4 个 4 字节枚举 → `sizeof = 72`（0x48）。所以镜像里每个名字后面 32 字节就是地址、40 字节就是长度，步长 72。

实测：`HYP` 在 FD 偏移 `0xA0E0`，`Boot Info` 在 `0xA128`，差 `0x48` ✅ 结构体尺寸自洽。

**这比读源码强，因为它直接回答了"刷进设备的到底是哪一份"。** 结果：v8 内部 = **overlay 版**（`DXE Heap=0x63900000/0x04500000`、`FD Reserved` 存在、`UEFI FD=0x5F400000`、`LAST LOG` 不存在）。同时核对了 `otg-fix\artifacts\r3_restore\SILICIUM_UEFI.fd`（11-29 最新一次构建）→ 同一张表；只有 11-21 的旧 `work\woa\out\SILICIUM_UEFI.fd` 是 `0x5D000000/40 MiB` 的更旧变体。**即：近两周边任何一次刷机，内存图都是本文分析这一份。**

### 1.3 复算命令（本机可跑，无需设备）

```powershell
# 列出 v8 里的描述符表（地址/长度/HobOption/ResourceType/MemoryType）
$b=[IO.File]::ReadAllBytes('E:\rom\TB331FC_UEFI\uefi_boot_b_release_v8.img')
$fd=New-Object byte[] ($b.Length-4096); [Array]::Copy($b,4096,$fd,0,$fd.Length)
$i=0xA0E0
while($i+72 -le $fd.Length){
  $n=[Text.Encoding]::ASCII.GetString($fd,$i,32).Trim([char]0)
  if($n -notmatch '^[\x20-\x7E]{2,31}$'){break}
  '{0,-18} 0x{1:X8} 0x{2:X8}' -f $n,[BitConverter]::ToUInt64($fd,$i+32),[BitConverter]::ToUInt64($fd,$i+40)
  $i+=72
}
# RamManagerDxe 是否在镜像里（结果：找不到 → 不存在运行期扩张）
[Text.Encoding]::ASCII.GetString($b).IndexOf('Successfully Mapped RAM Range')   # -> -1
```

---

## 2. 两份 `MemoryMapLib.c` 的差异，以及哪一份在跑

### 2.1 逐行差异（只有 5 处，但其中 2 处是决定性的）

| # | 条目 | 基线版（Mu-Silicium 树内） | overlay 版（v8 实际） | 影响 |
|---|---|---|---|---|
| 1 | `DXE Heap` | `0x53F00000` / `0x02800000`（**40 MiB**） | `0x63900000` / `0x04500000`（**69 MiB**） | 唯一的 Conv 池，**大小翻倍**（+29 MiB） |
| 2 | `Display Reserved` 缓存属性 | `WRITE_THROUGH_XN` | `UNCACHED_UNBUFFERED_XN` | 修掉 skill 记载的坑 #4（WT 被 Kryo 当 WB，菜单文字困在 cache） |
| 3 | `UEFI FD` | `0x5FC00000`（**压在原厂 XBL FD 上**） | `0x5F400000` | 让位，见 #4 |
| 4 | `FD Reserved` | **无此行** | 新增 `0x5FC00000/0x00300000` `Reserv` | 把原厂 XBL FD 显式保留 |
| 5 | 行数 | 54 | **55** | — |

> 二进制交叉验证：v8 里 `Display Reserved` 的 ArmAttributes 解析为 `0` = `ARM_MEMORY_REGION_ATTRIBUTE_UNCACHED_UNBUFFERED`（`MdePkg\Include\Library\ArmLib.h:21` 起，`UNCACHED_UNBUFFERED=0, WRITE_BACK=1, …`），与 overlay 源码一致。**即坑 #4 的修正在 v8 里确实生效了，不用再怀疑它。**

### 2.2 一个必须记住的"配对约束"

FD 基址是**两处**共同决定的：`Resources\Configs\tb331fc.toml` 的 `[uefi_fd] base` 与 `MemoryMapLib` 里被标记为 FD/FV 的那几行。基线版是自洽的 `0x5FC00000`+`0x5FC00000`，overlay 是自洽的 `0x5F400000`+`0x5F400000`+`FD Reserved`。

**但两个树当前是混着的**：`Mu-Silicium\Resources\Configs\tb331fc.toml` 仍是 `base = 0x5FC00000`，而 overvlay 的 toml 是 `0x5F400000`；`Mu-Silicium` 的 git status 里 `Platforms/Lenovo/tb331fcPkg/` 与 `Resources/Configs/tb331fc.toml` 都是**未跟踪的新文件**，也就是说这棵树是"半同步"状态。**若照 Mu-Silicium 树现状直接 `build_uefi.py -d tb331fc`，会得到 `toml=0x5FC00000` + `MemoryMapLib=0x53F00000/40MiB` 的组合**——与设备上跑的 v8 不是同一份。做任何"改内存图"的实验前，先确认这一点，否则会拿错基线、把 40 MiB 当成现状。

### 2.3 兄弟机型对照：这套"小地图"不是 TB331FC 特有，是家族性的

`Platforms\Xiaomi\tapasPkg`（同为 SM6225 / `DivarPkg`）的表几乎一模一样：`DXE Heap` 同样是 `0x63900000/0x04500000`、同样有 `DBI Dump 0x56700000`、`Sched Heap 0x57100000`，差别只有 `PIL Reserved` 长度（tapas `0x0A400000`=164 MiB vs TB331FC `0x09400000`=148 MiB）和多一条 `LAST LOG 0x5D000000/0x00400000`。

**结论**：Silicium 的 Qualcomm 平台一律**不描述"整块 DRAM"**，只描述"固件自己要用的窗口 + 一个 DXE 堆"。这是 Android/Linux 引导导向的设计（Linux 靠 DT 的 `memory` 节点，不看 UEFI 内存图），**对 Windows 天然不成立**。overlay 的 v8 只是把堆从 40 MiB 加到 69 MiB，方向对、量级完全不够。

### 2.4 确认没有"运行期扩张内存图"这条路（很重要，否则本文全错）

Silicium 里确实存在这个机制：`SiliciumPkg\Drivers\RamManagerDxe\RamManager.c` 会 `GetUsableMemoryRanges()` 拿全片可用 RAM，再把内存图里的**每个空洞**用 `MapMemoryRegion(..., EfiConventionalMemory)` 补上（`RamManager.c:59`、`99`、`111`）。若它在 v8 里，内存图会被撑到整块 DRAM，本文结论就完全不同。

两条独立证据证明它**不在** v8：

1. `Platforms\Lenovo\tb331fcPkg\Include\DXE.inc` 全文（含 `BdsDxe`、`PILDxe`、`ShmBridgeDxe` …）**没有任何 `RamManager`** 行；
2. 在 v8 镜像里搜 `RamManager` / `RamManagerDxe` / `Successfully Mapped RAM Range` / `Failed to Map RAM Range` → **全部 `-1`（不存在）**。

→ **内存图 = 那张静态表，之后不会有任何增补。** 下面所有数字都是终局值。

---

## 3. v8 as-built：DDR 区域与 Reserved 区域全表

DDR 基址 `PcdSystemMemoryBase = 0x40000000`（`tb331fc.dsc:40`）。下表由 §1.3 从镜像解析、按地址排序、按 `HobOption`/`ResourceType`/`MemoryType` 判读（`Type` 列是 DXE 侧 GCD 里的实际类型，`NOT-IN-GCD` = 有 `NoHob`，根本没进 GCD）。

| 地址范围 | 大小 | 名字 | HobOption | ResourceType | **DXE 类型** | MMU 属性 |
|---|---|---|---|---|---|---|
| `0x40000000–0x45700000` | **87 MiB** | *(未描述)* | — | — | **完全未映射** | — |
| `0x45700000–0x45D00000` | 6 MiB | HYP | AddMem | SYS_MEM | **Reserved** | WB |
| `0x45D00000–0x45D20000` | 0.125 MiB | Boot Info | AddMem | SYS_MEM | BsData → EBS 后 Conv | WB |
| `0x45D20000–0x46000000` | 2.875 MiB | *(未描述)* | — | — | **未映射** | — |
| `0x46000000–0x46200000` | 2 MiB | SMEM | AddMem | MEM_RES | **Reserved** | UC |
| `0x46200000–0x4AB00000` | **73 MiB** | *(未描述)* | — | — | **未映射** | — |
| `0x4AB00000–0x53F00000` | **148 MiB** | **PIL Reserved** | AddMem | MEM_RES | **Reserved** | UC |
| `0x53F00000–0x56700000` | **40 MiB** | *(未描述)* | — | — | **未映射**（基线版的 DXE Heap 原本在这） | — |
| `0x56700000–0x57100000` | 10 MiB | DBI Dump | **NoHob** | MMAP_IO | **NOT-IN-GCD**（不参与分配） | UC |
| `0x57100000–0x57500000` | 4 MiB | Sched Heap | AddMem | SYS_MEM | BsData → EBS 后 Conv | WB |
| `0x57500000–0x5C000000` | **75 MiB** | *(未描述)* | — | — | **未映射** | — |
| `0x5C000000–0x5D000000` | **16 MiB** | **Display Reserved** | AddMem | MEM_RES | **Reserved** | UC |
| `0x5D000000–0x5F400000` | 36 MiB | *(未描述)* | — | — | **未映射**（tapas 版这里是 `LAST LOG`） | — |
| `0x5F400000–0x5F700000` | 3 MiB | UEFI FD | AddMem | SYS_MEM | BsData → EBS 后 Conv | WB |
| `0x5F700000–0x5F800000` | 1 MiB | *(未描述)* | — | — | **未映射** | — |
| `0x5F800000–0x5FA00000` | 2 MiB | FV Region | AddMem | SYS_MEM | BsData → EBS 后 Conv | WB |
| `0x5FA00000–0x5FC00000` | 2 MiB | ABOOT FV | AddMem | SYS_MEM | **Reserved** | WB |
| `0x5FC00000–0x5FF00000` | 3 MiB | **FD Reserved**（原厂 XBL FD） | AddMem | SYS_MEM | **Reserved** | WB |
| `0x5FF00000–0x5FF8C000` | 0.547 MiB | SEC Heap | AddMem | SYS_MEM | BsData → EBS 后 Conv | WB |
| `0x5FF8C000–0x5FF8D000` | 4 KiB | CPU Vectors | AddMem | SYS_MEM | BsData → EBS 后 Conv | WB |
| `0x5FF8D000–0x5FF90000` | 12 KiB | MMU PageTables | AddMem | SYS_MEM | BsData → EBS 后 Conv | WB |
| `0x5FF90000–0x5FFD0000` | 0.25 MiB | UEFI Stack | AddMem | SYS_MEM | BsData → EBS 后 Conv | WB |
| `0x5FFD0000–0x5FFF7000` | 0.152 MiB | *(未描述)* | — | — | **未映射** | — |
| `0x5FFF7000–0x5FFFF000` | 32 KiB | Log Buffer | AddMem | SYS_MEM | **RtData** | WB |
| `0x5FFFF000–0x60000000` | 4 KiB | Info Blk | AddMem | SYS_MEM | **RtData** | WB |
| `0x60000000–0x63900000` | **57 MiB** | *(未描述)* | — | — | **未映射** | — |
| `0x63900000–0x67E00000` | **69 MiB** | **DXE Heap** | AddMem | SYS_MEM | **Conv（唯一的空闲内存）** | WB |
| `0x67E00000–DRAM 顶端` | **≈3.38 GiB**（4 GiB 机型，顶 `0x1_40000000`）／**≈5.38 GiB**（6 GiB 机型） | *(未描述)* | — | — | **完全未映射** | — |

### 3.1 汇总账（精确到 0.01 MiB，可复算）

| 类别 | 大小 |
|---|---|
| 窗口 `0x40000000–0x67E00000`（固件"看得见"的全部 DRAM 地址空间） | **638.00 MiB** |
| 其中被描述符表列出的（255.97 进 GCD + 10.00 是 `NoHob`） | 265.97 MiB |
| ├ `EfiReservedMemoryType`（Windows 看见但永不使用） | **177.00 MiB** |
| ├ `EfiBootServices*`（EBS 时释放，可回收） | 9.94 MiB |
| ├ `EfiRuntimeServicesData`（锁死） | 0.035 MiB |
| └ `EfiConventionalMemory` | **69.00 MiB** |
| 完全未描述（未进 MMU、未进 GCD、Windows 完全看不见） | **372.03 MiB** |
| `NoHob`（MMU 映射了、GCD 里没有、不可分配） | 10.00 MiB |
| **EBS 之后理论空闲上限** | **78.94 MiB** |

> 对照：设备物理内存 4 GiB（或 6 GiB）。**Windows 最多能看到 638 MiB 地址空间、最多能拿到 78.94 MiB 内存。** 这不是"RAM 不完整"，是"RAM 基本没交出来"。

### 3.2 附带发现（都不是主因，别在这上面花时间）

1. **`ValidateMemoryMap` 的重叠检查被 `PcdSystemMemoryBase` 短路了**（`MemoryInitPei.c:65`：`if (Address < PcdSystemMemoryBase) continue;`）。所以 `QTIMER(0x0F020000+0x110000)` 包住 `APCS_ALIAS0_GLB(0x0F111000)`、`APSS_ACTPM_WRAP(0x0F500000+0xB0000)` 包住 `OSM_RAIL(0x0F520000)`、`PERIPH_SS(0x04700000+0x200000)` 包住 `UFS UFS REGS(0x04800000)`、`IMEM Base` 包住 `IMEM Cookie Base` 这**四处真实重叠**都静默通过了。它们全在 `0x40000000` 以下的 MMIO 区，对 Windows 只意味着"多几条 MMIO 保留描述符"，无害。
2. **`MemoryMapLib.h:107-110` 把 `WRITE_BACK_XN` 直接 `#define` 成 `WRITE_BACK`**（`UNCACHED_UNBUFFERED_XN` 同理），所谓 "XN" 是名义上的，实际没有 no-execute 语义。这只影响固件自己的页表，Windows 会重建页表，**与本次故障无关**。
3. `DBI Dump` 的 `MemoryType` 写的是 `Conv`，但 `HobOption=NoHob`，DXE 根本收不到这条 HOB —— 这 10 MiB 既不可分配、也不在内存图里（但被 MMU 映射为 UC）。**如果以后想扩堆，`0x56700000–0x57100000` 不是可直接用的空洞**，得先把它改成 `AddMem` 并确认不踩 DBI。

---

## 4. ② 最大连续 EfiConventionalMemory 块估算

### 4.1 静态上限 = 69 MiB（硬数字）

```
唯一的 EfiConventionalMemory 描述符：
  0x63900000 .. 0x67E00000   长度 0x04500000 = 72,351,744 B = 69.00 MiB
前一个字节(0x638FFFFF)之前最近的描述符：0x60000000–0x63900000 是"未映射"(57 MiB)
后一个字节(0x67E00000)之后：完全没有描述符（直通 DRAM 顶端）
→ 无任何相邻空闲块可以合并。最大连续块 = 69 MiB，孤立岛。
```

对比其他候选（**全部更小，且都不与堆相邻**）：

| 候选 | 大小 | 何时可用 | 能否与堆合并 |
|---|---|---|---|
| Sched Heap `0x57100000–0x57500000` | 4 MiB | EBS 后 | 否（前后各是 `DBI Dump`/未映射） |
| UEFI FD `0x5F400000–0x5F700000` | 3 MiB | EBS 后 | 否（后接 1 MiB 空洞） |
| FV Region `0x5F800000–0x5FA00000` | 2 MiB | EBS 后 | 否（前是 1 MiB 空洞、后是 ABOOT FV Reserved） |
| Boot Info `0x45D00000` | 0.125 MiB | EBS 后 | 否（孤立） |
| SEC Heap+Stack+Vectors+PT | ≈0.81 MiB | EBS 后 | 否（`0x5FFD0000` 起空洞） |

### 4.2 现实可用 ≈ 55–62 MiB（估算，给推导）

69 MiB 的堆要在 DXE 阶段被吃掉一部分：

- **镜像**：`Binaries\tb331fc` 下 42 个 `.efi` 合计 **3.09 MiB**（最大 `DALSYSDxe 0.242`、`DisplayDxe 0.238`、`ClockDxe 0.16`），加上本树编译的 Mde/Arm DXE（DxeCore、Variable、ConSplitter、GraphicsConsole、Fat、Xhci、UsbBus/Kb/MassStorage、BdsDxe…）→ 合计约 **6–9 MiB**；
- **DxeCore 池 + ACPI 表 + FAT/UFS/USB 缓冲 + 页表**：约 **3–6 MiB**；
- bootmgr 自身（镜像缓冲、BCD、boot.sdi ≈3–4 MiB、FAT cache）再吃掉几 MiB。

→ **实测之前，最稳的说法是：bootmgr 开始申请 WIM ramdisk 时，手里最多 69 MiB、实际约 55–62 MiB，且必须是连续的一段。**

> 这一段**只能用设备实测确认**（`memmap` / DEBUG 打印 free pages），本任务未做、也不该在这份文档里假装做了。

---

## 5. ③ 274–299 MB ramdisk 会不会分配失败 / 会不会落在"Windows 认为不可用"的区域

先确认启动方式是 **WIM→RAM** 而不是"WIM 直读"：`work\woa\internal-esp\BCD_extracted` 的字符串里同时出现 `\boot\boot.sdi`、`\sources\boot.wim`、`\windows\system32\boot\winload.efi`，即 BCD 走的是 **SDI+WIM ramdisk** 路径 —— bootmgr 必须把 boot.wim **整份**放进 RAM。

### 5.1 "会不会分配失败" → 会，而且是确定性失败

```
需要：274–299 MiB 连续
可用：69 MiB 上限（现实 55–62 MiB）
缺口：≈ 4 倍
```

`AllocatePages(AllocateAnyPages, EFI_SIZE_TO_PAGES(274MB))` 在这种 GCD 下**没有第二条路**可走：

- GCD 里根本没有 274 MiB 的连续空闲区，**连"碎片凑起来"的可能都没有**（总空闲才 78.94 MiB）；
- 未描述区间（372.03 MiB）不在 GCD 里，`AllocatePages` 碰不到它们；
- `DBI Dump` 的 10 MiB 不可分配；
- 没有任何驱动会在运行期补内存图（§2.4）。

→ **bootmgr 的 ramdisk 分配必然返回 `EFI_OUT_OF_RESOURCES`。** 这一点与"20 MB/s 读了 274 MB"是直接冲突的（§6）。

### 5.2 "会不会落在 Windows 认为不可用的区域" → 这个子假设在本固件上**不成立**

这个失败模式需要的前提是：**存在一个 ≥274 MiB、在 GCD 里被标为 `EfiConventionalMemory`、但 Windows 之后会把它排除掉的窗口**。本固件里：

- 唯一的 Conv 窗口只有 69 MiB，凑不出 274 MiB；
- 177 MiB 的 Reserved（`PIL 148 + Display 16 + HYP 6 + ABOOT 2 + FD Reserved 3 + SMEM 2`）从 GCD 起就是 `EfiReservedMemoryType`，`AllocatePages` **压根不会**从里面分配 —— 不存在"分配器把 ramdisk 放进 Reserved"的路径；
- 反过来看：**即便 bootmgr 真的拿到 69 MiB，它落的位置 `0x63900000` 也是完全干净的**（唯一 Conv 区、WB 缓存、无重叠、窗口内），Windows 不会认为它不可用。

→ 所以"ramdisk 落错地方"这条**可以否掉**；真问题是"根本没地方"。

### 5.3 但有一个**二阶**风险必须记下来（不是本次判据，是修复时的坑）

若以后把堆拉大到 ≥300 MiB，有两种写法会制造真正的"落在不可用区域"故障：

1. **压到 `PIL Reserved`/`Display Reserved`/`FD Reserved` 上**（例如简单地把 heap 起点改回 `0x53F00000` 长度给到 `0x0A000000`，就吃掉 `0x53F00000–0x5D000000` 里的 148 MiB PIL + 16 MiB Display）——bootmgr 读得进、winload 之后在 PIL/display 与 ramdisk 重叠处必然炸；
2. **跨过 `0x67E00000` 往真实 DRAM 顶端要内存，但描述符表没同步扩 MMU 映射** —— `MemoryPeim` 只映射描述符里列出的区域（`MemoryInitPei.c:136-146` + `ArmConfigureMmu`），未列出的区间一碰就是 **data abort**（无输出、无蓝屏、停在最后一帧）。

第 2 条正是"若内存图是主因"时最像实机现象的那种形态，判别法见 §8。

---

## 6. 与前提事实的对账：那个不能回避的矛盾

### 6.1 两种说法只能有一个成立

| 说法 | 成立的话意味着 |
|---|---|
| A. 内存图上限 69 MiB（本文 §4，**已证**） | 274–299 MiB 的 ramdisk 不可能被分配 → bootmgr **必然**在读完 WIM 之前失败，**winload.efi 一条指令都不会执行** |
| B. "bootmgr 已把 274–299 MB WIM 读入内存（20 MB/s），之后 winload 卡住" | 274 MB 确实进了 RAM → 与 A 直接矛盾 → 说明**跑的不是这份内存图**，或**这 274 MB 并没有被保留在 RAM 里** |

**这两条不可能同时为真。** 报告不做取舍，而是把判别法留到 §8 —— 因为两者的后续动作完全不同（A → 改内存图；B → 改 ACPI/驱动/MMU 属性）。

### 6.2 三种能自洽的解释（按"我们已掌握证据的倾向"排序）

| # | 解释 | 支持证据 | 反证/待查 |
|---|---|---|---|
| **1** | **"读入内存"是推断而非实测**：确实在 20 MB/s 地读，但读到 ≈55–70 MiB 就因分配失败停下（或 bootmgr 已放弃、屏幕停在 spinner 最后一帧）。所谓"读完 274 MB"是把**文件大小**当成了**已驻留内存量** | 本文 §4 的硬上限；`acpi-win-compat\REPORT.md:519` 明确说"spinner 停住"与"早期 bugcheck 停在最后一帧"**同样兼容**，"不能据此排除" | 需要设备侧确认到底读了多少、失败点在哪 |
| **2** | 设备上跑的不是 `uefi_boot_b_release_v8.img` 这一份（例如某次改动后重编、但 MemoryMapLib 未同步） | — | **证据不支持**：v8 镜像、`uefi_boot_b.img`、11-29 最新 `r3_restore` 三者都是 `0x63900000/69MiB`（§1.2）；11-21 的旧产物才是 `0x5D000000/40MiB`。**注意边界**：这只覆盖本机留存的新旧产物，设备上实际刷的是哪一份，离线无法 100% 确认 |
| **3** | 启动路径其实不是 SDI+WIM ramdisk（例如改成 WIM 直读 / 挂 ISO），因此不需要 274 MB 常驻 | — | **证据不支持**：`internal-esp\BCD_extracted`（11-30 22:53 提取）里 `\boot\boot.sdi` + `\sources\boot.wim` 同时存在，是 SDI ramdisk 路径。**注意边界**：这是已知最新的一份 BCD，之后是否改过未核 |

→ **在离线可查的范围内排除 2、3 之后，只剩解释 1（"274 MB 全驻留"这个前提本身不成立）与"还有我们没看到的第四条路"两种可能。** 这就是为什么 §9 把"先在设备上量一下 free pages"列为第一优先级：它能一次定死。

### 6.3 必须如实写出来的边界

本文所有"能不能分配"的判断都建立在**这张表就是 GCD 的全部**之上（§2.4 已用两条独立证据确认）。但**"DXE 堆在 bootmgr 时刻还剩多少"、"bootmgr 实际申请了多大一块、何时失败"这两件事本文无法离线得到**——它们是 §9 的实验对象，不是本文的结论。文档里不出现"实测"字样会给这两处。

---

## 7. ④ `acpi-win-compat-20261130\REPORT.md` 是否提到内存图 —— 逐条查证

**结论：提到了 `MemoryMapLib`，但只用于 MMIO（GIC）地址对齐，没有做内存图/容量/ramdisk 的任何分析。** 具体位置：

| 行 | 内容 | 与"内存图"的关系 |
|---|---|---|
| 33 | 结论表：`MADT/GTDT/PPTT 三方自洽且与 MemoryMapLib 一致` | 只讲 **MMIO 地址**一致 |
| 255–269（§5.3 「与源码 `MemoryMapLib` 的一致性 —— 完全对上」） | `GICD 0x0F200000` / `GICR 0x0F300000+0x00100000` 与 `MemoryMapLib.c` 对得上，`GICR 1 MiB 正好覆盖 8 核` | **纯 MMIO**，与 DDR 容量无关 |
| 550（§10.3） | 「MADT 与 GICD/GICR 地址和内存映射不一致」→ **已证否** | 同样是 MMIO 地址 |
| 633（§12.1 已证清单） | 再次引用 `MemoryMapLib.c:63-64` 与 `DivarPkg.dsc.inc:46-47` | 同上 |
| 349 | `SRAT` 缺失 → 判定"不需要，单节点 ARM SoC" | 是内存**亲和**，不是容量 |
| 512–556（§10 全部） | 「boot.wim 读完 → spinner 停住」的 ACPI 层归因，只讨论 SMC conduit / GICC TRBE / GTDT MaxUINT64 | **完全没有涉及 ramdisk 分配或可用内存量** |

**所以：那份 42 920 B 的报告没有覆盖本次这个方向**，本文不重复它、也不与它冲突（它自己也写明"没有找到能把责任钉在 ACPI 表上的证据"，§10.3 末段）。

唯一需要交叉引用的一处是它的 §10.1/§0.3：**"spinner 停住"不能区分"内核挂了"和"早期 bugcheck 停在最后一帧"** —— 这条判读纪律同样适用于本文 §8（"停在最后一帧"也可能是 bootmgr 的分配失败画面）。

---

## 8. ⑤ 判据：若"内存图"是主因，症状会是什么

这一节是本文最该被复用的部分。判据分三组：**强支持**、**强否定**、**中性（不可用来定罪）**。

### 8.1 强支持"内存图是主因"（出现任一条即可定罪）

| # | 可观测判据 | 为什么它唯一指向内存图 |
|---|---|---|
| A1 | 失败点在 **bootmgr 阶段**，`winload.efi` **从未开始执行**（屏幕上没有 winload 的 spinner/进度，或 DEBUG 构建里 `winload` 入口断点/打点不出现） | `RamdiskInitialize` 完全在 bootmgr 内完成；**分配不出来的话 winload 根本没机会跑** |
| A2 | bootmgr 报 **`0xC0000017`（`STATUS_NO_MEMORY`）** 一类内存不足错误，或干脆把控制权交回 BDS/菜单 | 这正是 `EFI_OUT_OF_RESOURCES` 从 `AllocatePages` 一路上抛的典型形态 |
| A3 | 屏上**出现过磁盘读取进度**（20 MB/s 那段）**然后进度停住、不再前进**，且停在 ≈55–70 MiB 对应的位置附近 | 进度条到"能分配的最大字节数"处卡死 = 分配撞墙的经典形态；**这一条只要量到停止位置就能一锤定音** |
| A4 | **单变量实验**：同一份固件、同一个 bootmgr，把 boot.wim 换成一个 <60 MiB 的极小 WIM → **能继续往下走**（哪怕下一阶段又挂） | 唯一变量是"要分配多大"，支持 = 内存图是这一层的墙 |
| A5 | 在 UEFI Shell 里 `memmap` 只看到一块 69 MiB 的 `EfiConventionalMemory`（`0x63900000` 起），总空闲 <80 MiB | 与 §3/§4 完全吻合，等于现场复现本文 §4 |

### 8.2 强否定"内存图是主因"（出现任一条，就把内存图降级为"必修的独立缺陷"，另找本次主因）

| # | 可观测判据 | 推论 |
|---|---|---|
| B1 | **`winload.efi` 确实开始执行**（winload 的 spinner / 其后的任何阶段有输出） | 274 MB 真的驻留了 → 与 69 MiB 上限矛盾 → **亲眼所见的固件不是这份内存图**，或 boot 路径不是 SDI ramdisk。此时任何"内存图太小"的论证都必须先解释这件事 |
| B2 | 报错发生在 winload **之后**（`0xC0000001`、`0xC000000E`、`0xC000026C`，或 bugcheck `0x0A/0x1A/0x7A/0x50`） | 说明加载阶段已过，属早期内核/HAL/驱动问题（ACPI 那份报告 §10 的范围） |
| B3 | 换更小的 boot.wim（<60 MiB）后**仍然在同一位置卡死** | 与分配量无关 → 不是内存图 |
| B4 | `memmap` 显示可用内存明显 >200 MiB、且有多块 | 说明这份固件有运行期扩张（`RamManagerDxe` 之类）→ 本文前提不适用 |

> ⚠️ B1 有一个陷阱：`acpi-win-compat\REPORT.md:519` 已经证明"停在最后一帧"不能区分 bugcheck 与真死机。同理，**"看到一个转圈动画"也不足以证明 winload 在跑** —— bootmgr 自己会画进度环。要严格区分 B1/A1，只能靠 DEBUG 构建的串口/屏上打点，不能靠肉眼。

### 8.3 中性、不可用来定罪的观测（避免误判）

| 观测 | 为什么不能定罪 |
|---|---|
| 屏幕停在最后一帧 / 无蓝屏 / 仍通电 | 与"分配失败的报错画面""早期 bugcheck""真死循环"**全部兼容**（同 `REPORT.md:519-520`） |
| 20 MB/s 的读取速率本身偏慢 | 慢读取的可能原因很多（UFS 驱动 PIO、FAT 簇大小、UC 缓冲）；**只有"停止位置"有判据价值，"速率"没有** |
| Windows 报告的总内存不是 4/6 GiB | 只有在 Windows **真正起来**之后才能读到；本故障点之前拿不到这个数。**它是内存图的必然结果，不是证据** |

### 8.4 一句话判据

> **内存图是主因 ⇔ 失败发生在 bootmgr（winload 之前）且能被"要分配的大小"解释**；
> **只要能证明 winload 已经在跑，或换成小 WIM 依旧同样卡住，内存图就不是本次主因**（但它仍然是必须先修的结构性缺陷 —— 不修的话，即使别的坑都填平，Windows 也永远到不了能跑的地步）。

---

## 9. 建议的验证实验（全部**未执行**；按成本从低到高）

| # | 实验 | 成本 | 是否需设备 | 能回答什么 |
|---|---|---|---|---|
| 1 | 把本文 §1.3 的解析脚本跑一遍，与 §3 表逐行比对 | 0（本文已做） | 否 | as-built 内存图（已完成） |
| 2 | 在 v8 的 DXE 里加一行 `DEBUG`：打印 `gBS->GetMemoryMap` 后各 `EfiConventionalMemory` 段与总量（DEBUG 构建，屏上可读） | 重编 | 是（刷 `boot_b`，属另一轮授权） | A5，一次定死 69 MiB 是否就是现场值 |
| 3 | 换一个 <60 MiB 的极小 boot.wim 复跑（**其余一个字节都不改**） | 改映像 | 是 | A4 / B3，单变量区分"分配失败"与"别的原因" |
| 4 | 观察并记录**读取停止位置**（读了多少 MB 停下） | 0（只看屏幕/日志） | 是 | A3，最省的一次定罪机会 |
| 5 | 若确认是内存图：把 `DXE Heap` 扩到覆盖 `0x53F00000–0x67E00000`（**避开 `PIL Reserved` 148 MiB 与 `Display Reserved` 16 MiB**，且必须同步扩 MMU 描述符），再复跑 | 重编+刷 | 是 | 修复路径；注意 §5.3 的两个坑 |

> 实验 5 的边界：`0x53F00000–0x56700000` 是 40 MiB 空洞（原基线堆位），`0x57500000–0x5C000000` 是 75 MiB 空洞，`0x60000000–0x63900000` 是 57 MiB 空洞 —— 三段加起来 172 MiB，**但都被 `Display Reserved(0x5C000000)`/未映射区隔开，不能拼成一块**。真要给 Windows 一块 ≥300 MiB 的连续内存，位置只有 `0x67E00000` 以上（真实 DRAM 顶端），那必须同时扩 MMU 映射、且确认该段没被 QSEE/hyp 占用 —— 这是设计问题，不是改几个常量的事。

---

## 10. 已证 / 推断 / 未证

### 10.1 已证（都能用 §1.3 的命令在本机复算）

1. v8 镜像里的描述符表 = overlay 版 `MemoryMapLib.c`，55 条（§1.2、§2.1）。
2. DDR 基址 `0x40000000`，固件描述的地址窗口止于 `0x67E00000` = **638.00 MiB**（§3）。
3. 窗口内：`Reserved 177.00 MiB` + `Bs* 9.94 MiB` + `RtData 0.035 MiB` + `Conv 69.00 MiB` + `未描述 372.03 MiB` + `NoHob 10.00 MiB`，账目闭合到 638.00 MiB（§3.1）。
4. `EfiConventionalMemory` **只有一块**，`0x63900000–0x67E00000`，69 MiB，无相邻空闲可合并（§4.1）。
5. `RamManagerDxe` 不在 `DXE.inc`、也不在 v8 镜像里 → **无运行期内存图扩张**（§2.4）。
6. 两份 `MemoryMapLib.c` 的差异是 5 处（§2.1）；`Display Reserved` 的 `UNCACHED` 修正在 v8 里生效（二进制 ArmAttributes = 0）。
7. BCD 走 `boot.sdi` + `boot.wim` 的 **SDI ramdisk** 路径 → WIM 需整份驻留（§5）。
8. `acpi-win-compat-20261130\REPORT.md` 只在 §5.3/§10.3/§12.1 引用 `MemoryMapLib` 做 **MMIO/GIC 地址**对齐，**未涉及** DDR 容量、Conventional 内存或 ramdisk（§7）。

### 10.2 推断（有证据，但本机未闭环）

1. **274–299 MiB 的 ramdisk 在本固件上不可能分配成功**（上限 69 MiB，差 4 倍）—— 数学上确定，属"已证 + 一步推论"。
2. bootmgr 时刻实际可用约 **55–62 MiB**（69 MiB 减去 6–9 MiB 镜像、3–6 MiB 池/表/缓冲、几 MiB bootmgr 自身）—— 量级可靠，具体值未测。
3. 兄弟机型（tapas 等同 SoC Divar 平台）也是同一套"小地图"，说明这是**家族性设计**而非 TB331FC 的移植失误 —— 依据是 `tapasPkg\MemoryMapLib.c` 前 40 行；未穷举全部 Divar 机型。
4. 若把堆简单拉大到覆盖 `PIL Reserved`/`Display Reserved`，会出现"读得进、winload 之后炸"的形态（§5.3）—— 属机制推断，未实测。

### 10.3 未证（本文**不**下结论）

1. **"内存图是本次'读完 WIM 后卡住'的直接原因"** —— 与"274 MB 已驻留"这一前提存在硬矛盾（§6.2），本文只给出判别法（§8），不给结论。
2. 设备上实际从堆里分走了多少、bootmgr 在哪个字节处失败（需 §9 实验 2/4）。
3. 该机是 4 GiB 还是 6 GiB（**对本文结论无影响**：固件根本不去 `0x67E00000` 以上，两种容量在固件眼里一样）。
4. `0x67E00000` 以上真实 DRAM 里有哪些区域被 QSEE/hyp/PIL 占用（要做正确的全量内存图必须先摸清这个，属下一步设计工作）。

---

## 11. 文件清单

| 路径 | 说明 |
|---|---|
| `E:\rom\work\woa\boot-cause-20261201\04-memmap.md` | 本文 |
| `E:\rom\TB331FC_UEFI\uefi_boot_b_release_v8.img` | as-built 依据（FD 起于 4096，描述符表起于 FD+0xA0E0） |
| `E:\rom\TB331FC_UEFI\tb331fc_overlay\Platforms\Lenovo\tb331fcPkg\Library\MemoryMapLib\MemoryMapLib.c` | 设备上实际生效的那份 |
| `E:\rom\TB331FC_UEFI\Mu-Silicium\Platforms\Lenovo\tb331fcPkg\Library\MemoryMapLib\MemoryMapLib.c` | 树内基线（40 MiB 堆，**与 v8 不同**） |
| `E:\rom\TB331FC_UEFI\Mu-Silicium\Silicon\Silicium\SiliciumPkg\Library\MemoryInitPeiLib\MemoryInitPei.c` | 描述符表 → HOB → GCD/MMU 的唯一消费者 |
| `E:\rom\TB331FC_UEFI\Mu-Silicium\Platforms\Lenovo\tb331fcPkg\Include\DXE.inc` | 证明 `RamManagerDxe` 未参与构建 |
| `E:\rom\TB331FC_UEFI\Mu-Silicium\Platforms\Xiaomi\tapasPkg\Library\MemoryMapLib\MemoryMapLib.c` | 同 SoC 横向对照 |
| `E:\rom\work\woa\internal-esp\BCD_extracted` | 证明是 SDI+WIM ramdisk 路径 |
| `E:\rom\work\woa\acpi-win-compat-20261130\REPORT.md` | ④ 的查证对象（§5.3 / §10 / §12.1） |

---

*本文边界：只读离线。未连接设备、未刷写、未运行任何上机实验。§9 全部为建议，未执行。*

# 08 · WIM 头 / XML / 资源表对比，以及 bootmgr 到底凭什么选启动镜像

只读离线分析：未连设备、未刷写、未改动任何被分析镜像。
样本：`E:\rom\work\woa\internal-esp\boot_wim_extracted.wim`（原始，298,357,019 B）
对比：`E:\rom\work\woa\winpe-marker-20261130\boot_slim3.wim`（H 实验用重捕获，274,159,371 B）

> **取证事故（必须先看）**：`winpe-marker-20261130\` 整个目录在本次分析进行到一半时被并行进程删除
> （18:12 还在、18:13 `wimlib-imagex info` 成功、18:19–18:20 整目录消失；同盘其它 WIM 哈希不变、
> E: 仍余 41.8 GB，判定为并行 agent 的清理/搬迁，不是磁盘故障）。
> 因此 **boot_slim3.wim 的字节级复读已不可能**。本文对 ④ 的结论建立在两个可复现的替代上：
> ① 删除前已录得的 `wimlib-imagex info` 全文（下表逐字段引用）；
> ② 在本目录 `_wimlab\` 用同样工具、同样参数重做了 13 个对照样本（§7），它们的头结构与 ④ 同类。
> 若原始文件还能从别处取回，直接跑 `python _wim_hdr.py <wim>` 即可补齐 §2 里标「推断」的两格。

---

## 0. 结论（一句话版）

**④ 的纯蓝不是内核崩，是 bootmgr 在「打开 WIM」这一步就把这个 WIM 判成"不可启动"，报
`STATUS_WIM_NOT_BOOTABLE` (0xC0000487)，根本还没走到 winload，更没有内核。**
根因不是"重新捕获导致元数据/资源布局和原始不同"这种模糊说法，而是两个**显式、可修**的字段丢了：

| # | 丢的东西 | 原始 | ④ 重捕获 | 后果 |
|---|---|---|---|---|
| 1 | WIM 头 `dwBootIndex` (offset `0x78`) | `1` | **`0`** | bootmgr 直接返回 `0xC0000487` |
| 2 | boot metadata 资源（头 `0x60` 指向） | 685,446 B / 展开 3,481,688 B | **不存在** | 若绕过 1，仍返回 `0xC0000001` |
| 3 | integrity 表（头 `0x7C`） | 592 B | 不存在 | 对启动无影响（bootmgr 检查路径里不读它） |

**所以 H 实验无效**：它测的不是"删掉 WinSxS 的 PE 能不能起内核"，而是"一个没打启动标记的 WIM 会不会被
bootmgr 拒"。要重做，必须用 `/Bootable`（DISM）或 `--boot`（wimlib）重新捕获，判据是**至少复现 ① 的
logo+转圈阶段**，否则这次上电不构成任何关于内核/内容的证据。配方见 §6。

---

## 1. 取证明细（可复核）

| 文件 | 字节 | mtime | SHA-256 / 备注 |
|---|---|---|---|
| `internal-esp\boot_wim_extracted.wim` | 298,357,019 | 2026-11-30 22:04:08 | `412779D2…B036819FB`（全文：412779D2D7E64FBF40CA340D093430F089DCFC5A7E89B1A4C4D2FA4B036819FB） |
| `win-build\out\boot-pe-lzx-boot1.wim` | 298,357,019 | 2026-11-30 18:01:52 | **与上一行同哈希**（是同一份原始 WIM 的副本，不是重新导出物） |
| `winpe-verify-20261130\extracted\sources\boot.wim` | 298,357,019 | 2026-11-30 22:15:54 | 同上，同哈希 |
| `winpe-marker-20261130\boot_slim3.wim` | 274,159,371 | 2026-12-01 12:42:07 | **已消失**，无哈希；仅有 `wimlib-imagex info` 记录 |

三个 298 MB 样本字节相同，说明 `boot-pe-lzx-boot1.wim` 这一名字容易误导：它并不证明"用 wimlib
重导出后 boot index 保住了"，它就是原始文件本身。

---

## 2. ① WIM 头逐字段对比

结构（MS-WIM，208 B 头）：`0x00 magic` / `0x08 cbSize` / `0x0C version` / `0x10 flags` /
`0x14 chunk` / `0x18 GUID` / `0x28 part,total` / `0x2C image count` / `0x30 offset-table RH` /
`0x48 XML RH` / `0x60 boot-metadata RH` / `0x78 BOOT INDEX` / `0x7C integrity RH` / `0x94..0xD0 保留`。
资源头（RH）= `u64(size:56|flags:8)` + `u64 data_offset` + `u64 uncompressed_size`，共 24 B，
且数据前面 24 B 就是它自己的 RH（`data_offset - 24`）。

| 字段 | 原始（实测） | ④ 重捕获（录得 / 推断） | 判定 |
|---|---|---|---|
| magic | `4D 53 57 49 4D 00 00 00` = `MSWIM\0\0\0` | 同（wimlib 正常打开） | 同 |
| `cbSize` | 208 | 208（推断，wimlib 写出） | 同 |
| `version` | `0x00010D00` (68864) | 68864 | 同 |
| `flags` | `0x00040082` = COMPRESSION｜RP_FIX｜COMPRESS_LZX | 推断 `0x00040082`（本次全部 LZX 捕获实测均为此值） | 同 |
| `chunk` | 32768 | 32768 | 同 |
| GUID | `79af4bda10eced70dc543a0131c1e4e7` | `23c4702580ec5a41bcb13f5b8c54fa60` | 必然不同，无影响 |
| part | 1/1 | 1/1 | 同 |
| image count | 1 | 1 | 同 |
| offset-table RH | flags `0x02` off `0x11C2D151` size 373,100 | 未录得（推断结构同） | — |
| XML RH | flags `0x02` off `0x11C882BD` size 3,086 | 未录得 | — |
| **boot-metadata RH** | flags `0x06` off `0x11B85BCB` size 685,446 / orig 3,481,688 | **缺失（size=0，推断）** | **关键差异** |
| **`dwBootIndex` (0x78)** | **1** | **0** | **关键差异** |
| integrity RH | flags `0x00` off `0x11C88ECB` size 592 | 缺失（wimlib `Attributes` 只有 `Relative path junction`） | 差异（无害） |
| `0x94..0xD0` | 全 0 | 未录得 | — |

`wimlib-imagex info` 原文（删除前录得，逐字）：

```
Path:           E:\rom\work\woa\winpe-marker-20261130\boot_slim3.wim
GUID:           0x23c4702580ec5a41bcb13f5b8c54fa60
Version:        68864
Image Count:    1
Compression:    LZX
Chunk Size:     32768 bytes
Part Number:    1/1
Boot Index:     0            <-- 原始是 1
Size:           274157447 bytes
Attributes:     Relative path junction      <-- 原始还有 Integrity info

Available Images:
Index: 1   Name: Microsoft Windows PE   Description: Microsoft Windows PE
Directory Count: 548     File Count: 4848     Total Bytes: 807565875
Hard Link Bytes: 0       Creation Time: Tue Dec 01 04:42:06 2026 UTC
Architecture: ARM64      Edition ID: WindowsPE   Product Type: WinNT
Major 10  Minor 0  Build 22621  Service Pack Build 1  Service Pack Level 0
WIMBoot compatible: no
（没有 "Flags:" 行 —— 即 XML 里没有 <FLAGS>，原始是 9）
```

推断依据（为什么敢说 boot-metadata 缺失）：本次实测 E8（DISM capture 不带 `/Bootable`）与 E11
（DISM 导出**非启动镜像**）都同时出现 `BOOTIDX=0` + `bootmeta[MISSING]`；反过来一旦打上启动标记
（E3/E5/E10/E13）boot-metadata 必定出现。④ 属于前者，且不带 integrity。**补齐办法见 §6，不必再造原始件。**

---

## 3. ② XML 元数据差异

XML 在 WIM 里只是给工具用的缓存（DISM/wimlib 读它列镜像），**bootmgr 打开 WIM 的那段例程完全不读它**；
而且 XML **没有 BOOTINDEX 字段** —— boot index 只存在于二进制头 `0x78`。所以 XML 差异只能解释"工具看到
什么"，不解释启动行为。

| 元素 | 原始 | ④ 重捕获 | 说明 |
|---|---|---|---|
| `<IMAGE INDEX="1">` | 有 | 有 | 同 |
| `<DIRCOUNT>` | 2676 | 548 | 删 WinSxS 的必然结果 |
| `<FILECOUNT>` | 11758 | 4848 | 少 6910 |
| `<TOTALBYTES>` | 1,606,526,360 | 807,565,875 | 少 ~0.8 GB |
| `<HARDLINKBYTES>` | 741,963,934 | **0** | 重新捕获时硬链接结构没保住，数据被展开成独立副本 |
| `<WIMBOOT>` | `0` | 推断 `0`（`WIMBoot compatible: no`） | 两件都不是 WIMBoot 卷 |
| `<FLAGS>` | **`9`** | **缺失**（wimlib 无 `Flags:` 行） | Microsoft 写的镜像属性，wimlib 捕获不生成；语义未文档化，bootmgr 不读 |
| `<TOTALBYTES>`（`<WIM>` 级） | 298,353,341，排在 `</IMAGE>` **之后** | 未录得 | 只是书写顺序/统计口径差异（DISM 与 wimlib 各自的排版） |
| `<RESOURCES>`（BCD/boot.sdi/bootmgfw.efi/cbmr_driver.efi 四个 `<FILE>`） | 有 | 未录得 | DISM 导出会保留（见 e11/e13），wimlib 捕获不生成（见 e3） |
| `<NAME>/<DESCRIPTION>` | Microsoft Windows PE | Microsoft Windows PE | 同 |

补充一个容易踩的点：**`boot index` 是"整个 WIM"的属性，不是"某张镜像"的属性**。原始 ISO 的
`boot.wim`（2 张镜像）`Boot Index=2` 指 Windows Setup；只导出 index 1（PE）时，导出的新 WIM 里
"那张启动镜像"没被导出，于是新文件 `Boot Index=0` 且 boot metadata 被整块丢弃 —— 这正是本仓库
`win-build\out\boot-pe-lzx-final.wim` 的来历（我实测它 `BOOTIDX=0`、`bootmeta MISSING`），
也是 `PLAN-INTERNAL-WINDOWS-v2.md` 里"被 DISM 导出清成 0"的真实机制：**不是 DISM 有 bug，是导出了非启动镜像。**

---

## 4. ③ 资源表结构（是否 solid / 多资源块）

lookup table（offset-table 资源）= 50 B/条：`u64(size:56|flags:8)` + `u64 offset` + `u64 orig_size` +
`u16 part` + `u32 refcnt` + `20 B SHA-1`。flags：`0x02` METADATA、`0x04` COMPRESSED、`0x08` SPANNED、`0x10` SOLID。

| 样本 | 条目数 | flags 分布 | solid | metadata | 表大小 | 说明 |
|---|---|---|---|---|---|---|
| 原始 `boot_wim_extracted.wim` | 7462 | `0x06`×1、`0x04`×4666、`0x00`×2795 | **0** | 1（=boot metadata 自身） | 373,100 B = 7462×50 | 单块普通 LZX 分块 WIM |
| 重捕获同类（E8/E11 实测） | 同量级（如 E11 474,800 B 表） | 同上，`0x06` 那条消失 | 0 | 0 | — | **唯一结构差异就是少了 boot-metadata 那条资源和头指针** |
| `boot-pe-final.wim`（LZMS/ESD 反例） | 8434 | `0x10` SOLID×8431、`0x06`×1、`0x04`×2 | **8431** | 1 | 421,700 B | 版本号 `0x00000E00`、chunk 131072 —— 见下 |

两个要点：

1. **"solid" 是致命的**。solid（LZMS/ESD，`/Compress:recovery`、`wimlib --solid`）写出的是
   `version=0x00000E00` 的 WIM；而 bootmgr 的版本检查是**精确相等**比较 `0x00010D00`（§5 反汇编
   `0x1009F5E0..0x1009F5EC`），不等就 `0xC0000001`。所以 LZMS 捕获连门都进不去。
2. **重捕获并不会改变资源表形态**：`boot-pe-lzx-final.wim` 的资源偏移（offset-table `0x11C2D151`、
   XML `0x11C882BD`）与原始**逐字节同址**，说明 wimlib 在压缩类型相同时直接搬运原 blob，
   重建的只是头。所以"元数据/资源布局与原始不同"这个假设不成立 —— 布局几乎一样，**差的只是两个显式字段**。

---

## 5. ④ bootmgr 选择启动镜像的依据（BCD + bootmgfw.efi 反汇编）

### 5.1 BCD 里没有"索引"，只有"WIM 路径"

`bcdedit /store internal-esp\BCD_extracted /enum all /v` 实测：

```
Windows Boot Loader
identifier   {7619dcc9-fafe-11d9-b411-000476eba25f}
device       ramdisk=[boot]\sources\boot.wim,{7619dcc8-fafe-11d9-b411-000476eba25f}
path         \windows\system32\boot\winload.efi
osdevice     ramdisk=[boot]\sources\boot.wim,{7619dcc8-fafe-11d9-b411-000476eba25f}
winpe        Yes
Device options
identifier              {7619dcc8-fafe-11d9-b411-000476eba25f}
ramdisksdidevice        boot
ramdisksdipath          \boot\boot.sdi
```

BCD 里没有任何"用 WIM 第几张镜像"的元素。选哪张，**只能来自 WIM 自己的头**。

### 5.2 bootmgfw.efi 里的 WIM 打开例程（ARM64，`_work\bootmgfw.disasm.txt`）

函数 `0x1009F4F8`（前 4 条是 prologue，主体从 `0x1009F4FC`），关键片段：

```
1009f518  str   xzr,[sp,#0x10]
1009f51c  mov   w22,w0                  ; arg0 = 设备号
1009f52c  bl    0x100ac6e8              ; 打开设备/取句柄
1009f538  ldr   w24,0x1009fe10          ; = 0xC0000017 (STATUS_NO_MEMORY)，分配失败用
1009f548  mov   w3,#0xd0                ; 0xD0 = 208 = WIM 头长度
1009f558  bl    0x100acca0              ; 读 208 B 头到 [sp+0x28]
1009f59c  ldr   x9,0x1009fe08           ; 字面量 "MSWIM\0\0\0"（8 B 逐字节比较，见 0x1009F5B8 循环）
1009f5d4  ldr   w8,[sp,#0x30]           ; 头+0x08 cbSize
1009f5d8  cmp   w8,#0xd0                ; 必须 208
1009f5e0  ldr   w8,[sp,#0x34]           ; 头+0x0C dwVersion
1009f5e4  ldr   w9,0x1009fe14           ; = 0x00010D00
1009f5e8  cmp   w8,w9                   ; 版本必须精确相等
1009f5f0  cbnz  w1,0x1009f620           ; w1 = 设备表项 flags & 0x10 → 置位则跳过下面三道检查
1009f5f4  ldr   w8,[sp,#0xa0]           ; 头+0x78 = dwBootIndex
1009f5f8  cbnz  w8,0x1009f604           ; BootIndex != 0 才继续
1009f5fc  ldr   w19,0x1009fe18          ; = 0xC0000487  ← BootIndex==0 的返回值
1009f600  b     0x1009f66c              ; return
1009f604  ldr   x8,[sp,#0x98]           ; 头+0x70 = boot-metadata.uncompressed_size
1009f608  mov   x9,#0x100000000         ; 4 GiB
1009f60c  cmp   x8,x9                   ; > 4GiB → 0x1009F668(0xC0000001)
1009f614  cbz   x8,0x1009f668           ; ==0（即没有 boot metadata）→ 0xC0000001
1009f618  ldr   x8,[sp,#0x90]           ; 头+0x68 = boot-metadata.data_offset
1009f61c  cbz   x8,0x1009f668           ; 偏移为 0 → 0xC0000001
1009f620  ...  分配并解析（0x100a0770 / 0x100a0868）
```

常量池 `0x1009FE08` 实测（前 24 字节）：

```
4d 53 57 49 4d 00 00 00   "MSWIM\0\0\0"
17 00 00 c0               0xC0000017
00 0d 01 00               0x00010D00   (WIM 版本)
87 04 00 c0               0xC0000487   <-- BootIndex==0 时返回
00 00 00 00
```

`0xC0000487` 在 Windows SDK `\shared\ntstatus.h` 里就是：

```
// MessageId: STATUS_WIM_NOT_BOOTABLE
// MessageText:
// The specified Windows Image (WIM) is not marked as bootable.
#define STATUS_WIM_NOT_BOOTABLE          ((NTSTATUS)0xC0000487L)
```

### 5.3 归纳

```
bootmgr 打开 \sources\boot.wim：
  魔数 "MSWIM\0\0\0"  ── 不符 → 0xC0000001
  cbSize == 0xD0       ── 不符 → 0xC0000001
  dwVersion == 0x00010D00 ── 不符（含 solid/LZMS 的 0x00000E00）→ 0xC0000001
  dwBootIndex != 0     ── 等于 0 → 0xC0000487 STATUS_WIM_NOT_BOOTABLE
  boot-metadata 资源存在且 0 < orig_size <= 4 GiB ── 否则 → 0xC0000001
  → 之后才按 dwBootIndex 取镜像、按 boot metadata 取文件，最后才轮到 winload
```

一处保留：`0x1009F5F0` 那个 `设备表项 flags & 0x10` 的开关，从本次反汇编无法确定它对应哪种设备类型；
若它在本机的 `ramdisk=…boot.wim` 路径上是置位的，则上面三道检查会被跳过。**但这一支无论走不走，
都不影响 §0 的结论**：① 有效启动标记 → 走到 logo+转圈；④ 无效标记 → 秒级纯蓝；而"秒级纯蓝"发生在
winload 之前，本来就不可能是内核崩。要证伪这条，只需一次实测：把 ④ 的内容用 §6 参数重捕获，
若届时能到 logo+转圈，说明失败点确实是 WIM 门禁；若仍秒级纯蓝，再另查（那时也仍然不是内核，
而是 bootmgr/winload 别的分支）。

---

## 6. ⑤ 结论 + 「怎么捕获才等价」

### 6.1 能用吗

- **现在这个 274 MB 重捕获 WIM：不能当启动镜像用。** 缺 `BootIndex≠0` 与 boot-metadata，
  bootmgr 在 §5.3 的门禁处就拒收（`0xC0000487` / `0xC0000001`），与"内容对不对"无关。
  ④ 的纯蓝因此不能作为"H 实验无效"以外的任何结论。
- **打好标记以后：可以。** 本次实测 E3/E5/E10/E13 都同时得到 `BOOTIDX=1` + boot-metadata，
  失败点才会被推到 ① 已经到达的 logo+转圈那一层，实验才回到"比较内容/驱动"的层面。

### 6.2 推荐配方（DISM，与微软写出的镜像同构）

```bat
:: 1) 从目录直接捕获（PE 根目录）
dism /Capture-Image /ImageFile:D:\out\boot.wim /CaptureDir:D:\pe-root ^
     /Name:"Microsoft Windows PE" /Description:"Microsoft Windows PE" ^
     /Compress:max /Bootable /CheckIntegrity

:: 2) 或从已有 WIM 重新导出（只保留一张镜像时）
dism /Export-Image /SourceImageFile:D:\src\boot.wim /SourceIndex:1 ^
     /DestinationImageFile:D:\out\boot.wim /Compress:max /Bootable /CheckIntegrity
```

- `/Compress:max` = LZX（`version` 保持 `0x00010D00`）。**不要 `/Compress:recovery`**（LZMS/solid，
  `version=0x00000E00`，见 §4）。
- `/Bootable`：官方释义"Use /Bootable to mark a Windows PE volume image as able to be booted."
  它同时写 `dwBootIndex` 与 boot-metadata 资源（E5 实测：`BOOTIDX=1`、bootmeta 498/1344 B）。
- `/CheckIntegrity` 只为对齐原始（592 B 的 integrity 表）；bootmgr 不校验它，可省。
- **导出"非启动镜像"时 `/Bootable` 必须显式给**：否则新 WIM 的 `BootIndex=0` 且 boot-metadata 整块消失
  （E11 实测；`boot-pe-lzx-final.wim` 就是这么来的）。

### 6.3 wimlib 等价写法

```bat
:: capture
wimlib-imagex capture D:\pe-root boot.wim "Microsoft Windows PE" "Microsoft Windows PE" --compress=LZX --boot --check
:: export
wimlib-imagex export src.wim 1 boot.wim --compress=LZX --boot --check
:: 事后给一个"没打标记"的已有 WIM 补标记（会一并重建 boot metadata，实测 E10 有效）
wimlib-imagex info boot.wim --boot
```

注意两个坑：
1. `wimlib-imagex info <wim> --boot` 是**真改写文件**（会追加 boot-metadata 资源），不是只改头字节；
   实测 E8(0/缺) → E10(`BOOTIDX=1` + bootmeta 494/1344)。
2. 用十六进制编辑器手改 `0x78` 不行：boot-metadata 仍然缺，bootmgr 下一步就是 `0xC0000001`。

### 6.4 出厂自检（上机前必须全绿）

```bat
wimlib-imagex info boot.wim
  期望：Image Count=1  Boot Index=1  Compression=LZX  Version=68864  Architecture=ARM64
        有 winload.efi / cmd.exe（内容检查）
python _wim_hdr.py boot.wim
  期望：BOOTIDX=1
        rh_bootmeta[present size>0 orig 在 (0,4GiB]]
        rh_offtbl[present] rh_xml[present]
        version=0x10d00  （不是 0xe00）
wimlib-imagex dir boot.wim 1 --path='\Windows\System32\Boot'
  期望：\Windows\System32\Boot\winload.efi
```

（`_wim_hdr.py` 与逐字段全文版 `_wim_probe.py` 都在本目录，只读、不写被查文件。）

### 6.5 重做 H 实验的判据

1. 用 6.2 捕获并 6.4 自检通过；
2. 上机后**必须至少复现 ① 的 logo+转圈**，才算"bootmgr 接受、winload 已起"，此时蓝/黑才有内容语义；
3. **记录计时**：①是"永久转圈"，②③是"几秒"，④的秒数要单独记。秒级失败一律按"未进入内核"处理；
4. 若想同时排除"WinSxS 删除破坏内容"，更稳的做法是用**同一份未删 WinSxS 的源**做一次 `/Bootable`
   重捕获当对照组（原始 `boot_wim_extracted.wim` 本身就是这个对照，且它已能到 logo+转圈）。

---

## 7. 实验台账（本目录 `_wimlab\`，全部本地生成，未连设备）

| # | 命令要点 | BOOTIDX | boot-metadata | integrity | 文件字节 | 结论 |
|---|---|---|---|---|---|---|
| 原始 | — | 1 | 685,446 / 3,481,688 | 592 B | 298,357,019 | 基准 |
| E1 | `wimlib export … --boot --compress=LZX` | 1 | 685,446 / 3,481,688（沿用） | 无 | 298,356,427 | 导出保留启动性 |
| E2 | `dism /Export-Image … /Compress:max /Bootable` | 1 | 685,446 / 3,481,688 | 无 | 298,356,427 | 同上；原始 integrity 被丢 |
| E6 | 同 E2 但**不带** `/Bootable` | 1 | 685,446 / 3,481,688 | 无 | 298,356,427 | **源本身可启动时，导出会保留标记** |
| E7 | E6 副本 + `info --boot` | 1 | 已存在 | 无 | 298,356,427 | 幂等（"already marked"） |
| E3 | `wimlib capture … --boot`（小样本） | 1 | 474 / 1,376 | 无 | 1,666 | 捕获时生成 boot metadata |
| E5 | `dism /Capture-Image … /Bootable` | 1 | 498 / 1,344 | 无 | 1,672 | 同上 |
| E4 | `wimlib capture … --boot --wimboot` | 1 | 482 / 1,376 | 无 | 1,714 | XML 多 `<WIMBOOT>1</WIMBOOT>` |
| E8 | `dism /Capture-Image …`（**无** `/Bootable`） | **0** | **缺失** | 无 | 1,668 | ← ④ 的指纹 |
| E9 | `wimlib capture …`（**无** `--boot`） | **0** | **缺失** | 无 | 1,664 | 同上 |
| E10 | E8 副本 + `info --boot` | 1 | 494 / 1,344（重建） | 无 | 1,668 | 事后补救有效 |
| E11 | 从微软 2 镜像 `boot.wim`（bootidx=2）导出 **index 1（非启动镜像）** | **0** | **缺失** | 无 | 452,295,045 | ← 复现 `boot-pe-lzx-final.wim` 的来历 |
| E12 | 同上导出 **index 2（启动镜像）** | 1 | 903,202 / 4,791,240（沿用） | 无 | 466,239,752 | 启动镜像跟着走 |
| E13 | 同上导出 index 1 + **`/Bootable`** | 1 | 899,884 / 4,777,752（**重建**） | 无 | 452,295,045 | 显式标记会重建表（表落在源 WIM 的空洞里，故大小与 E11 相同） |

（`boot-pe-final.wim`：LZMS/solid，`version=0x00000E00`，8431 条 SOLID → bootmgr 版本检查即拒，`0xC0000001`。）

---

## 8. 边界与未证事项

1. **④ 的原始 WIM 已被删除**，§2 中标「推断」的两格（flags、boot-metadata）来自同类样本实测 +
   工具行为，不是对该文件的直接读取。取回文件后一条命令即可补实。
2. `0x1009F5F0` 的 `flags & 0x10` 开关语义未定（见 §5.3 保留），不影响本文结论。
3. 本文不解释 ① 为什么"logo+转圈永久不停" —— 那是 bootmgr 接受 WIM 之后的问题（驱动/显示/存储），
   属于 04/05/11 的范畴；本文只负责"bootmgr 是否接受这个 WIM"。
4. `STATUS_WIM_NOT_BOOTABLE` 的数值来自本机 SDK `ntstatus.h`，与 bootmgfw 常量池一致；但设备上实际
   报错界面是否显示该码，本机无法验证（④ 是无字纯蓝）。
5. 全部实验只操作了 `E:\rom\work\woa\boot-cause-20261201\_wimlab\` 下的新文件与 `_wimlab\a/b.wim`
   副本；原始 WIM 只读打开，哈希未变（§1）。≥100 MB 的对照件（E1/E2/E6/E7/E11/E12/E13）在录完数字后
   已删除（省 ~2.2 GB），可用 §6 命令原样重生；只留 ≤2 KB 的 E3/E4/E5/E8/E9/E10 供结构复核。

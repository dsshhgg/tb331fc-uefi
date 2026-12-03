# t1b — MemoryMapLib.c 保留区补丁：可直接粘贴的最终形态 + 冲突自检

> 上游任务：t1（tapasPkg vs tb331fcPkg）。本文件是 t1 §5.1 那 5 条描述符的"可执行化"版本。
> 基准文件：`tb331fc_overlay/Platforms/Lenovo/tb331fcPkg/Library/MemoryMapLib/MemoryMapLib.c`
> （6279 B，md5 `745c3a66dca6680cefc69c8fc8f8457e`，= WSL `ub:/root/woa/uefi-tb128fu/...` 同一文件）。
> 严格只读产出：本文件只给代码与判据，**没有改任何源码、没有碰设备**。

---

## 0. 结论摘要

| 项 | 结果 |
|---|---|
| 新增描述符数 | **4 条**（`AOP/SecApps`、`CDSP Secure`、`LAST LOG`、`Removed/TZ Apps`）+ **1 条改长度**（`PIL Reserved` 0x09400000 → 0x0B800000） |
| 与现有全部描述符的重叠 | **0 处**（22 条 DDR 描述符两两区间检查，见 §2） |
| 点名核对 ① `LAST LOG` vs `Display Reserved` | Display 止于 `0x5D000000`，LAST LOG 从 `0x5D000000` 起 → **恰好相邻，零重叠** |
| 点名核对 ② `PIL` 尾 vs `DBI Dump`/`Sched Heap` | PIL 止于 `0x56300000`，`DBI Dump` 起于 `0x56700000` → **正好 4,096 KiB 空洞**（0x56300000–0x56700000），会被 RamManagerDxe 补成 conv；**可接受**（该段在本机 DT 里没有任何节点，是真空闲 DDR），且它会和 `DBI Dump`（NoHob，无 HOB）那 10 MB 合并成一段 14,336 KiB |
| conv 总变化（相对同一时刻） | **−132,992 KiB = −129.875 MiB**（AOP 2,944 + CDSP 30,720 + PIL 36,864 + LAST LOG 4,096 + Removed 58,368） |
| 5 GiB 大连块 | **完全不受影响**：`0x80000000 + 5,242,880 KiB`、`0x100000000 + 3,145,728 KiB` 照旧（所有新增项都 ≤ `0x67E00000`） |
| DXE 堆 | 不动：`0x63900000 + 0x04500000` |
| 硬约束 | 不要给 `0x80000000` 以上加任何描述符（会切碎 5 GiB 连块，12-01 的 L5 立即复发） |

---

## 1. 最终可粘代码

### 1.1 编辑位置（对 6279 B 那份文件）

| 动作 | 位置 | 说明 |
|---|---|---|
| 改长度 | **第 12 行** | `{"PIL Reserved", 0x4AB00000, 0x09400000, …}` → `0x0B800000` |
| 插入 | **第 10 行之后 / 第 11 行之前**（`Boot Info` 与 `SMEM` 之间） | `AOP/SecApps` |
| 插入 | **第 11 行之后 / 第 12 行之前**（`SMEM` 与 `PIL Reserved` 之间） | `CDSP Secure` |
| 插入 | **第 16 行之后 / 第 17 行之前**（`Display Reserved` 与 `UEFI FD` 之间） | `LAST LOG` + `Removed/TZ Apps` 两条 |
| 不动 | 第 9、13、14、15、18–26 行 | 其余 DDR 描述符一字不改 |

> 顺序说明：数组本身**不是**按地址升序（`DXE Heap 0x63900000` 就在第 13 行、`DBI Dump 0x56700000` 后面），因为 `RamManagerDxe` 在 `RamManager.c:210` 会 `PerformQuickSort` 后的 EFI memory map 上算空洞，**数组顺序不影响结果**。上面选的插入位置只是让"地址相邻的条目排在一起"便于 review。

### 1.2 完整块（替换原第 9–26 行，22 行，可直接整段粘贴；列对齐沿用原文件的地址列=第 28 列）

```c
  // DDR Regions (from TB331FC stock xbl.elf uefiplat.cfg)
  {"HYP",                   0x45700000, 0x00600000, AddMem, SYS_MEM, SYS_MEM_CAP, Reserv, WRITE_BACK_XN},
  {"Boot Info",             0x45D00000, 0x00020000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK_XN},
  {"AOP/SecApps",           0x45D20000, 0x002E0000, AddMem, MEM_RES, WRITE_COMBINEABLE,   Reserv, UNCACHED_UNBUFFERED_XN},
  {"SMEM",                  0x46000000, 0x00200000, AddMem, MEM_RES, WRITE_COMBINEABLE,   Reserv, UNCACHED_UNBUFFERED_XN},
  {"CDSP Secure",           0x46200000, 0x01E00000, AddMem, MEM_RES, WRITE_COMBINEABLE,   Reserv, UNCACHED_UNBUFFERED_XN},
  {"PIL Reserved",          0x4AB00000, 0x0B800000, AddMem, MEM_RES, WRITE_COMBINEABLE,   Reserv, UNCACHED_UNBUFFERED_XN},
  {"DXE Heap",              0x63900000, 0x04500000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK},
  {"DBI Dump",              0x56700000, 0x00A00000, NoHob,  MMAP_IO, INITIALIZED, Conv,   UNCACHED_UNBUFFERED_XN},
  {"Sched Heap",            0x57100000, 0x00400000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK_XN},
  {"Display Reserved",      0x5C000000, 0x01000000, AddMem, MEM_RES, SYS_MEM_CAP, Reserv, UNCACHED_UNBUFFERED_XN},
  {"LAST LOG",              0x5D000000, 0x00400000, AddMem, SYS_MEM, SYS_MEM_CAP, Reserv, WRITE_BACK_XN},
  {"Removed/TZ Apps",       0x60000000, 0x03900000, AddMem, MEM_RES, WRITE_COMBINEABLE,   Reserv, UNCACHED_UNBUFFERED_XN},
  {"UEFI FD",               0x5F400000, 0x00300000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK},
  {"FV Region",             0x5F800000, 0x00200000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK_XN},
  {"ABOOT FV",              0x5FA00000, 0x00200000, AddMem, SYS_MEM, SYS_MEM_CAP, Reserv, WRITE_BACK},
  {"FD Reserved",           0x5FC00000, 0x00300000, AddMem, SYS_MEM, SYS_MEM_CAP, Reserv, WRITE_BACK},
  {"SEC Heap",              0x5FF00000, 0x0008C000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK_XN},
  {"CPU Vectors",           0x5FF8C000, 0x00001000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK},
  {"MMU PageTables",        0x5FF8D000, 0x00003000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK_XN},
  {"UEFI Stack",            0x5FF90000, 0x00040000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK_XN},
  {"Log Buffer",            0x5FFF7000, 0x00008000, AddMem, SYS_MEM, SYS_MEM_CAP, RtData, WRITE_BACK_XN},
  {"Info Blk",              0x5FFFF000, 0x00001000, AddMem, SYS_MEM, SYS_MEM_CAP, RtData, WRITE_BACK_XN},
```

### 1.3 最小 patch 视图（只想 `git apply`/手改时用）

```diff
@@ 第 10 行之后插入（Boot Info 与 SMEM 之间）
+  {"AOP/SecApps",           0x45D20000, 0x002E0000, AddMem, MEM_RES, WRITE_COMBINEABLE,   Reserv, UNCACHED_UNBUFFERED_XN},
@@ 第 11 行之后插入（SMEM 与 PIL Reserved 之间）
+  {"CDSP Secure",           0x46200000, 0x01E00000, AddMem, MEM_RES, WRITE_COMBINEABLE,   Reserv, UNCACHED_UNBUFFERED_XN},
@@ 第 12 行
-  {"PIL Reserved",          0x4AB00000, 0x09400000, AddMem, MEM_RES, WRITE_COMBINEABLE,   Reserv, UNCACHED_UNBUFFERED_XN},
+  {"PIL Reserved",          0x4AB00000, 0x0B800000, AddMem, MEM_RES, WRITE_COMBINEABLE,   Reserv, UNCACHED_UNBUFFERED_XN},
@@ 第 16 行（Display Reserved）之后插入两条
+  {"LAST LOG",              0x5D000000, 0x00400000, AddMem, SYS_MEM, SYS_MEM_CAP, Reserv, WRITE_BACK_XN},
+  {"Removed/TZ Apps",       0x60000000, 0x03900000, AddMem, MEM_RES, WRITE_COMBINEABLE,   Reserv, UNCACHED_UNBUFFERED_XN},
```

### 1.4 三个容易写错的字面量（务必逐字对）

- `LAST LOG` 长度是 **`0x00400000`（4 MiB）**，不是 `0x00040000`（256 KiB）——差 16 倍。
- `PIL Reserved` 新长度是 **`0x0B800000`**（→ `0x56300000`），不是 `0x0B080000` / `0x0B270000`。
- `Removed/TZ Apps` 是 **`0x60000000` + `0x03900000`**（→ `0x63900000`，正好接 DXE 堆）。

### 1.5 改哪里（避免被覆盖）

- **改 `tb331fc_overlay/Platforms/Lenovo/tb331fcPkg/Library/MemoryMapLib/MemoryMapLib.c`**。
- 不要只改 `Mu-Silicium/Platforms/Lenovo/...` 或 WSL `/root/woa/uefi-tb128fu/Platforms/Lenovo/...`：`build_in_wsl.sh` 每次构建都会 `cp -r .../tb331fc_overlay/Platforms/Lenovo Platforms/` **用 overlay 覆盖**，只改树内那份会在下一次构建时被抹掉。
- 改完自检：`wc -c` 应由 6279 变成约 6,700+ B；`md5sum` 与 overlay 一致。

---

## 2. 冲突自检（与现有全部描述符逐条比对）

### 2.1 补丁后 22 条 DDR 描述符的精确区间

| # | 名称 | 起 | 止 | 长度 | 类型 / 缓存 |
|---|---|---|---|---|---|
| 1 | HYP | `0x45700000` | `0x45D00000` | 6,144 KiB | SYS_MEM / Reserv / WRITE_BACK_XN |
| 2 | Boot Info | `0x45D00000` | `0x45D20000` | 128 KiB | SYS_MEM / BsData / WRITE_BACK_XN |
| 3 | **AOP/SecApps** | `0x45D20000` | `0x46000000` | 2,944 KiB | MEM_RES / Reserv / UNCACHED_UNBUFFERED_XN |
| 4 | SMEM | `0x46000000` | `0x46200000` | 2,048 KiB | MEM_RES / Reserv / UNCACHED_UNBUFFERED_XN |
| 5 | **CDSP Secure** | `0x46200000` | `0x48000000` | 30,720 KiB | MEM_RES / Reserv / UNCACHED_UNBUFFERED_XN |
| 6 | PIL Reserved（改长） | `0x4AB00000` | `0x56300000` | 188,416 KiB | MEM_RES / Reserv / UNCACHED_UNBUFFERED_XN |
| 7 | DXE Heap | `0x63900000` | `0x67E00000` | 70,656 KiB | SYS_MEM / Conv / WRITE_BACK |
| 8 | DBI Dump | `0x56700000` | `0x57100000` | 10,240 KiB | MMAP_IO / **NoHob** / Conv（不进 HOB → 运行时是 conv 空洞） |
| 9 | Sched Heap | `0x57100000` | `0x57500000` | 4,096 KiB | SYS_MEM / BsData / WRITE_BACK_XN |
| 10 | Display Reserved | `0x5C000000` | `0x5D000000` | 16,384 KiB | MEM_RES / Reserv / UNCACHED_UNBUFFERED_XN |
| 11 | **LAST LOG** | `0x5D000000` | `0x5D400000` | 4,096 KiB | SYS_MEM / Reserv / WRITE_BACK_XN |
| 12 | **Removed/TZ Apps** | `0x60000000` | `0x63900000` | 58,368 KiB | MEM_RES / Reserv / UNCACHED_UNBUFFERED_XN |
| 13 | UEFI FD | `0x5F400000` | `0x5F700000` | 3,072 KiB | SYS_MEM / BsData / WRITE_BACK |
| 14 | FV Region | `0x5F800000` | `0x5FA00000` | 2,048 KiB | SYS_MEM / BsData / WRITE_BACK_XN |
| 15 | ABOOT FV | `0x5FA00000` | `0x5FC00000` | 2,048 KiB | SYS_MEM / Reserv / WRITE_BACK |
| 16 | FD Reserved | `0x5FC00000` | `0x5FF00000` | 3,072 KiB | SYS_MEM / Reserv / WRITE_BACK |
| 17 | SEC Heap | `0x5FF00000` | `0x5FF8C000` | 560 KiB | SYS_MEM / BsData / WRITE_BACK_XN |
| 18 | CPU Vectors | `0x5FF8C000` | `0x5FF8D000` | 4 KiB | SYS_MEM / BsData / WRITE_BACK |
| 19 | MMU PageTables | `0x5FF8D000` | `0x5FF90000` | 12 KiB | SYS_MEM / BsData / WRITE_BACK_XN |
| 20 | UEFI Stack | `0x5FF90000` | `0x5FFD0000` | 256 KiB | SYS_MEM / BsData / WRITE_BACK_XN |
| 21 | Log Buffer | `0x5FFF7000` | `0x5FFFF000` | 32 KiB | SYS_MEM / RtData / WRITE_BACK_XN |
| 22 | Info Blk | `0x5FFFF000` | `0x60000000` | 4 KiB | SYS_MEM / RtData / WRITE_BACK_XN |

**两两重叠检查：0 处**（方法：把 22 条解析成 `[Start, End)` 后排序，对全部 231 对做 `A.Start < B.End && B.Start < A.End`，结果为空）。

### 2.2 相邻/间隔边界逐项（关键 6 条）

| 边界 | 前一段止 | 后一段起 | 间隔 | 判定 |
|---|---|---|---|---|
| HYP → Boot Info | `0x45D00000` | `0x45D00000` | 0 | 相邻，不重叠 |
| Boot Info → AOP/SecApps | `0x45D20000` | `0x45D20000` | 0 | 相邻，不重叠 |
| AOP/SecApps → SMEM | `0x46000000` | `0x46000000` | 0 | 相邻，不重叠 |
| SMEM → CDSP Secure | `0x46200000` | `0x46200000` | 0 | 相邻，不重叠 |
| **Display Reserved → LAST LOG** | `0x5D000000` | `0x5D000000` | **0** | **恰好相邻，零重叠（点名核对 ① 通过）** |
| **PIL 尾 → DBI Dump** | `0x56300000` | `0x56700000` | **4,096 KiB** | **空洞（点名核对 ②，见 §3.2）** |
| Info Blk → Removed/TZ Apps | `0x60000000` | `0x60000000` | 0 | 相邻，不重叠 |
| Removed/TZ Apps → DXE Heap | `0x63900000` | `0x63900000` | 0 | 相邻，不重叠（这正是"堆紧接 TZ 之后"的原设计） |

### 2.3 补丁后仍为 conv 的空洞（`0x40000000..0x67E00000` 窗口内）

| 空洞 | 大小 | 说明 |
|---|---|---|
| `0x40000000..0x45700000` | 89,088 KiB | stock `uefiplat.cfg` 的 "Kernel" 段，两版都没描述（有意保留） |
| `0x48000000..0x4AB00000` | 44,032 KiB | CDSP secure 之后到 PIL 之前的真空闲 DDR |
| `0x56300000..0x56700000` | 4,096 KiB | **PIL 尾空洞**（点名核对 ②，可接受） |
| `0x56700000..0x57100000` | 10,240 KiB | `DBI Dump` 是 `NoHob` → 无 HOB → 运行时也表现为 conv（与上面 4 MB 合并成 14,336 KiB 一块） |
| `0x57500000..0x5C000000` | 76,800 KiB | Sched Heap 之后到 Display 之前的空闲 DDR |
| `0x5D400000..0x5F400000` | 32,768 KiB | LAST LOG 之后到 UEFI FD 之前 |
| `0x5F700000..0x5F800000` | 1,024 KiB | UEFI FD 到 FV Region 之间 |
| `0x5FFD0000..0x5FFF7000` | 156 KiB | UEFI Stack 到 Log Buffer 之间 |
| `0x67E00000..0x7CC00000` | 342,016 KiB | 堆之后的空闲 DDR（不变） |
| `0x80000000..0x100000000` | 5,242,880 KiB | **5 GiB 大连块（必须保住）** |
| `0x100000000..0x1C0000000` | 3,145,728 KiB | 第二排内存（不变） |

补丁前同一时刻的 conv 合计约 5,980,752 KiB（见 exp16 日志 `conv_total_kb`），补丁后应约 **5,847,760 KiB**（−132,992 KiB）。

---

## 3. 队长点名的两项核对（展开）

### 3.1 `LAST LOG 0x5D000000+0x00400000` vs `Display Reserved 0x5C000000+0x01000000`

- Display Reserved：`0x5C000000 + 0x01000000` = **止于 `0x5D000000`**（不含）。
- LAST LOG：**起于 `0x5D000000`**，`+0x00400000` = **止于 `0x5D400000`**。
- ⇒ **严格相邻：`End(Display) == Start(LAST LOG)`，交集为空**。与 tapas 上游的排布完全一致（tapas 的 `Display Reserved` 紧接 `LAST LOG`，见 `tapasPkg/.../MemoryMapLib.c:15-16`）。
- ⇒ 副作用（预期）：原本 `0x5D000000..0x5F400000` 一整块 36,864 KiB 的 conv 会被切成 `0x5D400000..0x5F400000` = 32,768 KiB；即 **−4,096 KiB**，符合总账。
- ⚠️ 若误写成 `0x00040000`（256 KiB），则 `0x5D040000..0x5F400000` 的 conv 只减少 256 KiB，几乎等于没修，且日志判据会显示 `0x5D040000` 这种"看着像改了"的假象。

### 3.2 `PIL Reserved` 改到 `0x56300000` 后的 4 MB 空洞

- PIL：`0x4AB00000 + 0x0B800000` = **止于 `0x56300000`**。
- `DBI Dump`：`0x56700000 + 0x00A00000` → 起于 `0x56700000`。
- 空洞：`0x56300000..0x56700000` = **4,096 KiB**，会被 `RamManagerDxe` 补成 `EfiConventionalMemory`。
- **可接受性判定：可以接受**，三条理由：
  1. 本机 DT 在 `0x55D17000`（video_region 尾）到 `0x5C000000`（display）之间**没有任何 `reserved-memory` 节点**（`vboot_work\fdt0.dts:563-567` 之后直接到 `:611` 的 secure_display 动态池）⇒ 这 4 MB 是真空闲 DDR，做 conv 不会撞任何 carveout。
  2. 它与 `DBI Dump`（`NoHob`，无 HOB）的 10 MB 在运行时会**合并成一块 14,336 KiB 的 conv**，不会被切成碎片。
  3. 4 MB 的碎片对 ramdisk（要 274–299 MB 连续块）没有影响：ramdisk 用的是 `0x80000000` 的 5 GiB 连块。
- 代价说明（诚实记账）：`0x0B800000` 是 topaz 的保守值，它把 `0x55D17000..0x56300000` 这 **≈5.6 MB 纯空闲 DDR 也一并保留**了。若想"只保留有证据的部分"，可用 DT 精确值 **`0x0B270000`**（`0x4AB00000+0xB270000 = 0x55D70000`，与旧版 `uefi-tb128fu` 一行一致），代价是空洞变成 `0x55D70000..0x56700000` ≈ **17 MB**。两者都安全；**建议按已和 t5 对齐的 `0x0B800000` 走**，把精确版作为备选记录。

---

## 4. 改完后的预期运行时 map 与验证判据

### 4.1 应"由 conv 变 Reserv"的段

| 段 | 补丁前（exp16 实测） | 补丁后应为 |
|---|---|---|
| `0x45D20000..0x46000000` | `conv 0x45D20000 + 0x2E0000 (2944 KiB)` | **Reserv**（AOP/SecApps），该 conv 行消失 |
| `0x46200000..0x48000000` | `conv 0x46200000 + 0x4900000 (74752 KiB)` 的头 30 MB | **Reserv**（CDSP Secure） |
| `0x53F00000..0x56300000` | `conv 0x53F00000 + 0x3200000 (51200 KiB)` 的头 36 MB | **Reserv**（PIL 扩展段） |
| `0x5D000000..0x5D400000` | `conv 0x5D000000 + 0x2400000 (36864 KiB)` 的头 4 MB | **Reserv**（LAST LOG） |
| `0x60000000..0x63900000` | `conv 0x60000000 + 0x3900000 (58368 KiB)` | **Reserv**（Removed/TZ Apps），该 conv 行消失 |

### 4.2 预期的 `Successfully Mapped RAM Range` 行（`RamManager.c:66` 打印）

补丁后应**恰好**是这 10 行（低 2 GiB 窗口 8 行 + 高段 2 行）：

```
0x40000000 - 0x45700000    (89088 KiB)   ← 不变
0x48000000 - 0x4AB00000    (44032 KiB)   ← 原来是 0x46200000 - 0x4AB00000
0x56300000 - 0x57100000    (14336 KiB)   ← 原来是 0x53F00000 - 0x57100000（4 MB 空洞 + 10 MB DBI 合并）
0x57500000 - 0x5C000000    (76800 KiB)   ← 不变
0x5D400000 - 0x5F400000    (32768 KiB)   ← 原来是 0x5D000000 - 0x5F400000
0x5F700000 - 0x5F800000    (1024 KiB)    ← 不变
0x5FFD0000 - 0x5FFF7000    (156 KiB)     ← 不变
0x67E00000 - 0x7CC00000    (342016 KiB)  ← 不变
0x80000000 - 0x100000000   (5242880 KiB) ← 不变（5 GiB 大块）
0x100000000 - 0x1C0000000  (3145728 KiB) ← 不变
```

**必须消失的两行**：
```
0x45D20000 - 0x46000000    (2944 KiB)
0x60000000 - 0x63900000    (58368 KiB)
```

### 4.3 一次上机日志的验证判据（打勾式）

`Tb331fcLogDumpDxe` 已经把 `\UEFILOG.TXT` 落到 ESP，按顺序核对：

| # | 检查 | 通过条件 |
|---|---|---|
| 1 | `grep -c "Successfully Mapped RAM Range: 0x45D20000"` | **必须 = 0**（还在 = 补丁没进去 / 改了树内副本被覆盖） |
| 2 | `grep -c "Successfully Mapped RAM Range: 0x60000000"` | **必须 = 0** |
| 3 | `grep "0x46200000 - 0x4AB00000"` | **必须 = 0**；应出现 `0x48000000 - 0x4AB00000` |
| 4 | `grep "0x53F00000 - 0x57100000"` | **必须 = 0**；应出现 `0x56300000 - 0x57100000` |
| 5 | `grep "0x5D000000 - 0x5F400000"` | **必须 = 0**；应出现 `0x5D400000 - 0x5F400000` |
| 6 | `grep "conv 0x60000000"` | **必须 = 0**（MEMMAP dump 里也要消失） |
| 7 | `grep "conv 0x80000000 + 5242880 KiB"` | **必须还在**（5 GiB 连块没被切碎——这条是"别改坏"的关键回归项） |
| 8 | `grep "Memory Allocation 0x00000007 0x63900000"` | **必须还在**（DXE 堆位置没变） |
| 9 | `conv_total_kb` | 同一阶段应比补丁前**少约 132,992 KiB**（容差 ±8 MB，因为两次运行的分配不同） |
| 10 | 新增条目是否真的生效 | 出现 `Reserved` 段（`Tb331fcLogDumpDxe` 目前只 dump conv；若要看 reserv，把它的 dump 条件临时放宽到 `EfiReservedMemoryType`，或看 `MEMMAP: descriptors=` 前后的地址覆盖） |

**最省事的"一条命令"判据**（在 UEFI Shell 或把 UEFILOG.TXT 拷回后）：
```
grep -E "0x45D20000|0x60000000|conv 0x60000000" UEFILOG.TXT      → 必须无输出
grep   "conv 0x80000000 + 5242880 KiB" UEFILOG.TXT                → 必须有输出
```
两条同时满足 ⇒ 保留区补上了、5 GiB 大块没被破坏。

### 4.4 附带的"不应变化"清单（防回归）

- DXE 堆：`0x63900000 + 0x04500000`（日志 `Memory Allocation 0x00000007 0x63900000 - 0x67DFFFFF`）
- UEFI FD：`SEC: entry FD 0x5F400000+0x300000`（第 5 行）
- `0x57500000..0x5C000000` 的 75 MB conv、`0x48000000..0x4AB00000` 的 43 MB conv
- 驱动加载顺序 / 句柄总数（239）——本补丁只改内存属性，**不应改变句柄数**；若句柄数变了，说明改到了别的东西

---

## 5. 风险、回滚

| 风险 | 说明 | 回滚 |
|---|---|---|
| 写错字面量 | 最容易错的三处：LAST LOG `0x00400000`、PIL `0x0B800000`、Removed `0x03900000`（§1.4） | 每次只改一处，用 §4.3 判据逐条验 |
| 改错文件 | 只改树内 `Mu-Silicium/Platforms/Lenovo/...` 会被 `build_in_wsl.sh` 的 overlay 覆盖 → 表现为"改了一点效果没有" | 改 `tb331fc_overlay/...`，或构建后 `md5sum` 复核 |
| 保守过度 | PIL 用 `0x0B800000` 会多保留 ≈5.6 MB 纯空闲 DDR | 换 `0x0B270000`（DT 精确到 `0x55D70000`），代价是 17 MB 空洞 |
| 误扩展到 2 GiB 以上 | 一旦给 `0x80000000` 以上加描述符，5 GiB 连块被切碎 → ramdisk 分配失败（12-01 的 L5 复发） | 不加；把 §4.3 第 7 条当硬性回归项 |
| `Boot Info` 仍是 `BsData` | 128 KB，语义上属 AOP 数据；改成 `Reserv` 更干净，但会改变 HOB 类型且无功能收益 | **本次不改**（保持最小 diff）；将来要改单独一笔 |

---

## 6. 复现自检的方法（我这次是怎么算的）

只读、无临时文件；逻辑等价于：

```python
regions = [(name, base, base+length) for each gMemoryDescriptor[] line]
regions.sort(key=lambda r: r[1])
for i in range(len(regions)):
    for j in range(i+1, len(regions)):
        a, b = regions[i], regions[j]
        assert not (a[1] < b[2] and b[1] < a[2]), f"overlap {a} {b}"
# 空洞 = 可用 DDR 范围 减去 上述区间；注意 NoHob 的条目（DBI Dump）不产生 HOB，运行时仍算空洞
```

本次实测结果：**22 条描述符、231 对比较、0 处重叠**；空洞表见 §2.3；conv 总变化 −132,992 KiB。

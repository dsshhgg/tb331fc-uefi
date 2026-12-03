# t7 — 把 T1 做实：跳过全连接后 ESP 还可达吗？+ 定向连接补丁

> 任务：只回答「跳过 `EfiBootManagerConnectAll()` 之后，ESP 还找不找得到」，并给出可直接落地的补丁文本。
> 性质：**纯只读分析**。未改源码、未编译、未接触设备。
> 依据：本机 Mu-Silicium checkout（`30cadfb4`）+ 本机自打的 exp16/exp17 运行日志 + 本机 GPT 备份。
> 编写：boot-hunt / 2026-12-02 ｜ 承接 t2 §8 的 T1 档

---

## 0. 三句话结论

1. **不能只删掉那一行。** 在 `MsBootPolicy.c:636` 之前，系统里**一个 `SimpleFileSystem` 都没有**——不是"慢"，是"零"。日志里两处独立自证：`LogDump: no SimpleFileSystem yet (Not Found)`（`uefilog_exp16run_clean.txt:205`、`uefilog_exp17run.txt:294`）。删掉 `ConnectAll` ⇒ `SelectAndBootDevice()` 在 `MsBootPolicy.c:344-347` 立刻 `EFI_NOT_FOUND` ⇒ 落到 USB → PXE → `PlatformBootManagerUnableToBoot()`（"No Operating System Found!"）。
2. **必须换成"只连 LU0 一条链"。** 日志给出了 handle 级因果：`BMCONN: [54/239] VenHw(860845C1-…)`（= **UFS LU0**，`uefilog_exp17run.txt:328`）后**紧接着**就是整场第一次 FAT 挂载（`:329`）；再往后 `[58/239] VenHw(D33F1985-…)`（= **UFS LU4**，`:354`）→ 又一个 FAT（`:355`）→ **日志到此为止，`[58] returned` 永远没出现**。**给 ESP 的（54）和弄死我们的（58）只隔 4 个 handle。**
3. 补丁 = **把 `MsBootPolicy.c:636` 一行换成一个 ~40 行函数 + 2 处 include/INF 改动**，只对"device path 里带 `gEfiUfsLU0Guid` 的 BlockIo 句柄"做 `gBS->ConnectController(H, NULL, NULL, TRUE)`。`Recursive=TRUE` 是让它一次就把 **分区 + DiskIo + FAT** 全部派生出来的关键（见 §4.3）。

---

## 1. 日志证据（这是本报告的地基）

### 1.1 用到的两份日志

| 文件 | 行数 | 特点 |
|---|---|---|
| `E:\rom\work\woa\internal-esp\uefilog_exp16run_clean.txt` | 239 | 任务书指名的那份；**粗粒度**（ConnectAll 内只有 `[0/239]` / `[50/239]` 两行进度） |
| `E:\rom\work\woa\internal-esp\uefilog_exp17run.txt` | 385 | 与 exp16 **同一次构建/同一代探针**（团队 t1/t3 报告把 exp15/16/17run/now 视为同源，19146 B 那组），**逐 handle 打印 device path** ← 本报告的关键证据 |

> 两份日志的同一事实互相印证：exp16 的 `Installed Fat filesystem` 在 **220 / 238** 行，exp17 的在 **329 / 355** 行；两者都在 `MSBP: ConnectAll BEGIN`（exp16:213 / exp17:213）之后。**行号差异只是中间多了逐 handle 打印。**

### 1.2 时序表（exp17run，行号可直接核）

| 行 | 事件 | 说明 |
|---|---|---|
| 111 | `Loading driver … UFSDxe.efi` | **只是派发**（`LoadImage`+`EntryPoint`），**不是** `ConnectController` |
| 112-113 | `UFS INQUIRY ID: SAMSUNG KLUDG2R1DE-B0F1` / `UFS Boot LUN: 2` | UFSDxe 入口里已经和 UFS 通过话，LUN 句柄已建立 |
| 114 | `Loading driver … Fat.efi` | 同上，只是派发 |
| 108 | `Loading driver … PartitionDxe.efi` | 同上 |
| 205 | **`LogDump: no SimpleFileSystem yet (Not Found)`** | ①号自证：BDS 要启动之前，**SFS = 0** |
| 207 | `[Bds]Booting Internal Storage` | `BmBoot.c:2047` |
| 212 | `MSBP: entry, parm=SSD` | 进了 `MsBootPolicy.efi`，参数 `"SSD"` |
| **213** | **`MSBP: ConnectAll BEGIN`** | ★ 分界线 |
| 214-216 | `BMCA: console#1 BEGIN/DONE`、`BMCA: controllers BEGIN` | `ConnectAll` 内先连控制台、再连全体 |
| 217 | `BMCONN: iter 1, 239 handles` | 全局 239 个 handle，逐个 `ConnectController` |
| 218-327 | `[0]`…`[53]`，其中 `[26]`–`[53]` 全部 `(no devicepath)` | 这 28 个是纯协议句柄，没有可连的 device path |
| 294 | **`LogDump: no SimpleFileSystem yet (Not Found)`** | ②号自证：**已经连到第 37 个 handle 了，SFS 仍然是 0** |
| **328** | **`[54/239] VenHw(860845C1-BE09-4355-8BC1-30D64FF8E63A)`** | ★ **UFS LU0**（`QcomPkg.dec:33`） |
| **329** | **`Installed Fat filesystem on 66841A18`** | ★ **整场第一次 FAT**，紧跟在 LU0 之后 |
| 330-346 | MEMMAP dump ×1 + `LogDump: truncate Invalid Parameter` | 中间插进来的 LogDump 事件（打印它是另一路定时回调） |
| 347 | `[54/239] returned` | LU0 连完 **正常返回** |
| 348/350/352 | `[55]`/`[56]`/`[57]` = `VenHw(8D90D477-…)` / `VenHw(EDF85868-…)` / `VenHw(1AE69024-…)` | LU1/LU2/LU3（`QcomPkg.dec:34/35/36`），**秒回** |
| **354** | **`[58/239] VenHw(D33F1985-F107-4A85-BE38-68DC7AD32CEA)`** | ★ **UFS LU4**（`QcomPkg.dec:37`，老 skill 里写成 `…2C EA` 的那颗） |
| **355** | `Installed Fat filesystem on 66815698` | LU4 上也有一个能挂上的 FAT |
| 356-385 | MEMMAP dump ×2 + `LogDump: truncate`；**日志结束** | ⚠️ **没有 `[58/239] returned`**，`[59]`…`[238]` 一个都没走 |

### 1.3 直接回答任务书第 2 问

| 问题 | 判决 | 证据 |
|---|---|---|
| `Installed Fat filesystem` 全部出现在 `MSBP: ConnectAll BEGIN` 之后吗？ | **是，全部。** 两份日志里该串只出现 2 次，行号均 > 213 | exp16: 220、238；exp17: 329、355 |
| 前 213 行有没有任何一次 FAT 挂载？ | **没有，一次都没有。** 全文 grep `Installed Fat` 只有上述 2 行 | 见上 |
| 那能不能"跳过全连接"？ | **不能只是跳过**。跳过 ⇒ SFS = 0 ⇒ `SelectAndBootDevice` 在 `MsBootPolicy.c:344-347` 直接 `return EFI_NOT_FOUND` | 205 / 294 行两处 `no SimpleFileSystem yet` |

**⇒ 结论（任务书预设成立）**：T1 不是"删掉一行"，必须是"把全连接换成**只连 LU0 那一条链**"。

---

## 2. 回答 Q1：为什么 FatDxe / PartitionDxe 非等这次 `ConnectAll` 不可

### 2.1 关键机制：**DXE 派发 ≠ 控制器连接**

`Loading driver at … XXX.efi` 只是 `LoadImage` + `EntryPoint`（`gBS->StartImage`），它做的是**安装 DriverBinding 协议**；
真正把驱动绑到设备上的，是 `gBS->ConnectController(Controller, DriverImageHandle=NULL, RemainingDevicePath=NULL, Recursive)` —— 它才会对所有已注册的 DriverBinding 依次调 `Supported()` → `Start()`。
**`UFSDxe` 了不等于 UFS 的分区被枚举了；`Fat.efi` 了不等于有卷。**

### 2.2 三级链条，每一级都是"被上一次 `ConnectController` 拉起来的"

| 级 | 驱动 | `Supported()` 的必要条件（源码） | `Start()` 产出 | 谁触发 |
|---|---|---|---|---|
| ① | **DiskIoDxe** | 有 `gEfiBlockIoProtocolGuid` | 在**同一句柄**上装 `gEfiDiskIoProtocolGuid` | `ConnectController(LU0)` |
| ② | **PartitionDxe** | `Partition.c:107-121` 开 `gEfiDiskIoProtocolGuid`（**必需**）+ `:136-150` `DevicePath` + `:165-168` `BlockIo` | 每个 GPT 分区建**子句柄**，装 `DevicePath + BlockIo + BlockIo2 + PartitionInfo`（`Partition.c:1252-1279`）——**注意：不装 DiskIo，也不对子句柄调 ConnectController**（`Partition.c:1281-1307` 只做了 `OpenProtocol(BY_CHILD_CONTROLLER)`） | 同上（①之后才满足） |
| ③ | **EnhancedFatDxe** | `Fat.c:301-336` 开 `gEfiDiskIoProtocolGuid` + `:327-334` 测 `BlockIo`（**两个都要**） | 在卷句柄上装 `gEfiSimpleFileSystemProtocolGuid` | **递归**那一层：`ConnectController(TRUE)` 在 Start 之后回头连子句柄 |
| ③′ | DiskIoDxe 再来一次 | 子句柄有 `BlockIo`（来自②） | 给**分区子句柄**装 `DiskIo` | 同上（递归） |

**递归的源码依据**（`Mu_Basecore/MdeModulePkg/Core/Dxe/Hand/DriverSupport.c`）：

```c
// :137-143  先把本句柄的所有驱动绑一遍；驱动表在过程中增长就重来
do {
  ReturnStatus = CoreConnectSingleController (ControllerHandle, DriverImageHandle, AlignedRemainingDevicePath);
} while (ReturnStatus == EFI_NOT_READY);

// :155-174  再收集"对本句柄开了 BY_CHILD_CONTROLLER 的子句柄"
if (Recursive) {
  ...
  if ((OpenData->Attributes & EFI_OPEN_PROTOCOL_BY_CHILD_CONTROLLER) != 0) { ... }
  // :222  Recursively connect each child handle
}
```

⇒ **一次 `gBS->ConnectController(LU0, NULL, NULL, TRUE)` 就够**：它会把 DiskIoDxe→PartitionDxe→(子句柄)DiskIoDxe→Fat 全部拉起来。这正是 `ConnectAll` 在 `[54]` 那一刻替我们做的事——`ConnectAll` 内部也是**同一个**调用（`BmConnect.c:41 gBS->ConnectController (HandleBuffer[Index], NULL, NULL, TRUE)`）。

### 2.3 BDS 在 `MsBootPolicy` 之前到底连接过什么？（逐条排查，结论：没连存储）

| BDS 动作 | 位置 | 连了什么 | 能否产生 SFS |
|---|---|---|---|
| `PlatformBootManagerBdsEntry()` | `BdsEntry.c:720` → `BootManager.c:229` | `SetupSecureBoot` / `UpdateAcpiTables` / `DeviceBootManagerBdsEntry()`（保 RFS + 注册 EBS） | ❌ |
| `PlatformBootManagerBeforeConsole()` | `BdsEntry.c:927` → `BootManager.c:39-58` | `DispatchDeferredImages` + 注册 boot option + **设** ConIn/ConOut/ErrOut **变量**（只是写变量，不连接） | ❌ |
| **`EfiBootManagerConnectAllDefaultConsoles()`** | `BdsEntry.c:955` | **只**连 `ConIn/ConOut/ErrOut` 三个变量里的 device path（`BmConsole.c:718`）→ 我们的 Keypad / Display / USB 键盘路径 | ❌（名字里有 ConnectAll，但**不碰存储**） |
| `PlatformBootManagerAfterConsole()` | `BdsEntry.c:972` → `BootManager.c:100-128` | 画 logo；`RegisterKeyCallback` → `SetupKeypad` 只 `ConnectController(KeypadHandle)`（`KeyCallback.c:41-46`） | ❌ |
| `PlatformBootManagerPriorityBoot()` | `BdsEntry.c:1095` | 只有按了 Vol+ 才走（→ `BootManagerMenuApp`，**那条路自己还会 `ConnectAll`**，`BootManagerMenu.c:1033`） | ❌ |
| DXE 派发阶段的"隐式连接" | DxeCore | 派发只 `LoadImage`+`StartImage`，**不调用 `ConnectController`**；只有 `Depex`/`gDS->Dispatch` 语义，不绑定设备 | ❌ |

**⇒ 所以：在 `MsBootPolicy` 拿到控制权的那一刻，UFS 只有 LUN 级 `BlockIo`，没有分区、没有 DiskIo、没有 FAT、没有 SFS。** 日志 205/294 行就是这个事实的两次直接取样。

---

## 3. 回答 Q2：日志判决（结论已在 §1.3）

一句话：**"跳过全连接 ⇒ 没有 FAT ⇒ `SelectAndBootDevice` 找不到 ESP"这个推论成立**，所以 T1 必须是"定向连接"，不是"删除"。

补一条任务书没问、但决定成败的观察：**同一轮循环里，`[54]`(LU0) 和 `[58]`(LU4) 只隔 4 个 handle**，而 `[58]` 之后就再没有 `returned`。
这意味着 **`ConnectAll` 在给我们 ESP 的同时，4 个 handle 之后就把自己弄死了**——所以"只连 LU0"不是保守，而是**恰好等于把 54 和 58 拆开**。

---

## 4. 回答 Q3：最小可落地改动（可直接照抄）

### 4.1 改动清单（2 个文件，3 处）

| # | 文件 | 位置 | 改什么 |
|---|---|---|---|
| 1 | `Mu-Silicium/Common/Mu/PcBdsPkg/MsBootPolicy/MsBootPolicy.c` | 第 8 行后 | 加 `#include <Protocol/BlockIo.h>` |
| 2 | 同上 | 第 12-18 行附近（`mSddBootSequence` 定义之后） | 插入 `mUfsLu0Guid` + `ConnectInternalStorage()` 函数体 |
| 3 | 同上 | **第 636 行** | `EfiBootManagerConnectAll ();` → `ConnectInternalStorage ();` |
| 4 | `Mu-Silicium/Common/Mu/PcBdsPkg/MsBootPolicy/MsBootPolicy.inf` | 第 56-59 行 `[Protocols]` | 加 `gEfiBlockIoProtocolGuid` |

> 说明：`MsBootPolicy.h` 已经包含 `<Protocol/DevicePath.h>`、`DevicePathLib`、`BaseMemoryLib`、`DebugLib`、`MemoryAllocationLib`、`UefiBootServicesTableLib`（见该文件 15-40 行），所以除了 `BlockIo.h` 不需要再加任何头和库。

### 4.2 补丁正文（unified diff 形式，可直接 `git apply`）

```diff
--- a/Common/Mu/PcBdsPkg/MsBootPolicy/MsBootPolicy.c
+++ b/Common/Mu/PcBdsPkg/MsBootPolicy/MsBootPolicy.c
@@
-#include "MsBootPolicy.h"
+#include "MsBootPolicy.h"
+
+#include <Protocol/BlockIo.h>
@@
 static BOOT_SEQUENCE  mSddBootSequence[] = {
   MsBootHDD,
   MsBootDone
 };
+
+//
+// UFS LUN0 identity GUID (Silicon/Qualcomm/QcomPkg/QcomPkg.dec:33 gEfiUfsLU0Guid).
+// UFSDxe gives every LUN a device path whose node is VenHw(<LUN GUID>);
+// see internal-esp/uefilog_exp17run.txt:328  "[54/239] VenHw(860845C1-...)"
+//
+STATIC EFI_GUID  mUfsLu0Guid = {
+  0x860845C1, 0xBE09, 0x4355, { 0x8B, 0xC1, 0x30, 0xD6, 0x4F, 0xF8, 0xE6, 0x3A }
+};
+
+/**
+  Connect only the internal (UFS LUN0) storage chain.
+
+  Replaces the old EfiBootManagerConnectAll() at MsBootPolicyEntry().
+  EfiBootManagerConnectAll() connects *every* handle recursively, which on this
+  platform walks UFS LUN4 (VenHw(D33F1985-...)) and dies there
+  (exp17run log: "[58/239] VenHw(D33F1985-...)" then no "[58/239] returned").
+  LUN0 is the only storage we need: it carries the ESP (lenovocust, GPT p6).
+
+  Recursive = TRUE is essential: PartitionDxe only installs BlockIo+DevicePath
+  on the partition children (Partition.c:1252-1279) and never connects them;
+  the recursion is what makes DiskIoDxe + EnhancedFatDxe bind to each child and
+  install SimpleFileSystem. With Recursive = FALSE you get partitions but no FAT.
+**/
+STATIC
+VOID
+ConnectInternalStorage (
+  VOID
+  )
+{
+  EFI_STATUS                Status;
+  EFI_HANDLE               *Handles;
+  UINTN                     HandleCount;
+  UINTN                     Index;
+  UINTN                     Pass;
+  EFI_DEVICE_PATH_PROTOCOL *DevicePath;
+  EFI_DEVICE_PATH_PROTOCOL *Node;
+  VENDOR_DEVICE_PATH       *VendorNode;
+  BOOLEAN                   Matched;
+
+  //
+  // Two passes: driver bindings are tried in registration order, so a single
+  // pass could bind PartitionDxe before DiskIoDxe installed DiskIo on the LUN.
+  // (Drive order in our build is DiskIoDxe -> PartitionDxe -> Fat, so pass 1
+  // normally suffices; pass 2 is a cheap belt-and-braces.)
+  //
+  for (Pass = 0; Pass < 2; Pass++) {
+    Handles = NULL;
+    Status  = gBS->LocateHandleBuffer (
+                     ByProtocol,
+                     &gEfiBlockIoProtocolGuid,
+                     NULL,
+                     &HandleCount,
+                     &Handles
+                     );
+    if (EFI_ERROR (Status) || (Handles == NULL)) {
+      DEBUG ((DEBUG_ERROR, "%a: no BlockIo handles - %r\n", __FUNCTION__, Status));
+      return;
+    }
+
+    for (Index = 0; Index < HandleCount; Index++) {
+      DevicePath = DevicePathFromHandle (Handles[Index]);
+      if (DevicePath == NULL) {
+        continue;
+      }
+
+      //
+      // Walk every node: the LUN handle's path is just VenHw(<LUN GUID>), but a
+      // partition child's path is VenHw(<LUN GUID>) + HD(...), and we want both
+      // (re-connecting a child is harmless and makes pass 2 meaningful).
+      //
+      Matched = FALSE;
+      for (Node = DevicePath; !IsDevicePathEnd (Node); Node = NextDevicePathNode (Node)) {
+        if ((DevicePathType (Node) == HARDWARE_DEVICE_PATH) &&
+            (DevicePathSubType (Node) == HW_VENDOR_DP))
+        {
+          VendorNode = (VENDOR_DEVICE_PATH *)Node;
+          if (CompareGuid (&VendorNode->Guid, &mUfsLu0Guid)) {
+            Matched = TRUE;
+            break;
+          }
+        }
+      }
+
+      if (!Matched) {
+        continue;
+      }
+
+      //
+      // Recursive connect: LUN -> DiskIoDxe -> PartitionDxe -> children ->
+      // DiskIoDxe -> EnhancedFatDxe -> SimpleFileSystem.
+      // Only LUN0 and its descendants are touched; LUN1..LUN5 are siblings and
+      // are never visited (CoreConnectChildHandles() only follows children of
+      // this controller).
+      //
+      Status = gBS->ConnectController (Handles[Index], NULL, NULL, TRUE);
+      DEBUG ((
+        DEBUG_INFO,
+        "%a: LU0 handle[%d] pass %d -> %r\n",
+        __FUNCTION__,
+        (UINT32)Index,
+        (UINT32)Pass,
+        Status
+        ));
+    }
+
+    FreePool (Handles);
+  }
+}
@@
-  EfiBootManagerConnectAll ();     // Connect All is required for this type of boot
+  //
+  // Connect only the internal storage chain (UFS LUN0).
+  // Do NOT use EfiBootManagerConnectAll() here: it walks every handle, hits
+  // UFS LUN4 and hangs (see the comment on ConnectInternalStorage()).
+  //
+  ConnectInternalStorage ();
```

```diff
--- a/Common/Mu/PcBdsPkg/MsBootPolicy/MsBootPolicy.inf
+++ b/Common/Mu/PcBdsPkg/MsBootPolicy/MsBootPolicy.inf
@@ [Protocols]
   gEfiSimpleFileSystemProtocolGuid
   gEfiLoadFileProtocolGuid
   gEfiLoadedImageProtocolGuid
+  gEfiBlockIoProtocolGuid
```

### 4.3 为什么"一次 `ConnectController(…, TRUE)`"就能把 LU0 的分区 + FAT 挂上

按 UEFI 驱动模型的**实际执行顺序**，对 LU0 句柄（`VenHw(860845C1-…)`，本身已带 `BlockIo`）：

```
gBS->ConnectController(LU0, NULL, NULL, TRUE)
 └─ CoreConnectSingleController(LU0)                  [DriverSupport.c:137-143]
     ├─ DiskIoDxe.Supported(LU0)  : 有 BlockIo            → Start → 给 LU0 装 DiskIo
     ├─ PartitionDxe.Supported(LU0): 有 DiskIo(刚装) + DevicePath + BlockIo → Start
     │    └─ 解析 GPT → PartitionInstallChildHandle() × N   [Partition.c:1134-1307]
     │         （只装 DevicePath+BlockIo+BlockIo2+PartitionInfo，**不装 DiskIo、不连接**）
     └─ EnhancedFatDxe.Supported(LU0): 有 DiskIo + BlockIo → Start → 读 LBA0 是 GPT，不是 FAT
          → FatOpenDevice 失败 → 不装 SFS（快速失败，无副作用）
 └─ if (Recursive) CoreConnectChildHandles(LU0)        [DriverSupport.c:155-222]
     └─ 对每个"对 LU0 开了 BY_CHILD_CONTROLLER 的子句柄"（= 每个分区）
        递归 gBS->ConnectController(child, NULL, NULL, TRUE)
          ├─ DiskIoDxe   → 给分区装 DiskIo
          └─ EnhancedFatDxe → 认出 FAT → **Installed Fat filesystem** → 装 SimpleFileSystem
```

所以结果与今天的 `ConnectAll` 在 `[54]` 那一刻**逐字节等价**（日志 328-329 行就是这条链的产物），差别只是**不再往 `[55]`…`[58]` 走**。

> 分工上有个细节值得记住：`PartitionDxe` 和 `EnhancedFatDxe` 的 `Supported()` **都要求 `DiskIo`**（`Partition.c:107-121`、`Fat.c:301-336`）。`DiskIo` 不是硬件给的，是 `DiskIoDxe` 后装的 —— 这正是"必须要有人来 `ConnectController`"的根因。

### 4.4 为什么 LU4 不会被碰到

`ConnectController(LU0, …, Recursive=TRUE)` 的递归边界是**`CoreConnectChildHandles(ControllerHandle)`**：它只收集"对本句柄开了 `EFI_OPEN_PROTOCOL_BY_CHILD_CONTROLLER` 的子句柄"（`DriverSupport.c:184-190` / `:209`）。
**LU1…LU5 是 LU0 的兄弟句柄（同一 UFS 控制器下的并列 LUN），不是它的 child**，因此不会被访问。
⇒ 只要不主动 `LocateHandleBuffer(AllHandles)` + 逐个连，LUN4 就永远不会被 `PartitionDxe`/`Fat` 看到。

（顺带：这也说明当前 `HideUfsLun4()` 与这个补丁**逻辑上重复**。建议先**保留**做双保险，验证通过后再删——见 §5 R8。）

### 4.5 一个必须避开的陷阱：**不要用 `EfiBootManagerConnectDevicePath()` 替代**

它看起来很诱人（"给我一个 device path，帮我连到那儿"），但内部是：

```c
// BmConnect.c:107-186
Status = gBS->ConnectController (Handle, NULL, RemainingDevicePath, FALSE);   // ← Recursive = FALSE
```

`Recursive=FALSE` ⇒ `PartitionDxe.Start()` 建了分区子句柄之后就**不会**再递归去连它们 ⇒ **有分区、没有 DiskIo、没有 FAT、没有 SFS**。
（除非你在外层自己再对每个子句柄调一次。）**所以必须直接 `ConnectController(…, TRUE)`，或者对 LUN0 的 `DevicePathFromHandle()` 调 `EfiBootManagerConnectDevicePath` 之后**再**枚举分区自己连。前者更短、更稳。

### 4.6 可选：如果还想保留 USB

如果 T1 之后仍需要 USB 存储 / USB 键盘 / 让固件把 DWC3 置 host，可以**再加一步**（与 UFS 完全无关，不会碰 LU4）：

```c
  //
  // Optional: bring up the (emulated) xHCI so USB storage / USB keyboard keep
  // working. Only PCI-IO handles are touched; UFS LUNs are not PCI-IO.
  //
  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiPciIoProtocolGuid, NULL, &Count, &Handles);
  if (!EFI_ERROR (Status)) {
    for (Index = 0; Index < Count; Index++) {
      gBS->ConnectController (Handles[Index], NULL, NULL, TRUE);
    }
    FreePool (Handles);
  }
```

是否需要它，取决于 §5 R1 的实测结论（Windows 侧 DWC3 是否必须是 host 模式）。**默认建议：先不加，先测 Windows USB；坏了再加这一块。**

---

## 5. 回答 Q4：风险清单（每条给"怎么办"）

| # | 风险 | 等级 | 判据 / 处置 |
|---|---|---|---|
| **R1** | **USB 在 T1 之后可能全哑**：`ConnectAll` 今天会 Start `XhciPciEmulation`/`UsbConfigDxe`/`XhciDxe`，其中 `UsbConfigDxe` 负责把 DWC3 置成 **host**。跳过它，DWC3 可能停在 ABL 留下的 device/peripheral 模式 → Windows 侧 xHCI/USB 设备树可能起不来（`windows-v8-usb-debug\REPORT-PMIC-GATE.md:428,548` 记的就是这个未证点）。 | **高（但只影响 USB，不影响启动）** | ① 先测：T1 起 Windows 后看设备管理器有无 xHCI / U 盘是否认；② 坏了就加 §4.6 的 PCI-IO 连接；③ 注意 USB **键盘**大概率仍可用——`BootManager.c:52` 已把 `UsbKeyboardDevicePath` 写进 ConIn，BDS `:955` 的 `ConnectAllDefaultConsoles()` 会沿这条路径定向连接 |
| **R2** | **`BootManagerMenuApp` 那条路没被修**：进 Mu 图形菜单（Vol+）时，`BootManagerMenu.c:1033` 还会 `EfiBootManagerConnectAll()` → 仍然会撞 LU4 挂死。 | **高（按了 Vol+ 就中招）** | T1 只修"默认启动"；如需菜单也安全，得同样改 `BootManagerMenu.c:1033`（改动同构），或干脆不按 Vol+。**这条必须写进操作手册。** |
| **R3** | 驱动绑定顺序不利：若 `DiskIoDxe` 排在 `PartitionDxe` **之后**，单趟 `ConnectController` 可能绑不上分区（`PartitionDxe.Supported` 要求 DiskIo 已存在）。 | 低（本机构建顺序是 DiskIo(107)→Partition(108)→Fat(114)） | 补丁里用 **2 趟** 循环兜住；日志里看 `LU0 handle[...] pass 1/2 ->` 的返回码 |
| **R4** | `SelectAndBootDevice` 依赖的其他协议是否齐备？ | **低（已核）** | 它只用 `gEfiSimpleFileSystemProtocolGuid` + `DevicePathFromHandle` + `ConvertDevicePathToText` + `IsDevicePathValid`（`MsBootPolicy.c:328-401`）。`DevicePathDxe` 已在日志 129 行派发；SFS 由 ③ 产出。**无需额外连接。** |
| **R5** | 少了 `ConnectAll` 里那两次 `EfiBootManagerConnectAllDefaultConsoles()`（`BmConnect.c:74,85`）。 | 低 | BDS 已在 `:955` 连过一次；`PlatformBootManagerAfterConsole`（`BootManager.c:115-124`）又显式 `RegisterKeyCallback`→`SetupKeypad`。**按键/显示不受影响。** |
| **R6** | 少了 `ConnectAll` 尾部的 `gDS->Dispatch()`（`BmConnect.c:54`）——若有驱动只能在 ConnectAll 期间被派发出来。 | 低 | 走到 `MsBootPolicy` 时 DXE 已派发完（日志里 97 个模块全在 132 行之前 load 完）；且 `BeforeConsole` 已 `DispatchDeferredImages`（`BootManager.c:45`） |
| **R7** | 只有一个 SFS 之后，`SortHandles` 的行为变了（今天可能还有 modem_a/bluetooth 的 FAT 参与排序——虽然它们其实在 LUN4，正常也到不了） | **正面影响** | 单元素排序 → 选卷**确定性**提升；日志里会看到只有 1 次 `Installed Fat filesystem` |
| **R8** | `HideUfsLun4()` 与新补丁逻辑重复；若删早了，LU4 的 `BlockIo` 会留在句柄库里（但只要没人 `ConnectController` 它，仍然无害）。 | 低 | **第一版先保留**；验证 T1 稳定后再删，删的时候只删 `DeviceBootManagerBeforeConsole()` 里那一行调用（`patch_hide_lun4.py:42-46` 的反向操作） |
| **R9** | ESP（`lenovocust`）自身不存在/未格式化/无 `\EFI\BOOT\BOOTAA64.EFI` | 中（与本次改动无关） | 行为与今天相同：SSD 序列 `EFI_NOT_FOUND` → USB → PXE → `UnableToBoot`。日志里会有 `MSBP: LU0 …` 但没有 `Installed Fat filesystem` |
| **R10** | `MsBootPolicy` 的 SSD 序列拿到 SFS 后仍走 `\EFI\BOOT\BOOTAA64.EFI`（`BmExpandMediaDevicePath`，`BmBoot.c:1139`），**不是** `\EFI\Microsoft\Boot\bootmgfw.efi` | 中（设计如此） | 这不是 T1 要改的东西；要直指 bootmgfw 是 t2 §8 的 **T2 档**（注册完整 device path 的 `Boot####`）。T1 的前提是 ESP 根上已有 `BOOTAA64.EFI` |

### 5.1 "这种情况下我们要额外连接什么"——一句话版

| 还需要什么 | 额外连接什么 | 备注 |
|---|---|---|
| USB 存储 / USB 键鼠 / DWC3 host 模式 | `gEfiPciIoProtocolGuid` 的句柄，`ConnectController(…, TRUE)` | §4.6，**只测过才加** |
| SD 卡启动 | `gEfiSdRemovableGuid` 的 VenHw 句柄，同法 | `QcomPkg.dec:32`；当前不需要 |
| 菜单（Vol+）也能安全进 | 同样改 `BootManagerMenu.c:1033` | 否则会重新 `ConnectAll` |
| 键盘 / 屏幕 | **什么都不用做** | BDS `:955` + `BootManager.c:115` 已覆盖 |

---

## 6. 验证方案（离线先做 1-2，真机只做 3-5）

| # | 动作 | 通过判据 |
|---|---|---|
| 1 | 静态：新 FD 的反汇编里，`MsBootPolicy` 模块**不再包含** `EfiBootManagerConnectAll` 的调用点，且新增了 `ConnectController` 调用 | 可用 `fd-dxe-audit` 那套脚本；`str_msbootpolicy.txt` 的 sha256 变为新值 |
| 2 | 静态：`MsBootPolicy.inf` 的 `[Protocols]` 里出现 `gEfiBlockIoProtocolGuid` | FD 里该模块的依赖表变化 |
| 3 | 真机跑一轮，看新日志 | ① 出现 `MSBP: entry, parm=SSD` 后紧跟 `ConnectInternalStorage: LU0 handle[...] pass 0 -> Success`；② **全文没有** `BMCONN:` 段；③ **全文没有** `D33F1985`；④ 只出现 **1 次** `Installed Fat filesystem`；⑤ 若干个 BMBT 之后进 bootmgfw |
| 4 | 反证：把 ESP 根上的 `\EFI\BOOT\BOOTAA64.EFI` 临时改名 | 应快速落到 `NoBootOS`（而不是卡死）——证明"没有全连接也不会挂" |
| 5 | 回归：Vol+ 进菜单 | **预期仍会挂**（R2）。这是已知项，不是回归 bug |

**失败模式的判读**（很重要，避免又误判成"ConnectAll 卡住"）：

| 观察 | 含义 |
|---|---|
| `LU0 handle[...] pass 0 -> Success` 之后**没有** `Installed Fat filesystem` | LU0 上没有可挂的 FAT ⇒ ESP 不在 LU0 / `lenovocust` 未格式化（R9） |
| 卡在 `LU0 handle[...]` **这一行之后不动** | LU0 本身有问题（时钟/UFS 读超时）——**与 LUN4 无关**，要另查 |
| 有 FAT、有 BMBT，之后长时间不动 | 已经进 bootmgfw，是 **L5/L6**（`boot-cause-20261201/00-SUMMARY.md`）的问题，不是本改动 |

---

## 7. 未证 / 边界（别把这些当结论）

| 项 | 状态 |
|---|---|
| `[54]`=LU0、`[58]`=LU4 的 handle 序号在**其它构建**里是否稳定 | **【未证】** 序号取决于派发顺序，不能硬编码；补丁按 **GUID 匹配**而非序号，正因如此 |
| `[58]` 之后到底是"永久挂死"还是"极慢" | **【未证】** 日志只是**没有 `returned`**。团队 t1/t3 也记为"无 returned"。本报告不主张具体机制（FAT12+4K / 卷>分区 都是候选，见 t3） |
| `LU0` 上除了 `lenovocust` 是否还有别的 FAT 分区 | **【未证】** 日志只出现 1 次 FAT 挂载（在 LU0 上）；GPT 里 LU0 只有 `lenovocust` 是 300 MiB 的可疑 FAT32（`internal-esp/GPT-GAPS.txt:10`） |
| 跳过 `ConnectAll` 后 DWC3 是否仍为 host | **【未证】** 见 R1，必须实测 |
| `EfiBootManagerConnectDevicePath` + 手动连子句柄 是否等价可行 | **【推断】** 源码上成立，但没用过；本补丁走更短的 `ConnectController(TRUE)` |
| 本补丁是否会让 `BmRepairAllControllers` / `SetMemoryTypeInformationVariable` 行为变化 | **否**：这两个在 `EfiBootManagerBoot()` 里（`BmBoot.c:2027/2036`），不在 `ConnectAll` 里 |

---

## 8. 证据索引（file:line，可逐一复核）

**日志**

| 位置 | 内容 |
|---|---|
| `internal-esp\uefilog_exp16run_clean.txt:205` | `LogDump: no SimpleFileSystem yet (Not Found)` |
| 同上 `:207/212/213` | `[Bds]Booting Internal Storage` / `MSBP: entry, parm=SSD` / `MSBP: ConnectAll BEGIN` |
| 同上 `:220` / `:238` | 全部两次 `Installed Fat filesystem`（均 > 213） |
| `internal-esp\uefilog_exp17run.txt:294` | ConnectAll 循环内的第二次 `no SimpleFileSystem yet`（此时已到 handle [37]） |
| 同上 `:328-329` | `[54/239] VenHw(860845C1-…)` → `Installed Fat filesystem on 66841A18` |
| 同上 `:347` | `[54/239] returned` |
| 同上 `:348/350/352` | `[55]/[56]/[57]` = LU1/LU2/LU3，秒回 |
| 同上 `:354-355` | `[58/239] VenHw(D33F1985-…)` → `Installed Fat filesystem on 66815698` |
| 同上 `:356-385` | 之后只有 MEMMAP；**无 `[58] returned`**，日志结束 |

**Mu-Silicium 源码**

| 位置 | 内容 |
|---|---|
| `Common/Mu/PcBdsPkg/MsBootPolicy/MsBootPolicy.c:636` | 待替换的 `EfiBootManagerConnectAll()` |
| 同上 `:344-347` | `HandleCount == 0` → `return EFI_NOT_FOUND`（所以"SFS=0"必然失败） |
| 同上 `:367-390` / `:673` | 逐卷 `EfiBootManagerBoot` / `SelectAndBootDevice(SFS, FilterNoUSB)` |
| 同上 `:702-707` | 某序列 `EFI_SUCCESS` 才 break，否则进下一序列 |
| `Common/Mu/PcBdsPkg/MsBootPolicy/MsBootPolicy.inf:56-59` | `[Protocols]` 现有 3 条（需加 BlockIo） |
| `Common/Mu/PcBdsPkg/MsBootPolicy/MsBootPolicy.h:15-40` | 已含 `DevicePath.h` / `DevicePathLib` / `BaseMemoryLib` / `DebugLib` |
| `Silicon/Qualcomm/QcomPkg/QcomPkg.dec:33-37` | `gEfiUfsLU0Guid=860845C1-BE09-4355-8BC1-30D64FF8E63A` … `gEfiUfsLU4Guid=D33F1985-F107-4A85-BE38-68DC7AD32CEA` |
| `Silicon/Qualcomm/QcomPkg/Applications/MassStorage/MassStorage.c:109-119,136` | LUN GUID 就是塞进 `VENDOR_DEVICE_PATH.Guid` 的（旁证 `VenHw(...)` 形状） |
| `Mu_Basecore/MdeModulePkg/Universal/Disk/PartitionDxe/Partition.c:107-121` | `Supported` 开 `DiskIo`（硬要求） |
| 同上 `:136-150` / `:165-168` | 还要 `DevicePath` + `BlockIo` |
| 同上 `:1252-1279` / `:1281-1307` | 子句柄只装 `DevicePath+BlockIo+BlockIo2+PartitionInfo`，**不装 DiskIo、不连子句柄** |
| `Mu_Basecore/FatPkg/EnhancedFatDxe/Fat.c:301-336` | `Supported` 要 `DiskIo` + `BlockIo` |
| `Mu_Basecore/MdeModulePkg/Core/Dxe/Hand/DriverSupport.c:137-143` | `do{CoreConnectSingleController}while(EFI_NOT_READY)` |
| 同上 `:155-174` / `:222` | `Recursive` → 收集 `BY_CHILD_CONTROLLER` 子句柄并**递归连接** |
| `Mu_Basecore/MdeModulePkg/Universal/BdsDxe/BdsEntry.c:720/927/955/972/1095/1143` | BDS 的六步（BdsEntry / BeforeConsole / **ConnectAllDefaultConsoles** / AfterConsole / PriorityBoot / BootBootOptions） |
| `Mu_Basecore/MdeModulePkg/Library/UefiBootManagerLib/BmConnect.c:41` | `ConnectAll` 内部就是 `gBS->ConnectController (H, NULL, NULL, TRUE)` |
| 同上 `:67-86` | `ConnectAll` = consoles + 全驱动 + consoles |
| 同上 `:172` | `EfiBootManagerConnectDevicePath` 内的 `gBS->ConnectController (Handle, NULL, RemainingDevicePath, FALSE)` —— **`Recursive = FALSE`** ← §4.5 的坑 |
| 同上 `:108-186` | `EfiBootManagerConnectDevicePath` 全体（逐节点 `LocateDevicePath` + `ConnectController`，循环到路径走完） |
| `Silicon/Silicium/SiliciumPkg/Library/BootManagerLib/BootManager.c:39-58` | `BeforeConsole` 只注册选项 + 设 console 变量，**不连存储** |
| 同上 `:100-128` | `AfterConsole` 画 logo + `RegisterKeyCallback`（键位在这里连） |
| 同上 `:145-172` | `PriorityBoot`（Vol+ 才进菜单） |
| `Mu_Basecore/MdeModulePkg/Application/BootManagerMenuApp/BootManagerMenu.c:1033` | 菜单里的 `ConnectAll`（R2） |

**本机既有资产**

| 位置 | 内容 |
|---|---|
| `v8-src/TB331FC_UEFI/patch_hide_lun4.py:15-38` | 已验证可用的「按 `HW_VENDOR_DP.Guid` 找 LUN 句柄」模板（本补丁沿用其匹配方式） |
| `internal-esp/GPT-GAPS.txt:10` | `lenovocust` = LUN0 p6，300 MiB（= 我们的 ESP） |
| `internal-esp/GPT-GAPS.txt:56,57,108` | `modem_a`(180 MB)/`bluetooth_a`(**1 MiB** 但 FAT 自称 64 MB)/`logfs` 都在 **LUN4** |
| `research/t3_fat_hypothesis.md:374` | 同源日志的 `[54]…[58]` 与"`[58]` 无 returned"（与 §1.2 一致） |
| `windows-v8-usb-debug/REPORT-PMIC-GATE.md:428,548` | 「XhciDxe::Start 由 BDS ConnectAll 触发」未证点（R1） |

---

## 9. 给主线的一句话

**T1 落地形态 = `MsBootPolicy.c:636` 一行换成 `ConnectInternalStorage()`（只对 `VenHw(860845C1-…)` 的 LU0 做 `ConnectController(…, TRUE)`），外加 `#include <Protocol/BlockIo.h>` 和 INF 里加 `gEfiBlockIoProtocolGuid`；日志已证明这一行是"整场唯一一次 FAT 来源"，而它 4 个 handle 之后就是 LUN4 的死点——把这两件事拆开，就是 T1 的全部内容。**

# t6 · 修好 HideUfsLun4 注入 + 下一版镜像补丁清单

- 任务：t6（win-side），2026-12-02 23:0x–23:3x
- 边界：**严格只读**。没有改任何源码、没有编译、没有碰设备。所有写操作只落在 `E:\rom\work\woa\research\` 与本轮 WSL 的 `/tmp/t6/` 草稿目录。
- 真实构建树：WSL `ub` 发行版 → `/root/woa/uefi-tb128fu`（下称 **$T**）。默认发行版 Ubuntu 的 vhdx 已丢，必须 `wsl -d ub`。
- 本次新增交付物：
  - `E:\rom\work\woa\research\hide_lun4_v2.py` —— 修正后的注入器（`--check` 只打印 diff / `--apply` 落盘，幂等，**保 CRLF**）
  - `E:\rom\work\woa\research\hide_ufs_lun4.patch` —— 118 行 unified diff，**已在 $T 实跑 `git apply --check` = exit 0**
  - 本文件

---

## 0. 结论先行

1. **旧注入脚本从头到尾没有一次真正生效，而且它自己会报"Applied"。** 三处结构性错误叠在一起：根路径写的是 `/home/pluto/uefi_work/Mu-Silicium`（不存在）；第一个 replace 锚点 `#include <Protocol/EFIScm.h>` **在真实文件里根本不存在**（真实文件只有 4 个 include），于是 `str.replace()` 静默 no-op、**函数体从未被插入**；第二个 replace（插入调用）恰好匹配成功 ⇒ 文件里出现 `HideUfsLun4 ();` 但没有定义 ⇒ 脚本的 `assert "HideUfsLun4 ();" in s` **通过**、打印 "Applied"。
2. **更糟的是它是"半应用即终态"**：脚本开头的幂等判据是 `if "HideUfsLun4" in s: print("already applied"); exit(0)`。一旦只插入了调用，**再跑多少次都会走这条分支**，永远补不上函数体。这解释了为什么"我们以为打过补丁"，而 `$T` 里 grep 不到任何痕迹——真实情况是脚本**一次都没在这个树上跑过**（文件 mtime 仍是 checkout 时的 11-21 16:03），但即便跑过也会得到同样的空结果。
3. **hook 位置本身是对的，会执行。** `BdsEntry.c:927` **无条件**调用 `PlatformBootManagerBeforeConsole()`（在 connect 控制台之前、在 boot option 派发 `BootBootOptions` 之前）；`SiliciumPkg/Library/BootManagerLib/BootManager.c:39 → :56` 无条件调用 `DeviceBootManagerBeforeConsole (NULL, NULL)`；后者在 `QcomPkg/Library/PlatformBootManagerLib/PlatformBootManager.c:17-22` 是**空实现 + `return NULL`**，就是给 OEM 预留的扩展点。我们的两条实测路径（exp15 走 `Internal Storage`→`MsBootPolicy`，exp16 走 `BootManagerMenuApp`）都经过这里。
4. **注入时 handles 一定在**（这是"能不能 hide 到"的关键，见 §3.3）：`UFSDxe` 的 INF 是 **`MODULE_TYPE = DXE_DRIVER` / `ENTRY_POINT = EfiEntry`**，LUN 的 `BlockIo` 是它在 DXE 派发阶段直接建的，不靠 DriverBinding。日志 `BMCONN: iter 1, 239 handles` 的**第一遍快照**里就已经有 `[54..58] VenHw(...)` 这几个 UFS LUN 句柄，而第一遍的快照发生在任何 `ConnectController` 之前 ⇒ BDS 阶段（含 BeforeConsole）能看见 LUN4。
5. **顺序在 2026-12-02 晚被队长改过（以 §5.0 为准）：先上 ② `hide_ufs_lun4.patch`，① `mu-fat-fixes`（含一行 `FATBIND` 诊断）降为第二批。** ② 的理由是它覆盖 M1/M2 两种失败形态（BDS 阶段就卸 LUN4 BlockIo，Fat 一次都读不到）；① 的两条判断都在读完 BPB 之后，若挂死发生在 UFS 的 `ReadDisk` 里就执行不到。两个补丁都已备好并验证（`git apply --check` 均 = **exit 0**）。
6. **顺手两处更正（都写在本文件附录，供 t2/t5 采信）**：
   - 附 A：exp15/16/17 日志里的 `BMCONN: [n/239] VenHw(...)` / `returned` 格式**在当前树里 0 命中**（当前 `BmConnect.c` 只每 50 个句柄打一条 `connecting`，且 22:26 的 DEBUG FV 里也只有这串）⇒ **那批日志不是当前树/当前镜像产出的**，技术结论（LUN4 仍可见、挂死紧跟 Fat mount）不受影响，但下一版必须让日志可证伪地属于新镜像。
   - 附 B：**内存不是 M3→M4 的门槛**——我们自己的 `MEMMAP` 打印显示 `conv_total ≈ 5.70 GiB`、`conv_max = 5 GiB @ 0x80000000`。我在 t4 里把"内存图 69 MiB"列为 P0-1 是错的，见附 B。

---

## 1. A) 旧脚本为什么没命中（逐条对照）

### 1.1 两个旧脚本

| 文件 | 大小/时间 | 它做的事 |
|---|---|---|
| `E:\rom\work\woa\v8-src\TB331FC_UEFI\patch_hide_lun4.py` | 2,135 B / 11-28 21:48 | 先 `git checkout -- <file>` 复原，再两次 `str.replace`，最后 `open(p,'w').write(s)` |
| `E:\rom\work\woa\v8-src\TB331FC_UEFI\tb331fc_overlay\scripts\patch_hide_lun4.py` | 2,204 B / 11-28 21:49 | 同上，但根路径取 `sys.argv[1]`，默认 `/home/pluto/uefi_work/Mu-Silicium` |

（`E:\rom\TB331FC_UEFI\` 下是同一对文件的另一份拷贝，内容一致。）

### 1.2 失败点逐条

| # | 失败点 | 证据 | 后果 |
|---|---|---|---|
| 1 | **根路径错** | 默认 `Path("/home/pluto/uefi_work/Mu-Silicium")`；真实树 `/root/woa/uefi-tb128fu` | 不传 argv 直接 `FileNotFoundError`；若传了 argv，相对子路径其实是对的 |
| 2 | **锚点 #1 不存在** | 真实文件 line 1-4 只有 `DebugLib.h` / `UefiBootServicesTableLib.h` / `DeviceBootManagerLib.h` / `RfsProtectionLib.h`，**没有 `Protocol/EFIScm.h`**（那是另一份 `MsBootPolicy.c` 里的 include） | `s.replace(...)` 静默 no-op ⇒ **函数体与 include 一行都没进去**；`assert` 不检查它 |
| 3 | **半应用即终态** | 幂等判据 `if "HideUfsLun4" in s: print("already applied"); exit(0)`；而锚点 #2（插调用）是能匹配的 ⇒ 文件里只有 `HideUfsLun4 ();` | 第二次运行永远走"already applied"，**不会自愈**；且这种状态下编译必挂（隐式声明）或链接失败 |
| 4 | **只改 .c，不改 .inf** | `PlatformBootManagerLib.inf` 的 `[LibraryClasses]` 只有 `DebugLib / UefiBootServicesTableLib / RfsProtectionLib`，`[Guids]` 只有 `gUsbControllerInitGuid / gSdCardInitGuid`；**没有** `gEfiBlockIoProtocolGuid` / `gEfiDevicePathProtocolGuid`，也没有 `DevicePathLib / MemoryAllocationLib / BaseMemoryLib` | 原脚本函数体用了 `DevicePathFromHandle`（DevicePathLib）、`CompareGuid`（BaseMemoryLib）、`FreePool`（MemoryAllocationLib）、`gEfiBlockIoProtocolGuid` ⇒ 即使插进去也过不了 AutoGen/链接 |
| 5 | **CRLF 被吃掉** | 真实文件 `file` 显示 **`with CRLF line terminators`**；旧脚本 `open(p).read()` + `open(p,'w').write(s)` 在 Linux 上是 universal-newline：读时 `\r\n`→`\n`，写时保持 `\n` | 一次注入会把**整份文件**从 CRLF 改成 LF（93 行全变），review/回滚都变噪音 |
| 6 | **假成功** | 唯一断言是 `assert "HideUfsLun4 ();" in s`，即只验证"调用插进去了" | 打印 `Applied HideUfsLun4() to …`，但实际没有函数体 |

### 1.3 一句话总结

> 旧脚本的正确部分是**相对路径**（`Silicon/Qualcomm/QcomPkg/Library/PlatformBootManagerLib/PlatformBootManager.c`）和**函数体逻辑**；错的是**根路径、include 锚点、幂等判据、漏改 .inf、CRLF**。前三条合起来导致"永远不生效且永远自称成功"。

---

## 2. A) 修正后的注入（已离线验证）

### 2.1 目标文件与锚点（当前 93 行文件的结构）

绝对路径（WSL）：
```
/root/woa/uefi-tb128fu/Silicon/Qualcomm/QcomPkg/Library/PlatformBootManagerLib/PlatformBootManager.c
```

| 行 | 内容 | 用途 |
|---:|---|---|
| 1-4 | 4 个 `#include` | **锚点 1** = 第 4 行 `#include <Library/RfsProtectionLib.h>`（最后一行 include，全文唯一） |
| 6-13 | `STATIC VOID DummyNotify (...)` | 占位，不动 |
| **15-22** | `EFI_HANDLE EFIAPI DeviceBootManagerBeforeConsole (OUT EFI_DEVICE_PATH_PROTOCOL **DevicePath, OUT BDS_CONSOLE_CONNECT_ENTRY **PlatformConsoles) { return NULL; }` | **锚点 2**（`return NULL;` 在 **第 21 行**） |
| 24-43 | `DeviceBootManagerAfterConsole` | 不动 |
| 45-64 | `DeviceBootManagerOnDemandConInConnect` | 不动 |
| 66-93 | `ProcessBootCompletion` / `PriorityBoot` / `UnableToBoot` / `BdsEntry` | 不动 |

### 2.2 注入内容（`hide_ufs_lun4.patch` 里的实际文本）

**A. 在 line 4 之后加两个 include**（`Protocol/BlockIo.h` 提供 `EFI_BLOCK_IO_PROTOCOL` + `EFI_BLOCK_IO_PROTOCOL_GUID`；`Protocol/DevicePath.h` 提供 `VENDOR_DEVICE_PATH` + `HARDWARE_DEVICE_PATH` + `HW_VENDOR_DP` + `EFI_DEVICE_PATH_PROTOCOL_GUID`）：

```c
#include <Protocol/BlockIo.h>
#include <Protocol/DevicePath.h>
```

**B. 在 `DeviceBootManagerBeforeConsole` 之前插入（含注释原文）：**

```c
//
// Qualcomm UFS LUN 4: firmware-only partitions (logfs/rawdump/...).  Never a
// place Windows or the ESP lives, and home of two volumes that make
// EnhancedFatDxe spin inside BDS ConnectAll right after
// "Installed Fat filesystem" (a 64 MiB BPB inside a 1 MiB partition, and a
// FAT12 volume on 4 KiB sectors).  Dropping the LUN's BlockIo before the first
// ConnectAll keeps PartitionDxe from creating partition children for it, so
// the FAT driver never sees that LUN.  LUN 0 (Android + ESP) is untouched.
//
STATIC EFI_GUID  mUfsLun4Guid    = { 0xD33F1985, 0xF107, 0x4A85, { 0xBE, 0x38, 0x68, 0xDC, 0x7A, 0xD3, 0x2C, 0xEA } };
STATIC EFI_GUID  mBlockIoGuid    = EFI_BLOCK_IO_PROTOCOL_GUID;
STATIC EFI_GUID  mDevicePathGuid = EFI_DEVICE_PATH_PROTOCOL_GUID;

STATIC
BOOLEAN
IsSameGuid (
  IN EFI_GUID  *A,
  IN EFI_GUID  *B
  )
{
  UINT8  *Pa;
  UINT8  *Pb;
  UINTN  Index;

  Pa = (UINT8 *)A;
  Pb = (UINT8 *)B;
  for (Index = 0; Index < sizeof (EFI_GUID); Index++) {
    if (Pa[Index] != Pb[Index]) {
      return FALSE;
    }
  }

  return TRUE;
}

STATIC
VOID
HideUfsLun4 (
  VOID
  )
{
  EFI_STATUS                Status;
  EFI_HANDLE                *Handles;
  UINTN                     HandleCount;
  UINTN                     Index;
  EFI_DEVICE_PATH_PROTOCOL  *DevicePath;
  VENDOR_DEVICE_PATH        *VendorNode;
  EFI_BLOCK_IO_PROTOCOL     *BlockIo;

  Handles = NULL;
  Status  = gBS->LocateHandleBuffer (ByProtocol, &mBlockIoGuid, NULL, &HandleCount, &Handles);
  if (EFI_ERROR (Status) || (Handles == NULL)) {
    DEBUG ((DEBUG_WARN, "[TB331FC] HideUfsLun4: no BlockIo handle (%r)\n", Status));
    return;
  }

  DEBUG ((DEBUG_WARN, "[TB331FC] HideUfsLun4: %u BlockIo handles\n", (UINT32)HandleCount));

  for (Index = 0; Index < HandleCount; Index++) {
    DevicePath = NULL;
    Status     = gBS->HandleProtocol (Handles[Index], &mDevicePathGuid, (VOID **)&DevicePath);
    if (EFI_ERROR (Status) || (DevicePath == NULL)) {
      continue;
    }

    //
    // The UFS per-LUN device path is a bare VenHw(<per-LUN GUID>) node.
    //
    if ((DevicePath->Type != HARDWARE_DEVICE_PATH) || (DevicePath->SubType != HW_VENDOR_DP)) {
      continue;
    }

    VendorNode = (VENDOR_DEVICE_PATH *)DevicePath;
    if (!IsSameGuid (&VendorNode->Guid, &mUfsLun4Guid)) {
      continue;
    }

    BlockIo = NULL;
    Status  = gBS->HandleProtocol (Handles[Index], &mBlockIoGuid, (VOID **)&BlockIo);
    if (EFI_ERROR (Status) || (BlockIo == NULL)) {
      continue;
    }

    Status = gBS->UninstallProtocolInterface (Handles[Index], &mBlockIoGuid, BlockIo);
    DEBUG ((
      DEBUG_WARN,
      "[TB331FC] HideUfsLun4: handle %u BlockIo uninstalled -> %r\n",
      (UINT32)Index,
      Status
      ));
  }

  gBS->FreePool (Handles);
}
```

**C. 在 `DeviceBootManagerBeforeConsole` 的 `return NULL;` 之前插入调用：**

```c
  // Must run before the first EfiBootManagerConnectAll (MsBootPolicy/BDS
  // menu): UFSDxe is a DXE_DRIVER, so the per-LUN BlockIo handles already
  // exist here.
  HideUfsLun4 ();
```

### 2.3 为什么这样写就能"不碰 .inf"

| 原脚本用法 | 本方案替代 | 原因 |
|---|---|---|
| `DevicePathFromHandle()` | `gBS->HandleProtocol (…, &mDevicePathGuid, …)` | 不引入 `DevicePathLib` |
| `CompareGuid()` | 手写 `IsSameGuid()` 逐字节比 16 B | 不引入 `BaseMemoryLib` |
| `FreePool()` | `gBS->FreePool()`（BootServices） | 不引入 `MemoryAllocationLib` |
| `gEfiBlockIoProtocolGuid` / `gEfiDevicePathProtocolGuid`（需 INF `[Protocols]`） | 用头文件里的宏 `EFI_BLOCK_IO_PROTOCOL_GUID` / `EFI_DEVICE_PATH_PROTOCOL_GUID` 初始化本地 `STATIC EFI_GUID` | 不需要 `[Protocols]` 条目 |
| `DevicePathType()/DevicePathSubType()` 宏 | 直接读 `DevicePath->Type` / `->SubType` | 这两个宏在本树的 `MdePkg/Include/Protocol/DevicePath.h` 里**不存在**（实测 grep 0 命中），直接用字段最稳 |

⇒ **只改 1 个文件，`[LibraryClasses]`/`[Guids]`/`[Protocols]` 一行不用动**，这是能把"链接期翻车"概率压到最低的写法。

### 2.4 两个交付物的用法

```bash
# 只看 diff，不落盘（默认就是这个模式）
python3 E:/rom/work/woa/research/hide_lun4_v2.py --check --root /root/woa/uefi-tb128fu

# 落盘（幂等；保留 CRLF；第二遍会打印 "already applied"）
python3 E:/rom/work/woa/research/hide_lun4_v2.py --apply --root /root/woa/uefi-tb128fu

# 或者用 patch（同样已验证可应用）
cd /root/woa/uefi-tb128fu && git apply E:/rom/work/woa/research/hide_ufs_lun4.patch
```

### 2.5 离线验证（本次已实跑，结果如下）

| # | 命令 | 期望 | 本次实测 |
|---|---|---|---|
| 1 | `python3 hide_lun4_v2.py --check --root $T` | exit 0，输出 2 个 hunk | ✅ exit 0，`@@ -2,6 +2,103 @@`、`@@ -18,6 +115,11 @@` |
| 2 | `cd $T && git apply --check research/hide_ufs_lun4.patch` | exit 0 | ✅ **exit 0**（`1 file changed, 102 insertions(+)`） |
| 3 | `--apply` 到临时副本两次 | 第二遍 `already applied`；`file` 仍是 CRLF | ✅ `eol preserved: CRLF` / 第二遍 `already applied (eol=CRLF)` |
| 4 | `patch -p1` 打到临时副本后与 `--apply` 结果 `cmp` | 完全一致 | ✅ `ROUNDTRIP IDENTICAL` |
| 5 | 注入后 grep | `HideUfsLun4` 出现在定义+调用两处、`0xD33F1985` 一处 | ✅ def/call 2 处、GUID 1 处（93 → 195 行） |
| 6 | 真机/构建期 | 需要新镜像 | ⏳ 未做（本轮不编译） |

> 注入后的**运行期**验证判据（下一版开机时看日志）：
> - 看到 `[TB331FC] HideUfsLun4: N BlockIo handles`，且 **N > 0** ⇒ 假设成立（BDS 阶段手里就有 UFS 句柄）；
> - 随后一行 `[TB331FC] HideUfsLun4: handle k BlockIo uninstalled -> Success` ⇒ LUN4 已被摘掉；
> - 若打印 `no BlockIo handle (Not Found)` ⇒ §3.3 的推理在这台机器上不成立，改走 §3.5 的备选挂点。

### 2.6 回滚

```bash
cd /root/woa/uefi-tb128fu
git checkout -- Silicon/Qualcomm/QcomPkg/Library/PlatformBootManagerLib/PlatformBootManager.c
# 或：patch -p1 -R < E:/rom/work/woa/research/hide_ufs_lun4.patch
```

---

## 3. B) 这条 hook 到底会不会在我们的启动路径上跑

### 3.1 调用链（全部在 $T 里实读）

```
DxeCore 派发完全部 DXE 驱动（UFSDxe 是 DXE_DRIVER，其 EfiEntry 在此建好各 LUN 的 BlockIo）
  └─ BdsEntry()                                    Mu_Basecore/MdeModulePkg/Universal/BdsDxe/BdsEntry.c
       ├─ :509  EfiBootManagerConnectAll()          ← 条件：ReconnectAll && LoadOptionType==Driver，我们不满足
       ├─ :927  PlatformBootManagerBeforeConsole()  ← **无条件**，在 connect 控制台之前
       │     └─ Silicon/Silicium/SiliciumPkg/Library/BootManagerLib/BootManager.c:39
       │          ├─ :42  Signal EndOfDxe
       │          ├─ :45  DispatchDeferredImages
       │          ├─ :48  MsBootOptionsLibRegisterDefaultBootOptions   ← 注册 "Internal Storage" 等 FV BootOption
       │          ├─ :51-53 UpdateConsoleVariable
       │          └─ :56  DeviceBootManagerBeforeConsole (NULL, NULL)  ← **无条件**
       │                   └─ Silicon/Qualcomm/QcomPkg/Library/PlatformBootManagerLib/PlatformBootManager.c:17-22
       │                        { return NULL; }        ← 我们的注入点
       ├─ :947-958 EfiBootManagerConnectAllDefaultConsoles()      （只连控制台）
       ├─ :971  PlatformBootManagerAfterConsole()                 （画 logo / 按键回调）
       └─ :1135+  BootBootOptions() → EfiBootManagerBoot() → "Internal Storage" →
                  LoadImage(MsBootPolicy.efi) → MsBootPolicy.c:636  EfiBootManagerConnectAll()   ← 真正挂死的地方
```

### 3.2 我们走的不是"进菜单"路径，但也经过 :927

- `[Bds]Booting Internal Storage` 发生在 `:1135` 之后的派发循环里 ⇒ 在 `:927` **之后**，所以 hook 早就跑过了。
- 实测两条路径都经过了它：
  - exp15：`[Bds]Booting Internal Storage` → `MSBP: entry, parm=SSD` → `MSBP: ConnectAll BEGIN`（走 FV boot option → MsBootPolicy）
  - exp16：`[Bds]Booting BootManagerMenuApp` → `BMCA: console#1 BEGIN` → ConnectAll（走菜单 app，它内部也调 `EfiBootManagerConnectAll`）
- ⇒ **"不进菜单就不会执行 BeforeConsole"这个担心不成立**：`PlatformBootManagerBeforeConsole` 在 EDK2 BDS 里是启动主流程的固定一步，与是否进菜单无关。

### 3.3 关键前提：注入的那一刻，UFS 的 BlockIo 句柄存在吗？

这是本方案唯一真正有风险的地方，答案：**存在**，三条独立证据：

1. **`UFSDxe` 的模块类型**（`$T/Binaries/<device>/QcomPkg/Drivers/UFSDxe/UFSDxe.inf`）：`MODULE_TYPE = DXE_DRIVER`、`ENTRY_POINT = EfiEntry` ⇒ 它的 `Start()` 不存在，LUN 的 `BlockIo` 是**入口点里直接装**的，随 DXE 派发完成而存在（早于 BDS）。
2. **日志的第一遍快照**：exp15/exp16 都打印 `BMCONN: iter 1, 239 handles`，而 `[54..58]` 就是 `VenHw(860845C1…) / (8D90D477…) / (EDF85868…) / (1AE69024…) / (D33F1985…)` 这一串 UFS LUN 设备路径。`iter 1` 的快照发生在**任何 ConnectController 之前**，所以这些句柄在 ConnectAll 之前就存在。
3. **`PartitionDxe` 的行为**：只有 `BlockIo` 存在它才会建分区子句柄；日志里 Fat 的成功挂载发生在 `ConnectAll` 的 `ConnectController` 之后 —— 与"LUN 的 BlockIo 先有、分区后建"完全一致。

⇒ 在 `DeviceBootManagerBeforeConsole` 里卸载 LUN4 的 `BlockIo`，会让 `PartitionDxe` 永远不为它建分区，也就没有 Fat 绑定。

### 3.4 如果这条推理错了（保险）

注入代码自带了诊断打印。新镜像开机日志里：
- `[TB331FC] HideUfsLun4: N BlockIo handles` 且 N>0 → 推理成立；
- `no BlockIo handle (Not Found)` → **立即改用 §3.5 的挂点 B**，不要盲目重刷。

### 3.5 备选挂点（按侵入度排序）

| # | 挂点 | 绝对路径 / 函数 | 优点 | 代价 |
|---|---|---|---|---|
| A（当前方案） | `DeviceBootManagerBeforeConsole` | `Silicon/Qualcomm/QcomPkg/Library/PlatformBootManagerLib/PlatformBootManager.c:17` | 只改 1 文件、不动 INF、是 OEM 预留扩展点 | 依赖"BDS 阶段句柄已在"（§3.3 已证） |
| B | `EfiBootManagerConnectAll` 开头，`BmConnectAllDriversToAllControllers` 之前 | `Mu_Basecore/MdeModulePkg/Library/UefiBootManagerLib/BmConnect.c`（`EfiBootManagerConnectAll` 在 **:87**，`BmConnectAllDriversToAllControllers` 在 **:20**） | **最稳**：就在取 239 句柄快照的那一行之前，绝不早也不晚 | 动 Mu_Basecore（这个子模块已经被我们改得很脏：`BMCONN:` 打印就在这里，改动会与调试打印混在一起） |
| C | `DeviceBootManagerBdsEntry` | 同 A 文件 **:89**（由 `BootManager.c:240 PlatformBootManagerBdsEntry → DeviceBootManagerBdsEntry` 调用） | 比 A 更早，仍在 BDS 内 | 该钩子还夹着 `SetupSecureBoot()` / `UpdateAcpiTables()`，语义上不属于"hide 某个 LUN" |
| D | `PlatformBootManagerAfterConsole` | `BootManager.c:99` | 也能跑到（仍在 `:1135` 派发之前） | 已经画了 logo、注册了按键回调；失败时的表现更像"卡在开机图"，诊断信息更少 |

> **不建议**放在 Fat 驱动里做"按分区过滤"（那是 ① 的职责），也不建议回到 `HideUfsLun4` 的老位置之外的任何"更早"的点（PEI/SEC 里根本没有 BlockIo）。

---

## 4. C) 下一版镜像的补丁清单与执行顺序

> 顺序 = 依赖顺序。**同一版只应用一条"行为变更"**（见 §5）。

| # | 文件绝对路径 | 改什么 | 用哪个脚本/patch | 前置条件 | 离线验证（改对了的判据） | 回滚 |
|---|---|---|---|---|---|---|
| **①** | `$T/Mu_Basecore/FatPkg/EnhancedFatDxe/Init.c` | **三处**：①`Volume->VolumeSize` 之后加"卷声明尺寸 > 分区尺寸 ⇒ `EFI_VOLUME_CORRUPTED`"；②`FatType==Fat12` ⇒ `EFI_UNSUPPORTED`；③`FatOpenDevice` 入口加一行 `FATBIND:` 诊断（队长要求，§4.6）。合计 **25 insertions / 3 hunk** | **`E:\rom\work\woa\research\mu-fat-fixes+FATBIND.patch`**（= 上游 `mu-fat-fixes.patch` + 诊断行已合成；上游原件在 `E:\rom\work\woa\win-drivers\_src\topaz-woa\uefi\patches\mu-fat-fixes.patch`） | 无 | `cd $T && git apply --check <patch>` = **exit 0**（本轮实测 ✅，路径已带 `Mu_Basecore/` 前缀，**不再需要 `--directory`**）；应用后 grep：`exceeds partition` 1 次、`skipping FAT12 volume` 1 次、`FATBIND:` 1 次；`file` 仍 CRLF | `git apply -R <patch>` 或 `git checkout -- Mu_Basecore/FatPkg/EnhancedFatDxe/Init.c` |
| **②** | `$T/Silicon/Qualcomm/QcomPkg/Library/PlatformBootManagerLib/PlatformBootManager.c` | 加 2 个 include + `IsSameGuid` + `HideUfsLun4`（§2.2），并在 `DeviceBootManagerBeforeConsole` 里调用 | `E:\rom\work\woa\research\hide_lun4_v2.py` 或 `hide_ufs_lun4.patch` | 建议在 ① 之后单独一版 | `git apply --check` = **exit 0**（本轮实测 ✅）；`--check` 输出 2 hunk / 102 insertions；`file` 仍 CRLF | `git checkout --` 该文件；或 `patch -p1 -R` |
| **③** | `$T/Silicium-ACPI/Platforms/Xiaomi/tapas/DSDT.aml`（4 420 B → 替换成 **3 771 B**） | 换表：把 v8 现在用的 **tapas 原版 4420 B**（有 `UFS0`，**无** `PNP0D10`/`GPU0`）换成器件版 **3771 B**（`UFS0`+`USB0(PNP0D10)`+`GPU0(TPZG0610)`+`_DDN`）。**原因**：`tb331fc.dsc:89` 与 `tb331fc.fdf:54` 现在都指向 `tapas/AcpiTables.inf`，而 `Platforms/Lenovo/tb331fcPkg/AcpiTables/` 在 git 里是 **deleted** 状态 ⇒ 逐字节证明 v8 打的就是 tapas 表 | 源文件 `E:\rom\work\woa\acpi\dsdt-tb331fc-win\DSDT.aml`（sha256 前缀 `053AEDAF…`，3771 B，`AcpiTables.inf` 同目录） | 换表前先确认不需要动 dsc/fdf（换同名文件即可）；若改走"恢复器件 pkg 的 AcpiTables"，则**还必须**让 `Common/`、`Divar/` 的相对路径可解析（多一层风险，不推荐首版走） | ①`sha256sum` 应为 `053AEDAF…`；②重建后从新 FD 抽 DSDT：`iasl -d` 后 grep 到 `_HID "PNP0D10"`、`0x04E00000`、`IRQ 0x11F`、`TPZG0610`；③`acpi-win-compat-20261130/scripts/01_extract_acpi.py` 可直接对新 FD 复跑 | `git -C Silicium-ACPI checkout -- Platforms/Xiaomi/tapas/DSDT.aml`（注意它是 **submodule**，会显示为 dirty） |
| ④（护栏，非补丁） | `$T/Mu_Basecore/MdeModulePkg/Library/UefiBootManagerLib/BmConnect.c` | **不要**把逐句柄的 `VenHw(...)`/`returned` 打印加回来 | —— | —— | 该文件 :43-50 的注释已写明：每次 DEBUG 都是一次 9.6 MiB 帧缓冲回写，打印 239 个句柄 × 多轮会变成"几分钟龟速 = 看起来像挂死" | —— |
| ⑤（可选，诊断） | 同上 / `Tb331fcLogDumpDxe.c` | 在启动 banner 里打一个"补丁版本号"（例如 `T6P1`），让日志能证明自己来自新镜像 | 手改 | 见附 A | 日志首屏出现该字符串 | 删除该行 |
| **F1（暂缓，非本轮）** | `$T/Platforms/Lenovo/tb331fcPkg/Library/MemoryMapLib/MemoryMapLib.c`（+ 是否需要 `RamManagerDxe` 的行为调整） | **把 `removed_region@0x60000000` 这段 `no-map` 保留区从"被补成 conv"改回"始终 Reserv"**。理由见附 B：`TzAppsRegnAddr=0x61800000` 整段落在 `removed_region` 里，现在被 `RamManagerDxe` 当空洞补成 `EfiConventionalMemory`，只是因为低地址还没碎片化才没被吃到 | 尚未写；先出一份只读的地址比对（`fdt0.dts` 的 `removed_region` vs MemoryMapLib 的 `Removed/TZ Apps` 条目） | **必须等 M3 通了再做**（本轮上它会同时改两个变量） | 判据：新镜像日志的 `MEMMAP:` 里 `0x60000000 + 0x3900000` 不再出现在 `conv` 列表里 | `git checkout --` 该文件 |

**不要**在本轮碰的东西：`MemoryMapLib`（**暂缓，不是不需要**——见下表 F1 与附 B）、`ConfigurationMapLib`、`BootShim`、`ABL`/`xbl`、GPT、`super`。

### 4.6 ① 里那一行 `FATBIND` 诊断（队长要求，已合进补丁）

**放在哪**：`FatOpenDevice` 入口、局部变量声明之后、读 BPB 之前。前置条件已核：`Volume->BlockIo = BlockIo;` 在 `Init.c:52` 赋值，`FatOpenDevice (Volume)` 在 `:93` 才被调用 ⇒ 进入函数时 `Volume->BlockIo->Media` 一定有效。

**代码（补丁里的实际文本，1 条 `DEBUG` 语句）**：
```c
  DEBUG ((DEBUG_WARN, "FATBIND: handle=%p BlockSize=%u LastBlock=%lu MediaId=%u\n", Volume->BlockIo, Volume->BlockIo->Media->BlockSize, Volume->BlockIo->Media->LastBlock, Volume->BlockIo->Media->MediaId));
```

**对队长原稿的一处必要修正**：原稿写的是 `Volume->BlockSize`，但 `FAT_VOLUME` **没有** `BlockSize` 字段（`Fat.h:324-327` 只有 `BlockIo` / `DiskIo` / `DiskIo2` / `MediaId`；`UINT32 BlockSize` 是 `FAT_DISK_IO` 的字段，`Fat.h:169`）⇒ 照原稿写会**编译不过**。改用 `Volume->BlockIo->Media->BlockSize`。另一处是语义提醒：`Media->LastBlock` 是**最后一个块的索引（块数 − 1）**，所以判读表里的期望值如下（队长原稿的 `2048`/`46080` 是块数，实际打印会少 1）：

| 卷 | 字节 | 块数（4096 B） | 期望 `LastBlock` | 备注 |
|---|---:|---:|---:|---|
| `bluetooth_a` / `bluetooth_b` | 1,048,576 | 256 | **255** | BPB 却自称 64 MiB ⇒ 补丁 ① 应把它拒掉 |
| `logfs` | 8,388,608 | 2,048 | **2,047** | FAT12@4K ⇒ 补丁 ② 应把它拒掉 |
| `splash` | 34,226,176 | 8,356 | 8,355 | 头 4 KB 全零 |
| `rawdump` | 134,217,728 | 32,768 | 32,767 | 有 `Raw_Dmp!` 超级块，在用 |
| `modem_a` / `modem_b` | 188,743,680 | 46,080 | **46,079** | 合法 FAT16@4K，**必须仍然挂上** |
| `metadata` | 67,108,864 | 16,384 | 16,383 | Android metadata |
| `lenovocust`（现役 ESP） | 314,572,800 | 76,800 | **76,799** | 我们的 PE 卷，**必须仍然挂上** |

**它怎么把 M1 / M2 分开**：

| 日志形态 | 结论 | 下一步 |
|---|---|---|
| `modem_a` 有 `FATBIND` 行，**但 LUN4 那几个卷一行都没有** | **M1**：UFS 层在 `ReadDisk` 上不返回（挂死发生在 Fat 之前） | ① 无效；转 ② + 在 UFS 驱动侧打印每个 LUN 的 `ReadDisk` 进出 |
| 有 `FATBIND … LastBlock=255`（bluetooth）或 `2047`（logfs），随后**没有**第二行、也没有 `FAT: …ignoring/skipping` | **M2**：已经进到簇遍历/BPB 校验之后才挂 | 说明毒卷不止这两条规则能覆盖，把该卷的 BPB 全字段打出来 |
| 有 `FATBIND` 行 + `FAT: volume size … exceeds partition` / `FAT: skipping FAT12 volume`，且 `ConnectAll` 走完 | ✅ **① 生效** | 进 M3 后半段；② 永久不上 |
| `modem_a` / `lenovocust` 的 `LastBlock` 与上表不符 | 我们对"分区大小"的认知错了（GPT 实际值与 `device-profile` 不同） | 先修认知，别改代码 |

**成本**：每个卷 1 行、十几行封顶，不进入"239 句柄 × 多轮"的模式（§4 的 ④ 护栏讲的就是那个雷区）。

---

## 5. C) 本轮上哪一条（⚑ 顺序已被 §5.0 变更：**② 先、① 后**）

### 5.0 ⚑ 2026-12-02 晚 · 队长决定变更（**以本节为准**，覆盖 §5.1–§5.4 里的顺序）

**新顺序：② `hide_ufs_lun4.patch` 第一优先；① `mu-fat-fixes+FATBIND.patch` 第二批（defense-in-depth）。**

**技术理由（队长的论证，我核对成立）**：

- `mu-fat-fixes` 的两条判断都在 `FatOpenDevice` **读完 BPB 之后**才轮到：`DiskIo->ReadDisk (…, 0, sizeof (FatBs), &FatBs)` → `Volume->VolumeSize` 比较 → `FatType == Fat12` 判断（本地 `Init.c` 实际行序）。若挂死发生在 **UFS 层那次 `ReadDisk` 根本不返回**（topaz 补丁注释原文写的就是 "hangs the **UFS** driver"），补丁**执行不到**。
- `HideUfsLun4` 在 **BDS 阶段**就卸载 LUN4 的 `BlockIo` ⇒ `PartitionDxe` 不建分区、FatDxe 一次都不读 ⇒ **对 M1 与 M2 都成立**。

⇒ 顺序调换。我的"单变量"论证没被推翻：仍然一次只加一个**行为变更**，只是把覆盖更全的那条放前面。

> ⚠ **同一条前提必须标清（否则验收会拿错基线）**：队长用"v8 能到 bootmgfw ⇒ v8 打了 `HideUfsLun4` ⇒ 本次是回归到已知可用配置"作为排序依据。这条**与我们的现场日志矛盾**：exp15/exp16 里明确有 `[58/239] VenHw(D33F1985…)` 紧跟 `Installed Fat filesystem`——v8 若真摘了 LUN4，这两行不可能出现。二者只能有一个对，唯一自洽的解释就是**附 A 那条"日志不是当前镜像产出的"**。所以：**顺序按队长定，但"v8 一定有 HideUfsLun4"仍是【未证】**，不要拿它当回归基线。

#### 5.0.1 应用方式（二选一，幂等）

```bash
# 方式 A（推荐：先看 diff 再落盘；自带锚点断言 + CRLF 保护）
python3 E:/rom/work/woa/research/hide_lun4_v2.py --check --root /root/woa/uefi-tb128fu
python3 E:/rom/work/woa/research/hide_lun4_v2.py --apply --root /root/woa/uefi-tb128fu

# 方式 B（patch）
cd /root/woa/uefi-tb128fu && git apply E:/rom/work/woa/research/hide_ufs_lun4.patch
```

**改完必须 grep 到 2 处（函数定义 + 调用）**：
```bash
F=/root/woa/uefi-tb128fu/Silicon/Qualcomm/QcomPkg/Library/PlatformBootManagerLib/PlatformBootManager.c
grep -c "HideUfsLun4 (" "$F"   # 期望 2：1 处定义 + 1 处调用
grep -c "0xD33F1985"   "$F"    # 期望 1
file "$F"                      # 期望仍是 CRLF
python3 E:/rom/work/woa/research/hide_lun4_v2.py --apply --root /root/woa/uefi-tb128fu   # 第二遍期望 "already applied"
```

**INF 不用动**（§2.3 已论证）：注入只用 `gBS->LocateHandleBuffer / HandleProtocol / UninstallProtocolInterface / FreePool` + `EFI_BLOCK_IO_PROTOCOL_GUID` / `EFI_DEVICE_PATH_PROTOCOL_GUID` 宏 + 手写 16 字节 GUID 比较；**不引入** `DevicePathLib` / `BaseMemoryLib` / `MemoryAllocationLib`，**不引用** `gEfiBlockIoProtocolGuid` / `gEfiDevicePathProtocolGuid` 这两个 extern 变量 ⇒ `[LibraryClasses]` / `[Guids]` / `[Protocols]` **一行都不用加**。

#### 5.0.2 验收判据（按**真实存在**的日志串写）

先纠正一条会让人白等的细节：**当前树的 `BmConnect.c` 只每 50 个句柄打一条**（`BMCONN: [%d/%d] connecting`），所以 `[58/239] …` 这种逐句柄行**根本不会打印**（只有 0/50/100/150/200）。"要么不出现、要么出现后有 `returned`"这条判据只对**旧的 verbose 构建**成立。用当前树重建后请改用下面这套（串名都已在 `MsBootPolicy.c` / `PlatformBootManager.c` 里核过）：

| # | 期望看到的串 | 出处 | 含义 |
|---|---|---|---|
| 1 | `[TB331FC] HideUfsLun4: N BlockIo handles`（N>0） | 我们加的 | BDS 阶段确实拿到了 BlockIo 句柄 |
| 2 | `[TB331FC] HideUfsLun4: handle k BlockIo uninstalled -> Success` | 我们加的 | LUN4 被摘（k = 索引） |
| 3 | **不再有** `D33F1985-F107-4A85-BE38-68DC7AD32CEA` 出现在任何 `BMCONN` 行 | BDS | LUN4 不再被枚举 |
| 4 | `MSBP: ConnectAll BEGIN` → **`MSBP: ConnectAll DONE`** | `MsBootPolicy.c:638/640` | **ConnectAll 走完 = 挂死解除的第一硬判据** |
| 5 | `MSBP: CleanLoadOptions DONE` | `:643` | 流程继续 |
| 6 | `MSBP: attempt boot type 1 (index 0)` + `MSBP: HDD case, setting console mode` | `:649/673` | 进入 HDD 分支 |
| 7 | `MSBP: Found N handles` / `MSBP: N handles survived filtering`（N≥1） | `:340/343` | 有可引导的 SimpleFileSystem |
| 8 | `MSBP: Selecting device <devpath>` | `:365` | 选中的是哪个卷（应指向我们的 PE 卷 `lenovocust`，300 MiB FAT32） |
| 9 | `MSBP: StartImage on vol k …` → `MSBP: vol k boot -> %r` | `:387/390` | 开始跑 `\EFI\BOOT\BOOTAA64.EFI` |
| 10 | **没有** `Installed Fat filesystem …` 出现在 LUN4 相关行之后 | Fat | LUN4 的卷不再被挂载 |

判读：
- 1+2 有、4 有、10 不出现 ⇒ **② 生效**，进 M3 后半段（bootmgfw → winload）。
- 1 打印 `no BlockIo handle (Not Found)` ⇒ §3.3 的推理不成立 → 改挂点 B（`BmConnect.c:87` 之前）。
- 1+2 有但 4 仍不出现 ⇒ 挂死不在"LUN4 被 Fat 绑定"这条路上 ⇒ **立刻走第二批 ①**，并同时给每个 LUN 打 `ReadDisk` 进出（M1 取证）。

#### 5.0.3 第二批：①（defense-in-depth，含"② 无效就直接跳"的分支）

`E:\rom\work\woa\research\mu-fat-fixes+FATBIND.patch`（= 上游 `mu-fat-fixes` 两处判断 + 一行 `FATBIND:` 诊断，25 insertions / 3 hunk，`git apply --check` = **exit 0**）。定位从"本轮唯一变量"改为**第二批**：Windows 内核自己枚举 UFS 时仍会遇到那两个毒卷（`bluetooth_*` 的 64 MiB BPB、`logfs` 的 FAT12@4K），所以 ① 早晚要上。

```
② 生效 → 下一版带上 ①（此时它是"防止 Windows 侧再踩"的独立变量）
② 无效 → 立刻单独上 ①（单变量：只加两条判断 + FATBIND 一行）
```

#### 5.0.4 ④ 与 `FATBIND` 的保留

- ④ 护栏不变：**别**把逐句柄 `VenHw(...)`/`returned` 打印加回来（`BmConnect.c` 注释已写明：每次 DEBUG = 一次 9.6 MiB 帧缓冲回写，239 句柄 × 多轮 = "几分钟龟速，看起来跟挂死一模一样"）。
- `FATBIND:` 那**一行**保留在 ① 里。**注意：② 生效时 LUN4 的卷到不了 `FatOpenDevice`，这行不会触发**——它的价值只在"万一"（② 无效，或别的卷也有问题）时一次性给出"哪个卷 / 多大 / 什么 BlockSize"。

---

### 5.1 判断（⚑ 已被 §5.0 覆盖，仅留作论证记录）

> **【已被 §5.0 取代，仅留档】** 原判断：本版只应用 ① = `mu-fat-fixes` + 一行 `FATBIND` 诊断（同一个补丁文件 `mu-fat-fixes+FATBIND.patch`，25 insertions），② 准备好但不开。**2026-12-02 晚改为 ② 先、① 后，见 §5.0。**

### 5.2 理由

1. **单变量原则**：① 与 ② 都会改变 `ConnectAll` 的结果，同时上就无法区分"是 FAT 卷被判死"还是"LUN4 被摘掉"在起作用——而这两种结局对下一步的指令完全不同（前者可以继续用 LUN4，后者永远失去 logfs/rawdump）。
2. **① 有独立的、跨设备的机制证据**：topaz（同为 SM6225 / Xiaomi 同族分区布局）把这两条**写在注释里**——`…bluetooth_a/b: 64 MiB FAT inside a 1 MiB partition hangs the UFS driver` 与 `FAT12 with 4 KiB sectors (Xiaomi logfs) hangs this driver`；而我们在 TB331FC 上实测到的是**同两件事**（BPB 谎报、logfs=FAT12@4K）。这不是"试试看"，是把已知病因对齐。
3. **① 的爆炸半径最小**：35 行、一个文件、无 INF/dsc/fdf 改动、不改变"哪些分区可见"（`modem_a` 等合法卷仍然挂得上），失败时现象与现在**可区分**（补丁自身的 `DEBUG` 会打出 `FAT: skipping FAT12 volume` / `FAT: volume size … exceeds partition`）。
4. **② 会掩盖病因**：摘掉整条 LUN4 之后，即使不再挂死，也**无法再回答**"到底是哪个卷让 Fat 卡住"。而这个答案正是 t3 的交付物。
5. **① 的验证成本低**：不需要 GPT、不需要 PE 侧任何动作，重启一次看日志即可。

### 5.3 结果判读表（**针对 ① 这一批**；② 的判读见 §5.0.2）

| 观察 | 含义 | 下一步 |
|---|---|---|
| 出现 `FAT: skipping FAT12 volume` 与/或 `FAT: volume size … exceeds partition, ignoring`，且 `ConnectAll` 走完（出现 `BMCA: controllers DONE` / `ConnectAll complete`） | ✅ **① 生效，t3 假设成立** | 进 M3 的下一步（bootmgfw→winload），② 永久不上 |
| 两条补丁消息都出现，但**仍在** `[58/239]` 附近停住（无 `ConnectAll complete`） | ❌ 病因不在 Fat（或在别的卷/别的驱动） | 下一版上 **②**（单变量），并用它的 `HideUfsLun4: … uninstalled` 打印确认句柄被摘 |
| 只出现 `skipping FAT12 volume`，`bluetooth` 那条没触发（或反之） | 只有一个毒卷 | 记录哪一个；仍按上一行处理 |
| 出现全新的 `EFI_VOLUME_CORRUPTED`/`Unsupported` 之外的异常，或直接复位 | ① 引入了新问题（例如某个我们依赖的卷被判死） | 立即 `git apply -R` ① 回滚，改上 ② |

### 5.4 什么情况下立刻改主意

- 若 ① 后日志在**同一个 `VenHw(D33F1985…)` 句柄**处停住，且**没有**任何 FAT 消息 ⇒ 说明挂死发生在 Fat 之前（UFS 驱动层读某个分区），此时 ② 也未必够，应把 ① 的补丁与 `02` 同时上，并把 LUN4 上每个分区的 `BlockIo` 逐个打印出来。
- 若 ① 后 `ConnectAll` 走完但**随后**在 boot 阶段崩，那属于另一个变量（bootmgfw/内存/显示），与本清单无关。

---

## 附 A · 观测链不一致（请 t2/t5 注意）

**事实**：exp15/16/17 三份日志里有大量 `BMCONN: [n/239] VenHw(<guid>)` 与 `BMCONN: [n/239] returned` 行；而

- 当前树 `Mu_Basecore/MdeModulePkg/Library/UefiBootManagerLib/BmConnect.c` 里只有 5 条打印，格式是 `BMCONN: iter %d, %d handles` / `BMCONN: [%d/%d] connecting` / `BMCONN: loop done, …` / `Dispatch BEGIN/DONE`，**每 50 个句柄才打一条**；
- `grep -rn "BMCONN"` 全树只命中 3 个文件（BmConnect.c、MsBootPolicy.c、Tb331fcLogDumpDxe.c），**没有任何一处**会打印 `VenHw(...)` 或 `returned`；
- 全树 grep `no devicepath` = **0 命中**；
- 22:26 构建出的 `Build/tb331fcPkg/DEBUG_CLANGPDB/FV/FVMAIN.Fv`（未压缩）里 `grep -a "no devicepath"` = **0**，`BMCONN:` 也只有 quiet 那几条。

⇒ **那批日志不是当前这棵树/这个 22:26 镜像产出的**（要么镜像更旧，要么日志与镜像对不上）。对技术判断的影响：

- **不受影响**：LUN4 的 BlockIo 在 `ConnectAll` 时仍可见、Fat 在 LUN4 上成功挂载后日志即止 —— 这两条在任何版本的打印格式下都成立。
- **受影响**：不能再用"日志里的 `[58/239]`"来代表 22:26 那个镜像的行为。下一版请务必让日志能自证来源（清单 ⑤：打一个补丁版本串）。

## 附 B · 内存图：**不是起不来的原因**，但**是"暂缓"，不是"不需要"**（F1）

t4 里我把"v8 只交出 69 MiB `EfiConventionalMemory` ⇒ ramdisk 建不出来"列为第一号门槛。**这一条被 exp15/exp16 的现场日志直接否掉**：这两份日志里的 `MEMMAP:` 行是我们自己的 `Tb331fcLogDumpDxe` 在 BDS 阶段调用 `gBS->GetMemoryMap()` 打印的：

```
MEMMAP: descriptors=88 conventional_blocks=13 conv_total_kb=5980536 conv_max_kb=5242880 conv_max_at=0x80000000 desc_size=48
MEMMAP:   conv 0x80000000 + 0x140000000 (5242880 KiB)
MEMMAP:   conv 0x67E00000 + 0x14E00000 (342016 KiB)
...
```

⇒ 运行期 **`conv_total ≈ 5.70 GiB`、最大连续块 = 5 GiB @ `0x80000000`**，装 284.5 MiB 的 WIM ramdisk 绰绰有余。`04-memmap.md` 那个"69 MiB"是**静态拆表**结论（只看了 `MemoryMapLib` 描述符），没有覆盖运行期扩张；`10-dt.md` 的 403 MiB 也只是其中一段。

**⚠ 但这是"推迟"，不是"不需要"（按队长 2026-12-02 的决定改写）**：

- t1 已用本机 `fdt0.dts` 证明 **`removed_region@0x60000000` 是 `no-map` 保留区**，而我们自己的 **`TzAppsRegnAddr = 0x61800000` 整段落在它里面**。
- 它现在之所以被 `RamManagerDxe` 补成 `EfiConventionalMemory`（日志里的 `conv 0x60000000 + 0x3900000`），**只是因为低地址还没碎片化、这块还没被真正分出去**。
- 一旦 M3 通了、Windows 内核接手整张 map，这块会被当成普通可用内存使用 ⇒ 写到 TZ/removed 区 ⇒ 以 **BSOD（`0x1A` / `0x50` 一类）**的形式回来。

⇒ 因此：**本轮不动 `MemoryMapLib`（避免多变量），但清单里必须保留这一条**（见 §4 表的 **F1（暂缓，非本轮）**）。它的完成条件是把 `0x60000000 + 0x3900000` 从"空洞补 conv"改成"始终 Reserv"，并以新镜像的 `MEMMAP:` 里该段**不再出现在 conv 列表**为判据。

（t4 那条 P0-1 已按此降级——是"不是起不来的原因"，不是"内存图没问题"；文件未改，以本条为准。）

## 附 C · 本轮实跑命令与结果（可复算）

```bash
# 目标文件与其形状
ls -la  $T/Silicon/Qualcomm/QcomPkg/Library/PlatformBootManagerLib/PlatformBootManager.c   # 1986 B / 93 行 / CRLF
cat -n  $T/Silicon/Qualcomm/QcomPkg/Library/PlatformBootManagerLib/PlatformBootManager.c   # 锚点：L4 最后一个 include；L21 return NULL

# hook 链路
sed -n '919,930p' $T/Mu_Basecore/MdeModulePkg/Universal/BdsDxe/BdsEntry.c                  # :927 无条件
sed -n '39,57p'   $T/Silicon/Silicium/SiliciumPkg/Library/BootManagerLib/BootManager.c      # :56 DeviceBootManagerBeforeConsole
grep -n MODULE_TYPE $T/Binaries/$(ls $T/Binaries | head -1)/QcomPkg/Drivers/UFSDxe/UFSDxe.inf

# 两个补丁的适用性（本轮实测）
cd $T && git apply --check -p1 --directory=Mu_Basecore /mnt/e/rom/work/woa/win-drivers/_src/topaz-woa/uefi/patches/mu-fat-fixes.patch   # exit 0
cd $T && git apply --check /mnt/e/rom/work/woa/research/hide_ufs_lun4.patch                                                              # exit 0

# 注入器自检
python3 /mnt/e/rom/work/woa/research/hide_lun4_v2.py --check --root $T    # 2 hunk / 102 insertions，exit 0
```

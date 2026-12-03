# t2 — ABL → UEFI → BDS → bootmgfw 启动链取证

> 任务：追清上游 Mu-Silicium（及 topaz-woa 的做法）从 BDS 到 bootmgfw 到底走哪条路，
> `MsBootPolicy` 的 SSD 序列与 `EfiBootManagerConnectAll` 是不是必经之路。
> 性质：**纯离线**。读本机 Mu-Silicium checkout + 本机已构建 FD 的审计产物 + topaz-woa 快照 + 本机既有 ABL 逆向报告。未接触设备。
> 编写：boot-hunt / 2026-12-02

---

## 0. 一页结论（先看这里）

| 问题 | 结论 | 关键证据 |
|---|---|---|
| **1. BDS 找到 boot option 后会不会调 `EfiBootManagerConnectAll`？** | **不会。** `BdsDxe` 正常启动路径**一次都不调** `ConnectAll`。全链唯一的全连接点在 **`MsBootPolicy.efi` 这个 FV 应用**里（`MsBootPolicy.c:636`），它是被注册成 boot option 的**一个普通 UEFI 应用**。 | `BdsEntry.c` 只有 `:509` 一处 `ConnectAll`，前置条件 `ReconnectAll && LoadOptionType==Driver`，正常启动不可达；`BootManager.c:39-58` 的 `BeforeConsole` 不调；`QcomPkg/.../PlatformBootManager.c:133` 的 `DeviceBootManagerBdsEntry` 不调。 |
| **`MsBootPolicy` 能不能整体替换掉？** | **不需要「替换」，直接「抢占优先级」更省事。** 它只是 BootOrder 末尾的一个应用；注册一条**带完整 device path**（ESP + `\EFI\Microsoft\Boot\bootmgfw.efi`）的 `Boot####` 到**第 0 位**，BDS 就永远先启动它，`MsBootPolicy` 根本不会被执行 → `ConnectAll` 永不发生。若坚持替换，改写的目标也只是「注册一条 boot option」这点活，不必自己 `LoadImage`。 | `MsBootOptionsLib.c:246-247` 用 `Position = (UINTN)-1`（**追加到末尾**）；`fd-dxe-audit/modules.txt:92` 证明我们的 FD 里就有 `MsBootPolicy`（`50670071-…`，`0x5703C`）。 |
| **2. topaz-woa 的菜单是自己实现的 DXE 应用吗？怎么交给 Windows？有没有 `SaveBootOption` / `LoadImage` 可抄？** | **不是应用，是 DXE 驱动的 `ReadyToBoot` 回调**（`TopazOtgDxe`，`EfiCreateEventReadyToBootEx`）。它**只画菜单、只做副作用**（改 DSDT、切 AB 槽、重启到 fastboot），**回车选「Windows」= 回调直接 `return`**，随后由 **BDS 自己**继续 `LoadImage/StartImage`。整棵 `uefi/` 树里 **`LoadImage`/`StartImage`/`SaveBootOption`/`bootmgfw` 零命中** ⇒ **没有可直接抄的直启代码**。但它有一份**比直启更值钱的东西**：`patches/mu-fat-fixes.patch`（FAT 卷比分区大 / 4 KiB 扇区 FAT12 → 直接判坏，因为这两类会让 **UFS 驱动在 ConnectAll 里挂死**）。 | `TopazOtgDxe.c:627`、`:506-611`（`OnReadyToBoot`）、`:602`（`break` 落到 Windows）、`:610`（`RaiseTPL` 交还给事件派发器）；全仓 grep 无 `LoadImage/StartImage/SaveBootOption/bootmgfw`。 |
| **3. boot header v4 是什么、为什么必须？我们打的哪个版本？Lenovo ABL 也要吗？** | v4 = Android boot image **header v4**（v3 + `signature_size`，`header_size=0x630`），语义是「**boot 里只有 kernel**，ramdisk/DTB 全部搬到 `vendor_boot`（+ `init_boot`）」。topaz 之所以必须 v4 是因为**小米 ABL** 的 `header_version ∈ {3,4}` 分支才认图；**我们联想 ABL 有完整可用的 v0/v1/v2 路径，v4 不是硬要求**，反而 v4 多一条硬依赖：**`vendor_boot` 分区必须存在且头是 `"VNDRBOOT"`**。我们现在的镜像打的是 **v4**（`tb331fc.toml: header_version = 4`；本机流程再用 `pack-v4` 改成「不压缩 + `text_offset=0` + `flags=0xa` + `ramdisk_size=0`」）。 | `abl-hdr-version/REPORT.md` §0/§1.2/§5.1：v1 路径完整可达、`QueryBootParams` 与版本无关；v4 分支 `0x8ffc→0x9010` 先 `LoadPartitionImage("vendor_boot")`；`Resources/Configs/tb331fc.toml`、`tapas.toml`；`mu_v4pack.sh:1-16`。 |
| **4. `fastboot boot` 从内存起 UEFI？** | **本机没有这条命令。** 联想 ABL 的 27 条命令表里**没有 `boot`**（不是被条件屏蔽，是**根本没注册**），真机返回 `unknown command`。所以「不写分区、纯内存试跑」这条路**在 TB331FC 上不存在**；替代是 `fastboot flash boot_b <img>` + **`fastboot continue`**（同一复位周期内重跑 `LoadKernel→BootLinux`）。**vbmeta 不用处理**：解锁机 AVB 失败走 `Device is unlocked, Skipping boot verification` 继续启动。 | `abl-cmd-surface/REPORT.md` §2.3 / §3 / §4 / §3.3（含 `0x7a69c→0x7a6e4` `"unknown command"` 与 `0x1baa0` AVB skip）；topaz 侧 `fastboot boot` 可用（`build_topaz_uefi.sh:5`、`docs/WINDOWS_USB_AND_INSTALL.md:14`），**那是小米 ABL**。 |

### 0.1 关于「我们卡在 ConnectAll」——这句前提需要修正

任务书的前提是「我们卡在 `EfiBootManagerConnectAll`」。按本机最新证据，这个归因**已经过期**：

1. **`windows-v8-usb-debug/REPORT-USB.md:291`**：录像里 UEFI 在 **26.88 s** 就到了 `NoBootOS`（= `PlatformBootManagerUnableToBoot`），说明默认链 `Internal Storage → USB → PXE` **每一项都跑完并返回了**——`ConnectAll` 那一轮没有挂死（挂死的话根本到不了 26.88 s）。
2. **`boot-cause-20261201/00-SUMMARY.md:3`**（本机最新状态，2026-12-01）：`UEFI(v8) → BDS 自动启动内部 FAT 的 \EFI\BOOT\BOOTAA64.EFI（bootmgfw 10.0.22621.1 ARM64）→ 读 BCD → 加载 \sources\boot.wim → 停在 Silicium logo + 白色转圈`。

⇒ **BDS 段已经通了，甚至 `bootmgfw` 已经被 `StartImage` 过。** 当前卡点在更后面（WIM→ramdisk 材料化 / 内核早期或 `BasicDisplay` 无输出，见 `boot-cause-20261201` 那 12 份报告）。
如果 12-02 又出现了新的「卡在 ConnectAll」现场，那份现场观测**优先于**本节；但请注意它必须能解释上面两条反证。

**但这不意味着 t2 没价值**：把 `ConnectAll` 从链上整个删掉，仍是**最省的降风险改动**——它一次性消掉「LUN4 扫描挂死 / 异常 FAT 卷挂死 / XHCI 端口重试慢 / USB 第二春 6 s 等待」这一整类问题，并把 BDS 段时间压到最短。§5 给三种改法的成本对照。

---

## 1. 证据基线

| 项 | 值 |
|---|---|
| Mu-Silicium 源码 | `E:\rom\TB331FC_UEFI\Mu-Silicium`，commit `30cadfb43a8c2a234117a5503ca5b5c0058116c1`（2026-11-25） |
| Mu 基线（BdsDxe/UefiBootManagerLib） | `Mu-Silicium\Mu_Basecore`（Project Mu 的 EDK2 分支，`bb557081` 一族） |
| 我们构建的 FD 审计 | `E:\rom\work\woa\fd-dxe-audit\`（`modules.txt` 97 个模块、`str_msbootpolicy.txt` 等） |
| topaz-woa 快照 | `E:\rom\work\woa\win-drivers\_src\topaz-woa`（非 git 快照，2026-11-25 抓取） |
| ABL 逆向（本机） | `abl-hdr-version\REPORT.md`、`abl-cmd-surface\REPORT.md`、`abl-jump-analysis\REPORT.md` |
| 本机运行期现象 | `windows-v8-usb-debug\REPORT-USB.md`、`boot-cause-20261201\00-SUMMARY.md` |

> 证据分级沿用本组习惯：**【已证-源码】**＝源码/反汇编直读；**【已证-本机】**＝本机产物/真机日志；**【推断】**；**【未证】**。

---

## 2. 完整调用链（ABL → UEFI → BDS → bootmgfw）

```
┌─ EL3/TZ ─────────────────────────────────────────────────────────────┐
│ XBL(SEC/PEI) → 加载 ABL 的 UEFI 环境 → QcomBds(BDS)                  │
│   DefaultBDSBootApp="LinuxLoader" → LaunchAppFromGuidedFv(...)        │
│   ⇒ ABL 是「被 XBL 的 BDS 加载的一个 UEFI 应用」（bds-chainload §0）  │
└──────────────────────────────────────────────────────────────────────┘
        │  fastboot flash/continue、正常启动
        ▼
┌─ ABL / LinuxLoader（`abl.img` 里 9e21fd93 段的 PE32+，970,752 B）────┐
│ BootLinux: LoadPartitionImage("boot"→当前槽) → GetBootImageInfo(0x8bb0)│
│   header_version 分派：0/1/2 → 0x8be8 ｜ 3 → 0x8cb4 ｜ 4 → 0x8ffc     │
│        └ v3/v4 额外 LoadPartitionImage("vendor_boot")（硬依赖）      │
│   QueryBootParams(0x9660)：算 KernelLoadAddr / RamdiskLoadAddr       │
│   LoadKernel(0x9c70)：解压（gzip）或直拷                              │
│   0x862c  blr x8        ← 唯一把控制权交给镜像的指令                  │
│        x8 = BootInfo+0x40 = KernelLoadAddr                          │
└──────────────────────────────────────────────────────────────────────┘
        │ 跳进 boot.img 的 “kernel” = BootShim（几十条指令，PIC）
        ▼
┌─ BootShim（BootShim/BootShim.S）──────────────────────────────────────┐
│ x1 = &_Payload（FD 紧随 shim 之后）；ldr x5,=FD_BASE                  │
│   x1 != FD_BASE ⇒ 循环把 FD_SIZE 字节搬到 FD_BASE                     │
│   br x5  → 跳 FD_BASE（本机 0x5F400000；见 §6.5 的 base 疑点）        │
└──────────────────────────────────────────────────────────────────────┘
        │
        ▼
┌─ Mu-Silicium FD（DXE 派发）───────────────────────────────────────────┐
│ … UFSDxe(49) / Fat(38) / SimpleFbDxe(51) / BdsDxe(75) /              │
│   BootManagerMenuApp(91) / MsBootPolicy(92) …（编号=modules.txt 行首）│
└──────────────────────────────────────────────────────────────────────┘
        │ DXE 派发完 → gBdsArchProtocol->BdsEntry()
        ▼
┌─ BdsDxe::BdsEntry（`BdsEntry.c`）─────────────────────────────────────┐
│ :720   PlatformBootManagerBdsEntry()                                  │
│           └ BootManager.c:229 → SetupSecureBoot / UpdateAcpiTables    │
│             / DeviceBootManagerBdsEntry()（QcomPkg: 保 RFS + 注册 EBS）│
│ :927   PlatformBootManagerBeforeConsole()                             │
│           └ BootManager.c:39-58                                        │
│               · EfiBootManagerDispatchDeferredImages()                │
│               · MsBootOptionsLibRegisterDefaultBootOptions()  ★见 §3  │
│               · 设 ConIn/ConOut/ErrOut 变量（Keypad/Display）         │
│           ★ 这里【不】调 ConnectAll                                    │
│ :955   EfiBootManagerConnectAllDefaultConsoles()   ← 只连“控制台”变量 │
│ :972   PlatformBootManagerAfterConsole()   ← 画 logo、注册 Vol+ 回调   │
│ :1095  PlatformBootManagerPriorityBoot()   ← 按了 Vol+ 才进 Mu 图形菜单│
│ :1143  BootBootOptions(BootOrder…)                                    │
│           └ :417 EfiBootManagerBoot(&BootOptions[i])                  │
└──────────────────────────────────────────────────────────────────────┘
        │ 取 BootOrder 第 0 项（默认 = "Internal Storage"）
        ▼
┌─ EfiBootManagerBoot（BmBoot.c:1943）──────────────────────────────────┐
│ :2057  EfiBootManagerConnectDevicePath(BootOption->FilePath)  ← 只连该链│
│ :2058  BmGetNextLoadOptionBuffer()                                    │
│          └ BmGetNextLoadOptionDevicePath()（BmBoot.c:1731）            │
│               · SFS 且 Node 已到末尾 → BmExpandMediaDevicePath() :1752  │
│                    └ FileDevicePath(handle, "\EFI\BOOT\BOOTAA64.EFI")  │
│               · FilePath 短形式 → BmExpandFileDevicePath() :1775        │
│                    └ ★ EfiBootManagerConnectAll() :703                 │
│               · 完整 device path（有 SFS 前缀）→ DuplicateDevicePath  │
│                    ★ 不调 ConnectAll                                  │
│ :2080  gBS->LoadImage(...)                                            │
│ :2191  gBS->SetWatchdogTimer(5*60, …)      ← 5 分钟看门狗（≈300 s 复位）│
│ :2204  gBS->StartImage(...)                                           │
└──────────────────────────────────────────────────────────────────────┘
        │ BootOrder[0] = "Internal Storage"（= MsBootPolicy.efi，参数 "SSD"）
        ▼
┌─ MsBootPolicy.efi（UEFI_APPLICATION，来自 FV，GUID 50670071-…）───────┐
│ MsBootPolicy.c:600-609  读 LoadOptions → Parameters="SSD"/"USB"/"MS"  │
│ :614-634  'S' ⇒ mSddBootSequence = { MsBootHDD }（:28-31）           │
│ :636   ★★ EfiBootManagerConnectAll();   ← 全链唯一「非定向全连接」   │
│ :638   CleanLoadOptions(LoadOptionTypeBoot)                           │
│ :673   SelectAndBootDevice(&gEfiSimpleFileSystemProtocolGuid,         │
│                            FilterNoUSB)                               │
│          └ LocateHandleBuffer(SFS) → 滤掉 USB → SortHandles(按 device │
│            path 排序) → 逐卷：EfiBootManagerInitializeLoadOption(     │
│            只带该卷 SFS device path) → EfiBootManagerBoot() …        │
└──────────────────────────────────────────────────────────────────────┘
        │ 于是回到 EfiBootManagerBoot，但 FilePath 是“纯 SFS 卷”（无文件节点）
        ▼
┌─ BmExpandMediaDevicePath（BmBoot.c:1112）─────────────────────────────┐
│ :1139  FileDevicePath(Handle, EFI_REMOVABLE_MEDIA_FILE_NAME)          │
│        = "\EFI\BOOT\BOOTAA64.EFI"（UefiSpec.h:2270）                  │
└──────────────────────────────────────────────────────────────────────┘
        │
        ▼
   LoadImage + StartImage  \EFI\BOOT\BOOTAA64.EFI   ← 放的就是 bootmgfw 的副本
   → bootmgfw 读 \EFI\Microsoft\Boot\BCD → 加载 boot.wim / winload.efi …
```

**两句话记住这条链**：

- **`\EFI\BOOT\BOOTAA64.EFI` 是 Mu 的「硬约定入口」**，不是 Windows Boot Manager 的常规位置（`\EFI\Microsoft\Boot\bootmgfw.efi`）。所以 WOA 部署必须把 bootmgfw 复制一份到前者，或者用 `Boot####` 直指后者。
- **`ConnectAll` 只出现在两个「非直启」场合**：① `MsBootPolicy.efi`（全连接）；② 短形式 device path 展开（`BmExpandFileDevicePath` / `BmExpandUriDevicePath` / `BmExpandPartitionDevicePath`）。**完整 device path 直启时一次都不调。**

---

## 3. Q1 详解：`ConnectAll` 的四个落点与可达性

### 3.1 先把四个落点列全（全源码扫，不含 MdePkg 无关项）

| # | 位置 | 触发条件 | 正常启动可达？ |
|---|---|---|---|
| A | `BmConnect.c:67` 定义体 `EfiBootManagerConnectAll()` | — | — |
| B | `Common/Mu/PcBdsPkg/MsBootPolicy/MsBootPolicy.c:636` | 执行 `MsBootPolicy.efi` 这个 boot option | **可达（且是默认路径）** |
| C | `BmBoot.c:703` `BmExpandFileDevicePath()` | boot option 的 device path 是**短形式 FILEPATH 节点**（只有 `\xxx.efi`、没有父设备） | 可达（但只在短形式时） |
| D | `BmBoot.c:780` `BmExpandUriDevicePath()` | 短形式 URI 节点（PXE/HTTP boot） | 仅在 PXE 序列 |
| E | `BmBoot.c:1085` `BmExpandPartitionDevicePath()` | 短形式 `HD()` 节点（只有分区、没有父设备） | 可达（但只在短形式时） |
| F | `BdsEntry.c:509` | `ReconnectAll && LoadOptionType == Driver`（`Driver####` 带 `LOAD_OPTION_FORCE_RECONNECT`） | **不可达**（正常启动） |
| G | `BootManagerMenuApp/BootManagerMenu.c:1033` | 进入 Mu 图形菜单（`PcdBootManagerMenuFile`，Vol+ 触发） | 按键才可达 |

### 3.2 BdsDxe 到底调不调 —— 结论与反证

```c
// BdsEntry.c:507-510  ← 全文件唯一的 EfiBootManagerConnectAll
if (ReconnectAll && (LoadOptionType == LoadOptionTypeDriver)) {
  EfiBootManagerDisconnectAll ();
  EfiBootManagerConnectAll ();
}
```

`ReconnectAll` 由 `Driver####` 的 `LOAD_OPTION_FORCE_RECONNECT` 置位；**boot 选项的循环用的是 `EfiBootManagerBoot()`，不经过这里**。
而 `PlatformBootManagerBeforeConsole()`（`BootManager.c:39-58`）只做「派发延迟镜像 + 注册 boot option + 设 console 变量」，`DeviceBootManagerBdsEntry()`（`QcomPkg/.../PlatformBootManager.c:133`）只做「保 RFS 共享区 + 注册 EBS 回调」，两者都没有 `ConnectAll`。

> ⚠️ 一个容易混淆的点：`:955 EfiBootManagerConnectAllDefaultConsoles()` **名字里有 ConnectAll，但它是另一支函数**（`BmConsole.c:718`），只把 `ConIn/ConOut/ErrOut` 三个变量里的 device path 连上（= 我们的 Keypad + Display）。它**不碰 UFS、不碰 FAT、不碰 USB 存储**，与历史挂死无关。

### 3.3 `ConnectAll` 为什么危险（它到底做了什么）

```c
// BmConnect.c:18-56
VOID BmConnectAllDriversToAllControllers (VOID) {
  do {
    gBS->LocateHandleBuffer (AllHandles, NULL, NULL, &HandleCount, &HandleBuffer);
    for (Index = 0; Index < HandleCount; Index++) {
      gBS->ConnectController (HandleBuffer[Index], NULL, NULL, TRUE);  // ← 递归！
    }
    FreePool (HandleBuffer);
    Status = gDS->Dispatch ();
  } while (!EFI_ERROR (Status));
}
```

三个结构性风险：

1. **对全部 handle 做 `ConnectController(..., Recursive = TRUE)`**：每一个 UFS LUN / 每一个分区都会被 `PartitionDxe` + `Fat` 绑定 —— 包括**固件专用 LUN4**（`logfs` / `logdump` / `uefivarstore`）和一切畸形 FAT。任一驱动在里面死等 → **整机永久冻结**（本机历史现象，skill Pitfall 5）。
2. **`do…while(!EFI_ERROR(Dispatch))`**：只要 `gDS->Dispatch()` 还在返回 `EFI_SUCCESS` 就再来一轮全连接；出错（`EFI_NOT_FOUND`＝没新驱动）才退出。
3. **连带代价**：USB 主机全枚举（端口重试）、`MsBootPolicy` 的 USB 第二春 `PauseToLetUsbDrivesEnumerateThroughHubs()` 额外 6 s（`MsBootPolicy.c:10, 682-692`）——都发生在 `ConnectAll` 之后。

**⇒ 这就是「把 ConnectAll 从链上摘掉」的真正收益：不是修一个 bug，而是删掉一整类不确定性。**

### 3.4 那么「保留 `MsBootPolicy` 但去掉 `ConnectAll`」可行吗？—— 可行，且有现成办法

`MsBootPolicy` 后续只需要 **SFS 句柄存在**（`SelectAndBootDevice(&gEfiSimpleFileSystemProtocolGuid, …)`）。所以把 `:636` 的**全连接**换成**只连内部分区那一条链**即可：

```c
// 伪代码：把 EfiBootManagerConnectAll() 换掉
for (each BlockIo handle) {
  if (PartitionInfo->PartitionTypeGUID == ESP_GUID /* C12A7328-F81F-11D2-BA4B-00A0C93EC93B */ ||
      BlockIo->Media->LastBlock 属于 LUN0 用户区) {
        gBS->ConnectController (handle, NULL, NULL, TRUE);   // 只连它这一条
  }
}
// 或者更直接：EfiBootManagerConnectDevicePath (EspFileDevicePath, NULL);
```

注意顺序坑（本机既有结论，`autoboot-research-20261130/REPORT.md:332-333`）：**在 `DeviceBootManagerBeforeConsole` 阶段 `HideUfsLun4()` 尚未执行，此时绝不能 `ConnectAll`**；只连 LUN0 是安全的。

---

## 4. Q2 详解：topaz-woa 到底怎么做的

### 4.1 菜单 = DXE 驱动里的 `ReadyToBoot` 回调（不是应用，不是 BootManager 定制）

```c
// uefi/TopazOtgDxe/TopazOtgDxe.c
TopazOtgEntry(...) {                                   // :613  DXE_DRIVER 入口
  EfiCreateEventReadyToBootEx (TPL_CALLBACK, OnReadyToBoot, NULL, &ev);   // :627
  ... 打开 bq2589x 的 OTG boost（USB 5 V）...
}

STATIC VOID EFIAPI OnReadyToBoot (IN EFI_EVENT Event, IN VOID *Context) {  // :506
  gBS->CloseEvent (Event);
  gBS->RestoreTPL (TPL_APPLICATION);        // :518 关键：回调在 TPL_CALLBACK，按键收不到
  ...
  for (;;) {
    choice = WinReMenu (firstMenu ? 5 : 0);                 // :543 触摸版 WinRE 外观页
    if (choice >= WINRE_BACK) { textMenu = TRUE;  continue; }
    choice = BootMenu (3);                                  // :551 老文本菜单
    ...
    if (choice == MENU_FASTBOOT)  RebootWithReason (ABL_REASON_FASTBOOT);
    else if (choice == MENU_WINDOWS_NOGPU) DisableGpu0 ();   // 就地改 DSDT
    else if (choice == MENU_POWEROFF)      ... ResetSystem(EfiResetShutdown);
    break;                                                  // :602 ← 「Windows」= 什么都不做
  }
  LOG ("boot: Windows…");
  gBS->RaiseTPL (TPL_CALLBACK);                              // :610 交还给事件派发器
}
```

**「选 Windows」的实现就是 `break` 出去**：回调返回 → `EfiBootManagerBoot` 继续 → `LoadImage/StartImage` 那个 boot option（默认 = `MsBootPolicy` → ESP `\EFI\BOOT\BOOTAA64.EFI`）。菜单本身**完全没有接管启动**。

`WinReMenu()`（`WinRe.c:249-315`）是纯绘图 + 触摸（FT5452 轮询 `0x38`）+ 按键（`SCAN_UP`/`SCAN_DOWN`）的状态机，返回值只是一个整数（`WINRE_WINDOWS`=0 / `WINRE_WINDOWS_NOGPU`=1 / `WINRE_FASTBOOT`=2 / `WINRE_POWEROFF`=3 / `WINRE_BACK`），**没有任何 EFI 启动服务调用**。

### 4.2 有没有 `SaveBootOption` / 直接 `LoadImage` 可抄？——**没有**

对整棵 `uefi/` 树 grep `LoadImage|StartImage|SaveBootOption|EfiBootManager|bootmgfw|BOOTAA64|BootOrder`：**0 命中**。
⇒ **topaz 的 Windows 交接 100% 依赖 Mu 的 BDS + `MsBootPolicy`**，它自己一行启动代码都没写。
这也解释了为什么 topaz 没被 `ConnectAll` 坑死：它**接受** `ConnectAll`，然后把 `ConnectAll` 会踩到的两颗雷单独修掉了（见 4.4）。

对我们要「直启 bootmgfw」这件事，**topaz 没有现成代码可抄，但有两条现成经验可抄**：AB 槽切换（`AbSlot.c`）与 FAT 卷判坏（4.4）。

### 4.3 三个补丁的完整内容（`build_topaz_uefi.sh:15-17`）

| 补丁 | 改了哪 | 内容 / 为什么必须 |
|---|---|---|
| `mu-memorymap-topaz.patch` | `tapasPkg/Library/MemoryMapLib/MemoryMapLib.c` | 在 `gMemoryDescriptor[]` 里补 4 个 topaz 固件实占区：`AOP/SecApps 0x45D00000+0x300000`、`CDSP Secure 0x46200000+0x1E00000`、`Removed/TZ Apps 0x60000000+0x3900000`，并把 `PIL Reserved` 从 `0x0A400000` 扩到 `0x0B800000`。**不补 = UEFI 会把这些仍被 TZ/ADSP 使用的内存当空闲 RAM 分配出去 → 随机死。这是「移植到同 SoC 另一台机」的第一号必做项。** |
| `mu-fat-fixes.patch` | `Mu_Basecore/FatPkg/EnhancedFatDxe/Init.c` `FatOpenDevice()` | ① `VolumeSize > (LastBlock+1)*BlockSize` → `EFI_VOLUME_CORRUPTED`（注释原文：*Xiaomi bluetooth_a/b: 64 MiB FAT inside a 1 MiB partition **hangs the UFS driver***）；② `FatType == Fat12` → `EFI_UNSUPPORTED`（注释原文：*FAT12 with 4 KiB sectors (Xiaomi logfs) **hangs this driver***）。**这两条正是 `ConnectAll` 挂死的直接解药——不是躲开扫描，而是让 FAT 驱动拒绝那颗雷。** |
| `mu-topazotg.diff` | `tapasPkg/Include/DXE.inc` + `tapas.dsc` | 把 `TopazOtgDxe` 加进 DXE 派发表与 DSC（充电器 OTG boost，给 USB host 供 5 V）。与启动链无关，但它是菜单的宿主。 |

另外 `build_topaz_uefi.sh` 还做了三件不叫 patch 的事：把 `TopazBootGraphicsLib` 换成全屏文本模式库（`:35-36`）、用 `mkwinre.py` 重新生成 WinRE 位图 FREEFORM 段（`:29-32`）、把 DSDT 换成 plain XHCI（`:40`）。

### 4.4 ★ 对 TB331FC 的直接含义（本报告最有移植价值的一条）

我们这边的等价问题是 **UFS LUN4（`logfs` 8 MiB / `logdump` 64 MiB / `uefivarstore`）在 `ConnectAll` 里被 FAT 探测导致挂死**，现有解法是 `HideUfsLun4()`（**整条 LUN 藏掉**）。
topaz 的解法是 **FAT 层判坏**（`mu-fat-fixes.patch`），粒度更细、副作用更小：

| 方案 | 动作 | 代价 | 适配性 |
|---|---|---|---|
| 现状 `HideUfsLun4()` | `ConnectAll` 前卸掉 LUN4 的 `BlockIo` | LUN4 上 65 个分区在 UEFI 里永远不可见（`internal-esp/REPORT.md:97` 已确认） | 能用，已验证 |
| topaz `mu-fat-fixes` | FAT 拒绝「卷比分区大」「FAT12+4K」 | LUN4 可见（但都是垃圾），其它分区照常 | **建议叠加**：不依赖「藏 LUN」这个重手段，也顺手保护用户区的畸形卷 |
| 直启 bootmgfw（本报告 §5 Tier 2） | 根本不调 `ConnectAll` | 只连 ESP 一条链 | **最彻底**，但要写 ~150 行 |

注意：TB331FC 的 `bluetooth_a`（`sde5`，64 MB **FAT16**，`bds-chainload/REPORT.md:17,195`）是真 64 MB 分区，不会触发 topaz 那条「卷>分区」；但 **`logfs` 8 MiB 在 LUN4 上，形状与 topaz 的 `logfs` 完全同类** —— 这条判坏逻辑极可能直接命中我们的挂死点。**【推断-强】**

---

## 5. Q3 详解：boot header v4

### 5.1 三个 header 家族的差别（只列与本链相关的）

| 版本 | `header_size` | 内核位置 | ramdisk 在哪 | ABL 额外依赖 |
|---|---|---|---|---|
| v0 | `0x660` | `page_size` 之后 | boot.img 内 | 无 |
| **v1** | **`0x670`（字段在 `+0x66C`）** | `page_size` 之后 | boot.img 内；新增 `recovery_dtbo_size/offset` | **无**（联想 ABL 只需 `hdr+0x66C == 0x670`） |
| v2 | `0x67C` | 同上 | 同上 + `dtb_size/dtb_addr` | 无 |
| v3 | `0x62C` | **`vendor_boot` 的 `page_size`** 之后 | **boot 里没有**：vendor ramdisk → `vendor_boot`；generic ramdisk → `init_boot` | 同 v4（除签名） |
| **v4** | **`0x630`**（= v3 + `0x62C` 处一个 `u32 signature_size`） | 同上 | 同上 | **`vendor_boot` 分区必须存在且 `"VNDRBOOT"`**；DTB 来自 `vendor_boot+0x834/0x840` |

### 5.2 `mu_v4pack.sh` 逐步在干什么（topaz 用）

```bash
# 1) 解开 Mu 的默认产物（tapas.toml: header_version=1, gzip, append_dtb=true）
python3 unpack_bootimg.py --boot_img "$IN" --out $T
# 2) 把 gzip 的内核解开（Mu 的 “kernel” 其实就是 BootShim+FD，可能被 gzip）
gzip -dc $T/kernel > $T/Image
# 3) 4 KiB 对齐 + 修 ARM64 Image header 三个字段
assert d[56:60] == b"ARMd"                    # 0x38 = ARM64 Image magic
struct.pack_into("<Q", d, 8,  0)              # 0x08 text_offset = 0   ← BootShim 里是 FD_BASE，必须归零
struct.pack_into("<Q", d, 16, len(d))         # 0x10 image_size  = 非 0 ← 让 ABL 走 text_offset 分支
struct.pack_into("<Q", d, 24, 0xA)            # 0x18 flags       = 0xA
# 4) 用 v4 重新打包，且【不给 ramdisk】
python3 mkbootimg.py --header_version 4 --kernel $T/Image \
        --os_version 13.0.0 --os_patch_level 2025-01 -o "$OUT"
```

逐条对应 ABL 的行为：

- **`text_offset` 必须 0**：`abl-hdr-version/REPORT.md §2.1` 反汇编证据——`QueryBootParams` 里 `ldr [hdr,#0x10]`（`image_size`）**为 0 就 `+= 0x80000`，非 0 才用 `text_offset`**（`ldr [hdr,#8]`）算 `KernelLoadAddr`。BootShim 自带的 header 里 `text_offset = FD_BASE`（`BootShim.S:_StackBase .quad FD_BASE`），若不归零，ABL 会把「内核」加载到 `KernelBaseAddr + FD_BASE` ≈ 1.5 GB 处 → 必挂。**这是 `mu_v4pack.sh` 存在的第一个理由。**
- **`image_size` 非 0**：同上，决定走 `text_offset` 分支（而不是盲加 `0x80000`）。
- **不给 ramdisk → `ramdisk_size = 0`**：v4 语义下 boot 里本来就不该有 ramdisk；`Resources/ramdisk` 是个 **5 字节**占位文件（本机实测）。带着它会被 ABL 当成真 ramdisk 去算装载地址（本机历史坑，skill Pitfall 1）。
- **`--header_version 4` 本身**：**纯粹是小米 ABL 的口味**（`topaz-woa/README.md:39` 原文 *"Xiaomi ABL ignores v1"*、`mu_v4pack.sh:3` 注释 *"ABL here silently ignores v1 images; v4 works"*）。

### 5.3 我们 TB331FC 现在打的是哪个版本？——**v4**

| 证据 | 内容 |
|---|---|
| `Mu-Silicium/Resources/Configs/tb331fc.toml` | `[boot_image] header_version = 4`；`[boot_image_kernel] kernel_compression = "gzip"`、`append_dtb = false`；`[boot_shim] requires_kernel_header = true` |
| 本机既有流程（skill / `scripts/tb331fc_uefi_tool.py pack-v4`） | 再加工成 **不压缩** + `text_offset=0x0` + `flags=0xa` + `ramdisk_size=0`，`verify-v4` 断言 `header_version==4` |
| `abl-hdr-version/REPORT.md:198` | `Mu-tb331fc-v5-v4.img`：version=4、`header_size 0x630 ✓`、内核在 `0x1000` |

⚠️ 注意：上游 `tb331fc.toml` 是 **v4 + gzip**，和 skill 里「**不压缩** + text_offset=0 + flags=0xA + ramdisk=0」并不等价。本机后者的来历是 skill Pitfall 1（gzip + 5 字节 ramdisk + text_offset=0x5FC00000 → 卡 Lenovo logo 零输出）。改这两处（压缩、ramdisk）是**本机验证过的关键差异**，不要因为「toml 写着 v4」就以为原样能起。

### 5.4 Lenovo ABL 也要求 v4 吗？——**不要求，而且 v4 反而多一条依赖**

| 判据 | 证据 |
|---|---|
| v0/v1/v2 是**完整可达**的独立路径 | `abl-hdr-version/REPORT.md §1.2`：`0x8bd4 ldr w8,[x0,#0x458]; 0x8bdc subs w8,w8,#2; 0x8be0 b.hi 0x8cb4`（`b.hi` 无符号 → 0/1/2 全落 `0x8be8`）；§1.3 同一分派在 `LoadBootImageHeader(0xcc60)` 重复一遍，也只读 `magic/+0x08/+0x10/+0x18/+0x24/+0x28` |
| v1 只多一条校验，且我们已满足 | §3.1：`0xe4f8 subs w8,w8,#0x670`（`hdr+0x66C == 0x670`），且被 `BootInfo+2` 再门一次；本机 v1 镜像实测都是 `0x670` |
| `QueryBootParams` 与版本无关 | §2.1：它**不读** `header_version`、不读 `vendor_boot`、不读 bootconfig/DTB 内容 |
| **v4 多一条硬依赖** | §5.1 第 3 条：`0x9010-0x9034` 先 `LoadPartitionImage("vendor_boot")`，失败就把错误码存 `+0x58` 一路返回；第 4 条头必须 `"VNDRBOOT"`；第 5 条 `page_size`（来自 `vendor_boot+0x0c`）必须 ≤ `0x1000` |
| 「v1 被 ABL 拒了」已正式证伪 | §0：*"「v1 头被 ABL 拒了」这条假设可以正式结案（证伪）。卡 logo 的原因在 header 之外。"* |

**⇒ 结论**：
1. 「必须 v4」是**小米 topaz 的约束**，被 topaz-woa 的文档/脚本带进了讨论。**联想 ABL 没有这个要求。**
2. 但**继续用 v4 也是合理的**：与**原厂 `boot_a.img` 同构**（原厂就是 v4/kernel-only），ABL 走它天天走的那条路；`page_size`/DTB 全由**原厂 `vendor_boot`** 提供，我们一个字段都不用填。**前提：`vendor_boot` 分区必须保留原厂内容，不能清、不能换头。**（`abl-hdr-version/REPORT.md:327-333`）
3. 若哪天想彻底摆脱 `vendor_boot` 依赖，**v1 是可行的**（且省 1.2 MB 尾接 DTB），但要自己保证 `hdr+0x66C == 0x670` 与 `page_size` 合法。**属于「可选的优化」，不是待修的 bug。**

---

## 6. Q4 详解：`fastboot boot` 从内存起 UEFI

### 6.1 结论：**TB331FC 没有这条命令**

| 判据 | 内容 |
|---|---|
| 直接证据 1 | 全二进制只有一张命令表（`0xb1e70–0xb1ff0`，24 条静态 + 3 条条件），**表里没有 `boot`**（`abl-cmd-surface/REPORT.md §2.1/§2.3`） |
| 直接证据 2 | 全二进制扫「{字符串指针, 代码指针}」16 字节成对结构，**只有这一张表**（其余 18 处同构区是 FDT 错误名/AVB 状态名/分区名等纯字符串表） |
| 直接证据 3 | 无匹配 → `0x7a69c → 0x7a6e4`（`x0 = "unknown command"`）→ `0x783ec` 打印；**真机返回正是 `unknown command`** |
| 排除「条件屏蔽」 | `is-userspace` 只是 `getvar` 的一个变量；`unlocked` 不参与注册；唯一注册条件 `0x8900`（super 存在）只管 3 条 `reboot-*`/`snapshot-update` |
| RAM 启动能力 | **无**：27 条命令里无一条以 `boot` 开头；无 `kexec/exec/jump/ramboot/DownloadAndBoot` 串；唯一交出控制权的是 `0x862c blr x8`（`BootLinux` 内，`x8 = KernelLoadAddr`），而它来自**分区镜像** |

### 6.2 那「不写分区试跑」怎么办？——两条替代

| 方案 | 做法 | 说明 |
|---|---|---|
| **刷 + `continue`（最省一个复位周期）** | `fastboot flash boot_b <img>` → **`fastboot continue`** | `continue` 走 `0x7f0fc → 0x1afd4(LoadKernel，读当前槽 boot) → 0x6a30(BootLinux)`，**不重启、不重新枚举 USB**；仍是真的跳进镜像，失败同样掉 900E/挂死。**这是本机唯一合法的「快速迭代」入口。** |
| 换槽常驻 | `fastboot flash boot_b …` + `fastboot --set-active=b` + `fastboot reboot` | skill 的标准流程；Slot A 保持原厂 Android 作为回滚 |

### 6.3 vbmeta / AVB 要不要处理？——**不用**

`abl-cmd-surface/REPORT.md §3.3`：`0x1baa0` 处 `AvbSlotVerify(0x30a40)` 失败后走 **`Device is unlocked, Skipping boot verification`**（串 `@0xaaa52`）→ 继续启动；同族串 `State: Unlocked, AvbSlotVerify returned %a, continue boot`（`@0xa63e0`）。
与设备侧 `ro.boot.verifiedbootstate=orange` / `veritymode=eio` 一致。
**⇒ 往 `boot` 分区放任意镜像，ABL 都会照跳；失败点只会在镜像自身（入口/格式/内存布局），不会是签名。** 对「探针为什么不亮屏」的归因很关键：先排除 AVB。

### 6.4 镜像放哪 / 尺寸限制

| 项 | 值 / 说明 |
|---|---|
| 目标分区 | **`boot_b`**（Slot B）。**永不碰 `boot_a` / `init_boot_a` / `vendor_boot_a`** |
| 尺寸 | `boot_b` ≈ 96 MB（`win-boot-plan/REPORT.md:298`）；我们的镜像 1.2–2.3 MB，绰绰有余 |
| 单次下载上限 | `fastboot getvar max-download-size`（ABL 运行期缓冲）；`parallel-download-flash = yes` |
| v4 的额外前提 | **`vendor_boot_b` 必须是原厂有效 v4（`"VNDRBOOT"` + `page_size ≤ 0x1000`）** —— 见 §5.4 |
| Slot 一致性 | `boot` 与 `vendor_boot` **不要求同源**（代码里没有互相比对，`abl-hdr-version/REPORT.md §5.2`），但**要求存在** |

### 6.5 与 topaz 的对照（为什么文档会误导）

| | topaz（小米 SM6225） | TB331FC（联想 SM6225） |
|---|---|---|
| `fastboot boot` | **有**，是日常测试路径（`build_topaz_uefi.sh:5`、`docs/WINDOWS_USB_AND_INSTALL.md:14`、`AGENT_BRIEF_drivers.md:101/159`） | **没有**（命令未注册，真机 `unknown command`） |
| 后果 | 可以不碰任何分区地试 UEFI / 试 TWRP | 每次实验都要写分区（`boot_b`）+ 复位；`continue` 是唯一加速 |
| ABL 对 header | v1 被静默忽略 → 必须 v4 | v0/v1/v2 完整可用；v4 亦可（依赖 `vendor_boot`） |

> **写报告/做计划时最容易犯的错**：把 topaz 文档里的 `fastboot boot` 当成本机能力。本机既有报告已多次纠正（`orangefox-research`、`lab/README.md:242`、`touch-admission/REPORT.md:452`），不要再回潮。

---

## 7. 「我们卡住的那一步」——分两种情形，别混

```
ABL ──► BootShim ──► SEC/PEI/DXE ──► BDS ──► LoadImage/StartImage ──► bootmgfw ──► BCD ──► boot.wim ──► winload ──► 内核
      L0            L1             L2     L3(=bootmgfw 入口)         L4          L5            L6
```

| 层 | 定义 | 本机状态 | 证据 |
|---|---|---|---|
| L0 | ABL 认可 header、跳 BootShim | ✅ 通 | `abl-hdr-version` 全篇；v4 镜像已实跑 |
| L1 | SEC/PEI/DXE、显示、UFS | ✅ 通 | 能出 Silicium logo + 菜单 |
| **L2** | **BDS：注册 boot option / `ConnectAll` / 枚举 SFS / 选卷** | ✅ 通（且**不是**当前卡点） | `REPORT-USB.md:291`（26.88 s 到 NoBootOS ⇒ 各项都返回）；`00-SUMMARY.md:3`（BDS 自动启动 `BOOTAA64.EFI`） |
| **L3** | **固件 `LoadImage`+`StartImage` → `bootmgfw` 跑起来** | ✅ 通 | `00-SUMMARY.md:3`（bootmgfw 10.0.22621.1 已执行，读到 BCD） |
| L4 | bootmgr 解析 BCD、打开 WIM | ✅ 通（一次 `0xC0000487` 是重捕获 WIM 丢了 `dwBootIndex`，已解释） | `08-wim.md`、`00-SUMMARY.md:16` |
| **L5/L6** | **WIM → ramdisk 材料化 / winload / 内核早期** | ❌ **当前卡在这** | `00-SUMMARY.md §二`（A：ramdisk 分配；B：EL 级别/PSCI） |

**⇒「卡在 ConnectAll」属于 L2，而 L2 已经被本机证据判定为通过。** 现在真正该投入的是 `boot-cause-20261201` 列的 A（WIM→ramdisk 内存）与 B（内核早期 EL/PSCI），以及**能把现象区分开的探针**（`m0-exec\M2_probe.img`）。

**那为什么还要做「直启 bootmgfw」？** 因为它把 **L2 整层从「依赖 `ConnectAll` + 依赖 `\EFI\BOOT\BOOTAA64.EFI` 这个约定」降级为「一条 boot option」**，收益是**排障确定性**：
- 归因不再需要问「是 ConnectAll 挂了，还是 FAT 挂了，还是 USB 拖了 6 s」；
- 不再依赖「往 ESP 根目录复制 bootmgfw」这个手工约定，直接指真实路径；
- 换 bootmgfw / 换 BCD / 加 chainloader 都变成「改一个文件」，不用重编 FD。

---

## 8. 「直启 bootmgfw」的最小实现

### 8.1 三种改法，成本递增、收益递增

| 档 | 改法 | 改动量 | 消掉什么 | 保留什么风险 |
|---|---|---|---|---|
| **T0** | 什么都不改：继续把 bootmgfw 复制成 ESP 的 `\EFI\BOOT\BOOTAA64.EFI`，靠 `MsBootPolicy("SSD")` | 0 行 | — | `ConnectAll` 全跑；依赖 `HideUfsLun4` + （建议）`mu-fat-fixes` |
| **T1** | **`MsBootPolicy.c:636` 一行**：`EfiBootManagerConnectAll()` → 只连内部（ESP）那一条链 | ~20–40 行（枚举 + `ConnectController`） | **整类 `ConnectAll` 挂死**、USB 全枚举、6 s 第二春 | 仍走 `\EFI\BOOT\BOOTAA64.EFI` 约定；仍先执行 `MsBootPolicy` |
| **T2** | **新增一条 `Boot####`**：device path = ESP + `\EFI\Microsoft\Boot\bootmgfw.efi`，插到 **BootOrder 第 0 位** | ~120–160 行（一个 DXE 驱动） | T1 的全部 + **`MsBootPolicy` 根本不被执行**（`ConnectAll` 物理上不可达）+ 摆脱 `BOOTAA64` 约定 | 需保证 BDS 之前 UFS 已连到「分区」层（见 8.3 的顺序坑） |

> **不要选「自己 `LoadImage` + `StartImage` 绕过 BDS」**（即任务书设想的那个小应用）。理由：`EfiBootManagerBoot()` 在 `StartImage` 之前还替我们做四件事——
> ① `:2018 EfiSignalEventReadyToBoot()`（Windows/bootmgfw 依赖的 `ReadyToBoot` 组）；
> ② `BmRepairAllControllers(0)`；③ `BmSetMemoryTypeInformationVariable()`（**内存类型信息**，影响 Windows 页分配）；④ `:2191 SetWatchdogTimer(5*60)` 与 `ImageInfo->ParentHandle = NULL`。
> 自己 `StartImage` 会静默丢掉 ①③④，表现为「bootmgfw 进去了但行为怪」。**用 `EfiBootManagerBoot()` 复用它，才是真正的最小实现。**

### 8.2 T2 的 API 顺序（伪代码，可直接落成一个 DXE 驱动）

```c
// BootMgfwDxe.c —— DXE_DRIVER；INF 里挂 UefiBootManagerLib / DevicePathLib / UefiBootServicesTableLib
// 派发顺序：排在 BdsDxe 之前（DXE.inc 里加一行 INF 即可，DXE 派发是按 APRIORI 后的依赖序）

STATIC CONST EFI_GUID mEspTypeGuid =
  { 0xC12A7328, 0xF81F, 0x11D2, { 0xBA, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B } };
STATIC CONST CHAR16 mBootMgfw[] = L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi";

EFI_STATUS EFIAPI BootMgfwEntry (EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *SystemTable)
{
  EFI_STATUS                Status;
  EFI_HANDLE               *BlockIoHandles = NULL, *SfsHandles = NULL;
  UINTN                     BlockIoCount = 0,  SfsCount = 0, i, j;
  EFI_BLOCK_IO_PROTOCOL    *BlockIo;
  EFI_PARTITION_INFO_PROTOCOL *PartInfo;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Sfs;
  EFI_DEVICE_PATH_PROTOCOL *FileDp = NULL;
  EFI_HANDLE                Image = NULL;
  EFI_BOOT_MANAGER_LOAD_OPTION Opt;

  // ── 1. 枚举「分区」句柄（只读枚举，不做任何 ConnectAll）──────────────
  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid,
                                    NULL, &BlockIoCount, &BlockIoHandles);
  if (EFI_ERROR (Status)) return EFI_SUCCESS;          // 静默退回 BDS 默认链

  for (i = 0; i < BlockIoCount; i++) {
    // 1a. 只认 GPT 里「类型 = ESP」的那一个分区
    if (EFI_ERROR (gBS->HandleProtocol (BlockIoHandles[i], &gEfiPartitionInfoProtocolGuid,
                                        (VOID **)&PartInfo))) continue;
    if (PartInfo->Type != PARTITION_TYPE_GPT) continue;
    if (!CompareGuid (&PartInfo->Info.Gpt.PartitionTypeGUID, &mEspTypeGuid)) continue;

    // 1b. ★只连这一条链：UFS LUN0 → 分区 → Fat。不碰 LUN4 / 不碰 USB
    gBS->ConnectController (BlockIoHandles[i], NULL, NULL, TRUE);

    // 1c. 取与它配对的 SFS 句柄
    if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid,
                                            NULL, &SfsCount, &SfsHandles))) continue;
    for (j = 0; j < SfsCount; j++) {
      if (EFI_ERROR (gBS->HandleProtocol (SfsHandles[j], &gEfiSimpleFileSystemProtocolGuid,
                                          (VOID **)&Sfs))) continue;
      // 用 device path 前缀匹配判断「这个 SFS 是不是那个 ESP 分区」
      // （FileDevicePath 会拒绝不匹配的句柄，这里可以先建 path 再比对）
      FileDp = FileDevicePath (SfsHandles[j], (CHAR16 *)mBootMgfw);
      if (FileDp == NULL) continue;

      // ── 2. 先验证「这个路径真能 LoadImage」，能才注册 ────────────────
      Status = gBS->LoadImage (FALSE, ImageHandle, FileDp, NULL, 0, &Image);
      if (!EFI_ERROR (Status)) { gBS->UnloadImage (Image); break; }
      FreePool (FileDp); FileDp = NULL;
    }
    if (FileDp != NULL) break;
  }
  if (SfsHandles   != NULL) FreePool (SfsHandles);
  if (BlockIoHandles != NULL) FreePool (BlockIoHandles);
  if (FileDp == NULL) return EFI_SUCCESS;      // 找不到 bootmgfw：不注册，退回 BDS 默认

  // ── 3. 注册成 Boot#### 并插到 BootOrder 第 0 位 ──────────────────────
  Status = EfiBootManagerInitializeLoadOption (
             &Opt, LoadOptionNumberUnassigned, LoadOptionTypeBoot,
             LOAD_OPTION_ACTIVE | LOAD_OPTION_CATEGORY_BOOT,
             L"Windows Boot Manager", FileDp, NULL, 0);
  if (!EFI_ERROR (Status)) {
    EfiBootManagerAddLoadOptionVariable (&Opt, 0);   // ← Position 0 = 最前
    EfiBootManagerFreeLoadOption (&Opt);
  }
  return EFI_SUCCESS;
}
```

**关键点逐条**：

1. **`FileDevicePath(SfsHandle, "\\EFI\\Microsoft\\Boot\\bootmgfw.efi")` 产生的是「完整 device path」**（SFS 节点 + FILEPATH 节点）。这正是让 `BmGetNextLoadOptionDevicePath()` 走 `DuplicateDevicePath()` 分支、**跳过 `BmExpandFileDevicePath()`（`:703` 的 `ConnectAll`）** 的唯一条件。**绝不能只写 `\EFI\Microsoft\Boot\bootmgfw.efi` 这个短形式**——那样会触发 `:703` 的 `ConnectAll`。
2. **`Position = 0`**：`MsBootOptionsLibRegisterDefaultBootOptions()`（`MsBootOptionsLib.c:246-247`）用 `(UINTN)-1` 追加到**末尾**，所以我们插到 0 位后，`Internal Storage`/`USB Storage` 会排在后面，**永远不会被先试**。
3. **`EfiBootManagerAddLoadOptionVariable` 自带去重**（`RegisterFvBootOption` 用 `EfiBootManagerFindLoadOption` 的做法同理），**每次启动都注册是安全的**——**不依赖 NVRAM 持久化**。我们的 `uefivarstore` 在 LUN4（512 KiB）且受 `HideUfsLun4` 影响，**千万不要假设变量能持久**。
4. **注册前先 `LoadImage` 探一次**：ESP 还没格式化 / bootmgfw 不在时**不要**抢走 BootOrder 第 0 位，否则会从「能起 Windows」退化成「`NoBootOS` + 10 s + 关机」。
5. **失败要静默回退**：`return EFI_SUCCESS` 且不注册，让 BDS 继续跑默认链（`MsBootPolicy` → `BOOTAA64`）。

### 8.3 顺序坑（本机已验证过的两条，务必遵守）

1. **BDS 之前没人做过 `ConnectAll`**（`BootManager.c:39-58` 不调），所以**此刻 UFS 的分区句柄 / FAT 的 SFS 卷可能还不存在**。这就是为什么 §8.2 的步骤 1b 必须显式 `ConnectController` 一次。
2. **`HideUfsLun4()` 在 `DeviceBootManagerBeforeConsole()` 里**（`internal-esp/REPORT.md:32`），所以：
   - 若把我们的注册代码放在 `BeforeConsole` **之前**（普通 DXE driver entry）→ LUN4 的 `BlockIo` 还在 → **绝不能 `ConnectAll`**（历史挂死场景，`autoboot-research-20261130/REPORT.md:333`）；
   - 放在 `BeforeConsole` **之后**（`DeviceBootManagerAfterConsole`）也可以，但 BDS 已经注册完选项，我们仍可用 `AddLoadOptionVariable(…, 0)` 改 BootOrder——**BDS 是在 `:1143` 才读 BootOrder**，来得及。

### 8.4 若只想做 T1（一行改法，风险最低）

```c
// PcBdsPkg/MsBootPolicy/MsBootPolicy.c  第 636 行
-  EfiBootManagerConnectAll ();     // Connect All is required for this type of boot
+  // 只连内部分区那一条链；不要全连接（会扫到 UFS LUN4 / 畸形 FAT 卷）
+  ConnectInternalStorageOnly ();   // 见 §3.4 的伪代码
```
配套：**把 `mu-fat-fixes.patch` 移植到我们的 `Mu_Basecore/FatPkg`**（一行条件 + 一行 FAT12 判坏），这样即使别处还有 `ConnectAll`（例如进了 Mu 图形菜单 `BootManagerMenu.c:1033`），也踩不到雷。

### 8.5 验证顺序（不碰设备也能先做完 1–3）

| # | 做什么 | 判据 |
|---|---|---|
| 1 | 静态：`grep` 新 FD 的 `BdsDxe`/我们的驱动里**不再出现** `EfiBootManagerConnectAll` 的调用点 | `fd-dxe-audit` 那套脚本可直接复用（`modules.txt` + 反汇编） |
| 2 | 静态：确认新模块在 FV 里、且 DXE.inc 里排在 `BdsDxe` 之前 | `modules.txt` 出现新 GUID |
| 3 | 离线：用 `dump_fd.py` 比对 v8/v9 的 FV，确认只多了我们的模块 | FV 大小增量 ≈ 模块大小 |
| 4 | 真机（低风险）：`fastboot flash boot_b` + `fastboot continue` | 屏上不再出现 `[Volume Up] Boot Manager` 之后的长时间无响应；直接进 bootmgfw |
| 5 | 真机：ESP 里**删掉** `\EFI\BOOT\BOOTAA64.EFI` 再启 | 仍能进 Windows ⇒ 证明走的是我们注册的 `\EFI\Microsoft\Boot\bootmgfw.efi`，`MsBootPolicy` 未被执行 |

---

## 9. 风险 / 未证事项（诚实标注）

| 项 | 状态 | 说明 |
|---|---|---|
| `tb331fc.toml` 的 `uefi_fd.base = 0x5FC00000` 与 skill 的 `0x5F400000` 不一致 | **【未证】冲突** | 本机 checkout 的 toml 写 `0x5FC00000`（与 XBL FD 同址），而 skill `references/01-hardware-memory-map.md:15,23-24` 明确写 `0x5F400000` + `FD Reserved 0x5FC00000`。两者不能同时对。**BootShim 的 `text_offset` 取值直接依赖这个数**，做 §8 之前必须先钉死（查实际构建日志里的 `BLD_*_FD_BASE`）。属 t3/构建链范畴，本报告不越界改。 |
| 「LUN4 的 FAT 探测 = `ConnectAll` 挂死真因」 | **【推断-强】** | 依据：skill Pitfall 5（真机现象）+ topaz 的 `mu-fat-fixes.patch` **注释原文**（`FAT12 with 4 KiB sectors (Xiaomi logfs) hangs this driver`）。缺口：**没定位到具体是哪几个分区/哪一次 `ConnectController`**（`internal-esp/REPORT.md:170` 同样记为未决）。 |
| `MsBootPolicy` 的 SSD 序列在 TB331FC 上最终选了哪个卷 | **【未证】** | `SelectAndBootDevice` 先 `SortHandles` 再逐卷试；排序是按 device path 二进制/PCI 号。**ESP 是不是第一个被试的卷没有运行时证据**。这解释了为什么「有时要等很久」——它可能在别的卷上先试过。 |
| `vendor_boot_b` 当前是否为原厂有效 v4 | **【未证】** | 只从 ABL 反汇编知道「v4 必须能载入 `vendor_boot`」；我们一直只刷 `boot_b`，所以**大概率**原厂 `vendor_boot_b` 还在。若哪天刷过 `vendor_boot`，v4 镜像会直接失败。 |
| topaz 的 ESP 是否真有 `\EFI\BOOT\BOOTAA64.EFI` | **【推断-强】** | 推理链：`fastboot boot`（RAM boot，NVRAM 可能不持久）也能起 Windows ⇒ 起 Windows 不依赖持久 `Boot####` ⇒ 只能靠 `MsBootPolicy` 的「removable media boot behavior」⇒ ESP 上必有该文件。**未在 topaz 仓库里找到直接证据**（其文档只说 `esp` 是 "Windows boot (EFI system partition)"）。 |
| topaz 的 `WinRe.c` 触摸坐标/资产索引 | 【已证-源码】但**不可直接复用** | 分辨率/触摸 IC 不同（topaz 1080×2400 + FT5452；TB331FC 1200×2000 + 各自 touch），只能抄结构不能抄常量。 |
| 本报告未触碰设备 | ✅ | 全部结论来自本地源码/反汇编/既有报告；未 adb / 未 fastboot / 未 9008。 |

---

## 10. 证据索引（file:line，便于复核）

**Mu-Silicium（`E:\rom\TB331FC_UEFI\Mu-Silicium`）**

| 位置 | 内容 |
|---|---|
| `Common/Mu/PcBdsPkg/MsBootPolicy/MsBootPolicy.c:636` | `EfiBootManagerConnectAll()` ← 全链唯一非定向全连接 |
| 同上 `:28-31` / `:614-634` / `:673` | `mSddBootSequence={MsBootHDD}` / 参数 `'S'` 分派 / `SelectAndBootDevice(SFS, FilterNoUSB)` |
| 同上 `:367-390` | 逐卷 `EfiBootManagerBoot()` |
| `Silicon/Silicium/SiliciumPkg/Library/MsBootPolicyLib/MsBootPolicy.c:64-71` | `GetBootSequence` → `EFI_UNSUPPORTED`（= 用硬编码序列） |
| `Silicon/Silicium/SiliciumPkg/Library/MsBootOptionsLib/MsBootOptionsLib.c:246-248` | 注册 `Internal Storage`(参数 `"SSD"`) / `USB Storage`(参数 `"USB"`)，`Position=-1` |
| `Common/Mu/PcBdsPkg/PcBdsPkg.dec:78` | `gMsBootPolicyFileGuid = 50670071-478f-4be7-ad13-8754f379c62f` |
| `Silicon/.../BootManagerLib/BootManager.c:39-58` / `:145-172` / `:227-242` | `BeforeConsole`（注册选项，**不 ConnectAll**）/ `PriorityBoot`（菜单）/ `BdsEntry` |
| `Mu_Basecore/MdeModulePkg/Universal/BdsDxe/BdsEntry.c:509,927,955,972,1095,1143` | 唯一 `ConnectAll`（Driver####）/ `BeforeConsole` / `ConnectAllDefaultConsoles` / `AfterConsole` / `PriorityBoot` / `BootBootOptions` |
| `Mu_Basecore/.../UefiBootManagerLib/BmConnect.c:18-56` | `BmConnectAllDriversToAllControllers`：全 handle `ConnectController(...,TRUE)` + `Dispatch` 循环 |
| 同上 `:67-86` / `:107-186` | `ConnectAll` 三段式 / `ConnectDevicePath`（定向逐节点） |
| `Mu_Basecore/.../UefiBootManagerLib/BmBoot.c:1943-2060` / `:1731-1846` | `EfiBootManagerBoot`（`:2057` 定向连 / `:2058` 取 buffer）/ `BmGetNextLoadOptionDevicePath` 分支 |
| 同上 `:703` / `:780` / `:1085` | 短形式展开里的三处 `ConnectAll` |
| 同上 `:1139` / `:1215` | `FileDevicePath(handle, EFI_REMOVABLE_MEDIA_FILE_NAME)` |
| 同上 `:2191` / `:2204` | 5 分钟看门狗 / `StartImage` |
| `Mu_Basecore/MdePkg/Include/Uefi/UefiSpec.h:2270` | `\EFI\BOOT\BOOTAA64.EFI` |
| `Mu_Basecore/MdeModulePkg/Application/BootManagerMenuApp/BootManagerMenu.c:1033` | 进菜单先 `ConnectAll`（按键路径也会踩雷） |
| `Silicon/Silicium/SiliciumPkg/SiliciumPkg.dsc.inc:241,474` + `Extra.fdf.inc:11` | `MsBootPolicyLib` / `MsBootPolicy.inf` 的接线 |
| `Resources/Configs/tb331fc.toml` vs `tapas.toml` | 我们 v4 / topaz v1+gzip+append_dtb |
| `Resources/ramdisk` | 5 字节占位（实测） |
| `BootShim/BootShim.S`（`upstream-research/_fetch/BootShim.S`） | `_StackBase .quad FD_BASE` / 拷贝循环 / `br x5` |

**本机 FD 审计**

| 位置 | 内容 |
|---|---|
| `fd-dxe-audit/modules.txt:75` | `BdsDxe 6d33944a-… 0x5E48E` |
| `fd-dxe-audit/modules.txt:91` | `BootManagerMenuApp eec25bdc-… 0x17A64` |
| `fd-dxe-audit/modules.txt:92` | `MsBootPolicy 50670071-… APPLICATION 0x5703C` |
| `fd-dxe-audit/str_msbootpolicy.txt:1` | 该模块 sha256 `acdafeea…`（可用于确认改没改到） |

**topaz-woa（`E:\rom\work\woa\win-drivers\_src\topaz-woa`）**

| 位置 | 内容 |
|---|---|
| `uefi/TopazOtgDxe/TopazOtgDxe.c:627` / `:506-611` / `:602` / `:610` | `ReadyToBoot` 注册 / 菜单主体 / 「Windows」= `break` / `RaiseTPL` |
| `uefi/TopazOtgDxe/WinRe.c:249-315` | 触摸 WinRE 页状态机（返回值即菜单项） |
| `uefi/build_topaz_uefi.sh:15-17` / `:48-49` | 三个补丁 / `build_uefi.py -d tapas` + `mu_v4pack.sh` |
| `uefi/patches/mu-memorymap-topaz.patch` | AOP/CDSP/TZ/PIL 保留区 |
| `uefi/patches/mu-fat-fixes.patch` | **FAT 卷>分区 / FAT12+4K 判坏（否则 UFS 驱动挂死）** |
| `uefi/patches/mu-topazotg.diff` | `DXE.inc` + `dsc` 接线 |
| `uefi/mu_v4pack.sh:1-16` | v1→v4：解压 / 对齐 / `text_offset=0`, `image_size=len`, `flags=0xA` / 无 ramdisk 重打 |
| `README.md:39` / `:52-58` | *"Xiaomi ABL ignores v1"* / Boot menu 一节 |
| `docs/ANDROID_SLOT_A.md:34` | *"the UEFI depends on the current ABL (BOOT.XF.4.1-00361, header-v4 behaviour)"* |
| `docs/WINDOWS_USB_AND_INSTALL.md:14` / `tools/topaz-boot.sh` | topaz 的 `fastboot boot` / `set_active` 流程 |

**本机 ABL 逆向 / 运行期**

| 位置 | 内容 |
|---|---|
| `abl-hdr-version/REPORT.md:16-21` | ★ v1 可用、`hdr+0x66C==0x670`、「v1 被拒」已证伪 |
| 同上 `§1.2`（`:47-50`）/ `§1.3`（`:54-72`） | 版本分派表 / 重复分派 |
| 同上 `§2.1`（`:86-100`）/ `§2.2` | `QueryBootParams` 读哪些字段 / 3 条失败条件 |
| 同上 `§5.1`（`:271-289`）/ `§6.2`（`:327-338`） | **v4 的 5 条硬要求（含 `vendor_boot`）** / 建议用 v4+原厂 `vendor_boot` |
| `abl-cmd-surface/REPORT.md §2.3`（`:111-121`）/ `§3`（`:124-162`）/ `§4`（`:165-185`） | 命令表无 `boot` / RAM 启动能力 = 无 / `unknown command` 三证 |
| 同上 `§3.3`（`:149-162`） | `continue` 是唯一加速入口 / **AVB 解锁即跳过** |
| `bds-chainload/REPORT.md:9-17` | XBL 的 QcomBds → `LinuxLoader`（**别与 Mu 的 BdsDxe 混淆**） |
| 同上 `:17,195` | TB331FC 的 FAT 卷：`modem_a`(180 MB FAT16)、`bluetooth_a`(64 MB FAT16) |
| `windows-v8-usb-debug/REPORT-USB.md:291,315-316` | 26.88 s 到 NoBootOS ⇒ `ConnectAll` 未挂死 / 各项耗时量级 |
| `boot-cause-20261201/00-SUMMARY.md:3,20-45` | **当前真实卡点（L5/L6）**、两条未决方向、判据表 |
| `internal-esp/REPORT.md:32,97,170` | `HideUfsLun4` 注入点 / LUN4 在 UEFI 里不可见 / 未定位具体触发分区 |
| `autoboot-research-20261130/REPORT.md:332-333` | ★ 时序坑：BDS 前无人 `ConnectAll`，此刻禁止 `ConnectAll` |

---

## 11. 给主线的一句话

**`ConnectAll` 不是必经之路：它只是 `MsBootPolicy.efi`（BootOrder 末尾的一个 FV 应用）里的一行。把一条「ESP + `\EFI\Microsoft\Boot\bootmgfw.efi`」的完整-device-path `Boot####` 插到 BootOrder 第 0 位，`ConnectAll` 就物理上不可达；而按本机最新证据（2026-12-01），BDS 和 bootmgfw 其实早就通了，真正卡的是 L5/L6（WIM→ramdisk / 内核早期）。所以 t2 的产出应当被当作「**降低 L2 不确定性 + 拿到一个可控的直启入口**」，而不是「修当前故障」。**

# 06 — bootmgr → winload 交接阶段分析（`bootmgfw.efi` 只读静态证据）

> 任务：判断 TB331FC / Mu UEFI(v8) 启动内部 WinPE 时"logo+转圈 10 分钟+"是否卡在 **bootmgr→winload 交接**，并给出可区分的实验。
> 约束：**只读、离线**。未连接设备、未刷写、未改动任何镜像；所有中间产物在 `boot-cause-20261201\_work\`（脚本 + 反汇编/字符串导出）。
> 分析对象：`E:\rom\work\woa\winpe-verify-20261130\extracted\EFI\Microsoft\Boot\bootmgfw.efi`

---

## 0. TL;DR（先看这 6 条）

1. **"导入表"是不存在的**：该 PE 的 `Import Directory` / `IAT` / `LoadConfig` 全部为 0（见 §2）。EFI 应用本来就不靠 PE 导入解析服务，所以"从导入表看它用了哪些 UEFI 服务"这条路走不通。我用**间接调用点重建**替代（§3）：真正被调用的 Boot Services 里，`LoadImage`、`StartImage` **各只有 1 处**。
2. **交接调用只有一条路径，而且没有任何重试循环**：`FUN_100af8e0`（读 BCD device/path）→ `FUN_100cc5c8`（`BlImgStartImage`）→ `BlEfiLoadImage`(`0x10039c28`) → `BS->LoadImage`(`0x10039ce4`) → 修补子镜像 `LoadedImage` → `BS->StartImage`(`0x100cc8a4`) → EFI_STATUS→NTSTATUS。LoadImage 之后只做状态转换，StartImage 之后只做清理和返回，**外层没有"分配失败重试 / 设备路径重解析"那种环**。
3. 因此把假设改写成一句话：**如果真卡在"交接"，它不可能卡在交接调用本身**，只可能卡在 (a) 交接**之前**（BCD device 是 `ramdisk=[boot]\sources\boot.wim`，bootmgr 必须先造出 ramdisk 并解开 WIM，才能从里面打开 `\windows\system32\boot\winload.efi`），或 (b) 交接**之后**（winload 已经跑起来，卡在 Mu 的 timer/event/ExitBootServices 语义上）。
4. 最有希望的无固件改动实验：**把 `boot.wim` 里的 `winload.efi` 换成一个自绘一行字然后死循环的 stub**（§6 E1-A）。屏幕变了 = 交接已发生；屏幕没变 = 卡在 bootmgr 侧。这一个实验就能把假设劈成两半。
5. 次强实验：**BCD 副本把 device/osdevice 从 ramdisk 改成普通分区**（§6 E2），直接绕开 WIM/ramdisk 材料化。若立刻有变化 ⇒ 时间花在 WIM→ramdisk，而不是交接。
6. 一个容易被误判的细节：`bootmgfw.efi` 里有 `.trans` 段（ARM64 接管 MMU 的跳内核 trampoline），但**全文件没有任何直接分支指向它（0 callers）**，它是共享 boot library 的残留，**不能**用它推断"bootmgr 自己会跳内核"。

---

## 1. 方法与证据级别

| 项 | 内容 |
|---|---|
| 反汇编 | `llvm-objdump 18.1.8`（`C:\Program Files\LLVM\bin\llvm-objdump.exe`），`-d --no-show-raw-insn`，410,844 行 / 32 MB |
| 头部/资源 | 同一套 LLVM 的 `llvm-readobj`（LLVM 18 的 `llvm-objdump` 没有 `--coff-imports/--coff-exports`，这两个开关在 20+ 才有） |
| 交叉验证 | 自写脚本 `pefile 2024.8.26` + `capstone 5.0.9`（ARM64）逐指令扫描；`llvm-objdump` 遇数据会停，capstone 开 `skipdata` 才能扫完全部 1.67 MB `.text` |
| 函数边界 | 用 `.pdata` 解出 **3,878** 个 `RUNTIME_FUNCTION`，脚本里按地址二分定位"某地址属于哪个函数" |
| 证据级别 | **【已证】**=指令/字节直接读出；**【强推】**=多处独立证据合起来只有一种解释；**【待证】**=需要实验或 winload 侧分析 |

复现脚本（可原样重跑，全部只读）：`_work\pe_meta.py`、`_work\strings.py`、`_work\bs.py`（严格两步间接调用）、`_work\bs2.py`（全局 gBS 扫描）、`_work\a64b.py`（`func/at/callers/lit/sxref/selfloops` 查询器）、`_work\sdi.py`。

---

## 2. 文件身份（【已证】）

| 字段 | 值 |
|---|---|
| 路径 | `...\extracted\EFI\Microsoft\Boot\bootmgfw.efi` |
| SHA256 | `D4956D3093F59DA855D7FF8A663265C15905C098F30A7E8BBB29320A6F85BC58` |
| 大小 | 1,789,800 B |
| 格式 | PE32+ (0x20B) / machine **0xAA64** / subsystem **10 = EFI application** |
| 版本资源 | FileVersion `10.0.22621.1 (WinBuild.160101.0800)`，InternalName `bootmgr.exe`，FileDescription `Boot Manager` |
| PDB | `bootmgfw.pdb`（CodeView RVA 0x20284），GUID `eb62 79f7 4f0e a453 f859 f553 fa19 60aa` |
| 链接器 | 14.30，镜像基址 0x10000000，SizeOfImage 0x1F8000 |
| EntryPoint | RVA 0x23490（VA 0x10023490） |
| 签名 | 有，CertificateTable RVA 0x1B2A00 / 9,576 B（WIN_CERTIFICATE rev 0x200，type 2） |
| 段 | `.text` va 0x1000 size 0x197ED4；`.trans` va 0x199000 size 0x78；`.data` va 0x19A000 size 0x43371；`.pdata` 0x1DE000/0x7930；`.rsrc` 0x1E6000/0x10988；`.reloc` 0x1F7000/0xEF8 |
| 数据目录 | Export 0x198EA0/0x34（**0 个导出**，只有 dll 名 `bootmgr.dll`）；**Import = 0**；**IAT = 0**；LoadConfig = 0；DelayImport = 0 |

> 版本号 22621.1 与 `bootmgfw.efi` 的 ARM64 变体一致；它的 `InternalName` 写 `bootmgr.exe` 是正常的（同一份代码链出 `.exe` 与 `.efi` 两个壳）。

---

## 3. ① "导入表"：为什么没有，以及它实际调了哪些 UEFI 服务

### 3.1 没有导入表（【已证】）

`llvm-objdump -p` 的输出：

```
Entry 1 0000000000000000 00000000 Import Directory      <- RVA 0, size 0
Entry c 0000000000000000 00000000 Import Address Table
Entry a 0000000000000000 00000000 Load Configuration Directory
```

这是 EFI 应用的标准形态：PE 层没有符号解析，服务从 `EFI_SYSTEM_TABLE` 拿。所以"看导入表"拿不到信息——**但它留下的调用指纹可以完整重建**。

### 3.2 服务表指针存在哪（【已证】）

入口按 UEFI ABI 收 `x0=ImageHandle, x1=SystemTable`，第一条 `bl` 就是初始化：

```
10023490  stp x29,x30,[sp,#-0x10]!
10023498  bl  0x10037b10          ; EfiInitialize(ImageHandle, SystemTable)  ← x0/x1 已是入口参数
1002349c  cbnz x0, 0x100234a8     ; 返回 EFI context，NULL 即失败
```

初始化函数 `FUN_10037b10` 里能直接看到服务派发：

```
10037b68  ldr x8,[x21,#0x60]      ; x21 = SystemTable → BootServices
10037b70  ldr x8,[x8,#0x98]       ; BS->HandleProtocol
10037b74  blr x8                  ; (LoadedImageImageHandle, &LoadedImageProtocol, &li)
10037bec  ...
10037bcc  ldr x8,[x8,#0x28]       ; BS->AllocatePages
10037bd0  blr x8                  ; (AllocateMaxAddress=2, EfiLoaderData=2, 1, &addr)
```

两个全局在 `0x10038f88` 处落盘（`ldp x8,x10,[x1,#8]` 取到 ST 后）：

```
10038f98  str x10,[x8,#0x8e0]     ; gST  = 0x101dc8e0
10038f9c  ldr x8,[x10,#0x60]      ; SystemTable->BootServices
10038fa4  str x8, [x9,#0x8d8]     ; gBS  = 0x101dc8d8
10038fa8  ldr x9,[x10,#0x58]      ; SystemTable->RuntimeServices
```

后续全文件的服务调用统一是 `adrp/ldr gBS → ldr x8,[x8,#slot] → blr x8`。

### 3.3 一个必须知道的调用约定（【已证】）

它**不传 `This`**：`x0` 直接就是第一个真实参数。

| 站点 | 代码 | 说明 |
|---|---|---|
| `0x10039ce4` | `mov w0,#0` … `ldr x8,[x8,#0xc8]` | `x0=BootPolicy=0` → `LoadImage(BootPolicy, Parent, DevicePath, FilePath, Src, SrcSize, &Image)` |
| `0x10039068` | `x0=x1=x2=x3=0` | `SetWatchdogTimer(0,0,0,NULL)` = **关掉固件看门狗** |
| `0x10038078` | `x0 = &GUID` | `LocateDevicePath(GUID, &DevicePath, &Handle)` |
| `0x10050e14` | `x0=1, x1=&Event, x2=&Index` | `WaitForEvent(1, &Event, &Index)` |

> 这条很关键：**Mu 的 BootServices 实现必须容忍 `This` 被忽略**（EDK2 系实现都不校验 `This`，所以能跑）。反过来说，看到 `x0=0` 不要误判成"参数错"。
>
> 每个服务调用外面都套着 TPL 记账：`ldr w19,[0x101c6000+0x660]; cmp w19,#1; b.eq skip; mov w0,#1; bl 0x101682a8` → 调用 → `bl 0x101682a8(w19)`。即**所有设备/IO 调用都在 TPL_CALLBACK 及以上执行**（`0x101682a8` 是"设 TPL"包装，`0x101c6660` 是当前 TPL 记账）。这一点在 §5 的情形 C/D 里有意义。

### 3.4 重建出的服务使用表（【强推】= 两轮独立扫描 + 人工核对调用点上下文）

扫描方式：① `ldr X,[Y,#0x60]`（BS）或 `[Y,#0x58]`（RT）→ `ldr Z,[X,#slot]` → `blr Z`；② `adrp/ldr gBS` → `ldr Z,[..,#slot]` → `blr Z`。再逐个看上下文排除 vtable 误报（例：`0x1007da04` 是 BL 自己的块设备读 vtable 槽 0xc8，`0x1007e864`/`0x100811ec` 是对象 vtable 槽 0xd0，**都不是** BS）。

| slot | 服务 | 站点数 | 代表地址 |
|---|---|---|---|
| 0xC8 | **LoadImage** | **1** | `0x10039ce4`（`BlEfiLoadImage`） |
| 0xD0 | **StartImage** | **1** | `0x100cc8a4`（`BlImgStartImage`） |
| 0x38 | GetMemoryMap | 6+ | `0x10039e50`, `0x1002d428`, `0x100dc590` |
| 0x58 | SetTimer | 7 | `0x10039bf4`, `0x1004e9c4`, `0x10050450` |
| 0x60 | WaitForEvent | 2 | `0x10050e1c`, `0x10095b14` |
| 0xF8 | Stall | 2 | `0x1003a19c`, `0x1004eaa0` |
| 0x108/0x110 | ConnectController / DisconnectController | 1 / 1 | `0x1003a128` / `0x1003a490` |
| 0xB0/0xB8 | LocateHandle / LocateDevicePath | 1 / 2 | `0x1003a954` / `0x10038088`, `0x1003a870` |
| 0x98/0x118/0x120 | HandleProtocol / OpenProtocol / CloseProtocol | 4 / 1 / 2 | `0x1003aac4`, `0x1003abb8`, `0x100380b4` |
| 0x28/0x30/0x40/0x48 | AllocatePages / FreePages / AllocatePool / FreePool | 1/1/1/4 | `0x10037bd0`, `0x100ff1ec`, `0x1002dfb8`, `0x1004c44c` |
| 0x18/0x20 | RaiseTPL / RestoreTPL | 3/1 | `0x10027398`… |
| 0x50/0x78/0x68/0x70 | CreateEvent / CheckEvent / SignalEvent / CloseEvent | 4/2/2/1 | `0x10039b78`, `0x10039a44`, `0x1003a0ac`, `0x10039aac` |
| 0x100 | SetWatchdogTimer | 1 | `0x10039068`（关看门狗） |
| 0x140 | LocateProtocol | 1 | `0x10169870` |
| RT 0x18 / 0x20 | GetTime / SetTime | 1 / 1 | `0x1004f528` / `0x1004e4454` |

**没有出现**：`SetVirtualAddressMap`（RT 0x38）、`GetVariable/SetVariable`、`ExitBootServices`（`0x1007fb9c` 的 `ldr x8,[x8,#0xe8]` 是 `[x19]` 对象 vtable，不是 gBS）。这与"bootmgr 不碰虚拟地址映射、不碰 UEFI 变量、把 ExitBootServices 留给 winload"完全一致。

---

## 4. ② winload 的调用路径

### 4.1 路径从哪来：BCD 元素 `0x12000002`

`FUN_10028f38`（0x1002914c 一带）在"取 path 元素失败且状态 = `0xC0000225`(STATUS_NOT_FOUND)"时补默认值，二选一：

```
10029128  add w8,w19,#0x80000000 ; 判 status<0
10029130  ldr w8,#0x10029298     ; 0xC0000225 = STATUS_NOT_FOUND
10029138  b.ne  0x1002926c
10029140  ldr w1,#0x100292a4     ; BCD element = 0x12000002  (ApplicationPath)
1002914c  adrp x8,#0x10006000
10029150  add  x9,x8,#0x560      ; L"\Windows\System32\winload.efi"
10029154  adrp x8,#0x10006000
10029158  add  x8,x8,#0x5a0      ; L"\Windows\System32\boot\winload.efi"
1002915c  csel x2,x9,x8,eq       ; 由 0x100ae328 返回的一个 byte 决定
10029160  bl   0x100aedd8        ; 写回 path 元素
```

同一函数的字面量池里还有 `0x11000001`(device)、`0x26000022`、`0xc000000e`(STATUS_NO_SUCH_DEVICE)、`0xc00000bb`(NOT_SUPPORTED)、`0xc000000d`(INVALID_PARAMETER) —— 这是 **BCD 对象/元素合法性校验 + 补默认值**的扫描器（`FUN_10028f38`，896 B）。

> 对本机：他们自己的 WinPE BCD 里 `path` 已显式写 `\windows\system32\boot\winload.efi`（`winpe-verify-20261130\REPORT.md` §4），所以"默认路径二选一"这条**不是**本次故障点。真正关键的是 **`device` 是 ramdisk**（见 §4.3）。

### 4.2 唯一的交接路径

```
FUN_100af8e0 (320 B)   ← 「装载并启动 boot application」
  ldr x0,[x22,#0x18]; w1=0x11000001; bl 0x100ae778   ; 取 device 元素 → x21
  ldr x0,[x22,#0x18]; w1=0x12000002; bl 0x100ae538   ; 取 path  元素 → x20
  ldr w8,[x21]; cmp w8,#5  → 不是 5 就落到同一条 cmp：要求 w8(#4)
                若 type==4：放行（走 0x100af998）
                若 type==5：改读全局 0x1019e458 的 [0]，也要求 ==4；全局为空 → 0xC000000E
                其它 → 0xC00000BB、0xC000000D
  ldr x0,[x22,#0x18]; w1=0x22000002; bl 0x100ae538   ; 取 SystemRoot（备用）
  bl 0x100cc5c8                                     ; ← 交接发生在这里
        ↓
FUN_100cc5c8 (920 B)   ← BlImgStartImage
  bl 0x10039c28              ; BlEfiLoadImage(...)  ← 内部只有 1 处 BS->LoadImage
  bl 0x1003aa50              ; OpenProtocol(handle, &LoadedImageProtocol, &li)
  ldr x8,[x8,#0x18]; str x8,[x9,#0x18]   ; 子镜像 LoadedImage.DeviceHandle = 父的
  ldr x9,[sp,#0x28]; str x25,[x9,#0x20]  ; 子镜像 LoadedImage.FilePath     = 我们的
  bl 0x1011e9f8              ; 阶段/进度切换
  adrp/ldr gBS; ldr x8,[x8,#0xd0]; blr x8  ; BS->StartImage(handle, 0, 0)  ← 唯一
  bl 0x10038a98              ; EFI_STATUS → NTSTATUS
```

关键：`BlEfiLoadImage`(`FUN_10039c28`) 内部只有

```
10039cc0  adrp x8,#0x101dc000 ; ldr x8,[x8,#0x8d8]   ; gBS
10039cd4  ldr  x8,[x8,#0xc8]                         ; BS->LoadImage
10039ce4  blr  x8
10039ce8  cmp w19,#1 ; mov x20,x0                    ; 保存 status
10039cfc  mov x0,x20 ; bl 0x10038a98 ; b 0x10039d0c ; 转换后**直接返回**
```

**没有任何跳回 0x10039cc0 的分支**（`_work\a64b.py selfloops` 与逐函数检查都确认）。StartImage 之后同理：`bl 0x10038a98` → `bl 0x100975f8` / `bl 0x10046d18`（清理）→ 返回。

> **结论（对假设的直接回答）**：在"交接调用"这一层，**没有内存分配失败重试、没有设备路径重解析、没有 Stalled 轮询**。若现象是无限转圈，那 10 分钟不是耗在这两个 `blr` 上。
>
> 你说的"内存分配失败重试 / 设备路径重解析"在 bootmgr 里**确实存在，但位置更早**：分配重试对应 `TcbLaunchRamDiskAllocationRetry` + 两条 ramdisk 内存错误串（§4.3）；设备路径重解析对应 `0x10039a00–0x1003b400` 那片 `ConnectController`/`LocateDevicePath`/`HandleProtocol` 的重连-枚举代码（§5-3）。两者都在 `BlImgStartImage` **之前**。

### 4.3 交接之前必须先"有东西可 `LoadImage`"

本机 BCD：`device = osdevice = ramdisk=[boot]\sources\boot.wim,{7619dcc8-fafe-11d9-b411-000476eba25f}`，`ramdisksdidevice = boot`、`ramdisksdipath = \boot\boot.sdi`（来源：`winpe-verify-20261130\REPORT.md` §4）。也就是说 **`\windows\system32\boot\winload.efi` 在 WIM 里面**，`LoadImage` 拿到的 `DevicePath` 必须已经指向"装好内容的 ramdisk 文件系统"。bootmgr 侧的对应证据（全部【已证】字符串/常量）：

| 证据 | 位置 | 含义 |
|---|---|---|
| `$SDI0001` | .text rva 0xD058 | bootmgr **解析 SDI**（boot.sdi 的魔数） |
| `Ramdisk device creation failed due to insufficient memory (%08x).` | rva 0x7F12 | 造 ramdisk 时分配内存失败的错误路径 |
| `There isn't enough memory available to create a ramdisk device.` | rva 0x1A346C | 同一失败的用户可见文案 |
| `TcbLaunchRamDiskAllocationRetry` | rva 0x20008（遥测名） | **存在"ramdisk 分配重试"这个事件** |
| `MSWIM` / `WIMH.` / `\System Volume Information\WimOverlay.*` | rva 0x9FE08 / 0x10570 / 0xB440 | bootmgr 自带 WIM 相关代码 |
| `\boot\resources\bootres.dll`、`\boot\resources\custom\bootres.dll` | rva 0x1F580 / 0x1F510 | 开机画面资源**从启动设备上读** |
| `\boot\fonts\*.ttf`（8 种）、`\winlogo1..5.bmp`、`\qrcode1..5.bmp` | rva 0x1F288… / 0x1FFF8… | BGFX 的 logo/动画/字体 |
| `BGFX_ERR: Failed to load the resource library.` / `...open a handle to the resource WIM.` | rva 0x1F182 / 0x1F202 | 资源库/WIM 打开失败路径 |
| `BGFX: Failed to preallocate progress memory!` | rva 0x1F680 | **动画进度内存预分配** |
| `DISP [%dx%dx%d]` / `ANIM [%dx%d] (%d, %d) {%d}` / `LOGO` / `TEXT` | rva 0x1EF38… | BGFX 布局调试串（谁在画 logo+动画） |

**强推**：因为 `device` 是 WIM ramdisk，而 `winload.efi` 在 WIM 里，所以"读 WIM 100 MB / 5 s = 20 MB/s"只证明**压缩数据的顺序读取**不慢；后面还必然有"解出镜像内容并落到 ramdisk"的一步（1.6 GB 未压缩，见 §5-1）。**步速 20 MB/s 与"1.6 GB 解压+写入"是两件事，不能互相背书。**

### 4.4 `.trans` 段说明什么、不说明什么

`0x10199000`（78 B）是 ARM64 的 **"接管 MMU 后进内核" trampoline**：

```
ldr x1..x5 ← 页表参数
msr TTBR0_EL1,x1 ; isb ; msr TTBR1_EL1,x2 ; isb ; msr TCR_EL1,x3
isb ; msr MAIR_EL1,x4 ; isb ; tlbi vmalle1 ; dsb sy ; isb ; ic iallu ; dsb sy ; isb
ldr x1,[x5] ; mov sp,x1 ; 恢复 x18..x30 ; x0=0 ; ret
```

【已证】全文件 **0 个 `bl/b` 指向 0x10199000**（我用 `callers` 扫过；也可能经计算地址间接到达，但没有任何 adrp+add 命中）。它和 winload/winresume 共用同一套 boot library，被链接进来而已。**不要**据此认为 bootmgr 会自己进内核。

---

## 5. ③ "会表现为无限转圈"的情形，按可能性排序

先定一个判读原则（很重要，能省掉一半实验）：

- **转圈在动** ⇒ 有一个活着的 timer/event 循环（`SetTimer`+`CheckEvent`/`WaitForEvent`，或 BGFX 的动画时钟）。
- **动画平滑** ⇒ 阻塞发生在一个"等事件"的路径上（不会是把 CPU 卡在同步读里）。
- **动画冻住/卡顿** ⇒ 阻塞在同步 `Stall`/`ReadBlocks`/死锁。
- **谁在画**：bootmgr 的 BGFX 与 winload 都用同一套 `bootres.dll` 资源画 logo+环，**视觉上是连续的**，靠"画面风格"分不出来 —— 所以必须用 §6 的实验。

### 1【最可能】WIM → ramdisk 的"材料化"阶段（严格说**不是交接**）

- 机制：bootmgr 读 `\boot\boot.sdi`（本机 3,170,304 B，`$SDI0001`，头里 `PART` 块在 0x400）→ 造 ramdisk → 把 `\sources\boot.wim` 的 boot image 展开进去 → 才有 `\windows\system32\boot\winload.efi`。
- 量级：WIM 298,357,019 B（LZX:15），DISM 报的未压缩大小 **1,606,526,360 B（≈1.5 GiB）**。单线程 LZX 解压 + 1.5 GiB 写入 + 内存分配，在 4×A53 上**分钟级**是合理的；一旦 `AllocatePages` 因碎片/可用内存不足而失败，代码里有 `Ramdisk device creation failed ... insufficient memory` 与 `TcbLaunchRamDiskAllocationRetry` 这条**重试**路径 ⇒ 可能长时间不报错。
- 为什么和"假 WIM 5 秒"不矛盾：假 WIM 没有合法的资源/镜像表，走到某一步就提前失败返回，**根本没进入 1.5 GiB 的展开**；而 20 MB/s 只测了"读压缩流"。
- 判据：这段时间 CPU 应该忙/发热；等 30–60 min 看是否自己前进；屏幕上的环应保持平滑（BGFX 在 timer 上）。

### 2【次可能】winload 已启动，卡在早期 UEFI 交互（真"交接后"）

- 已知的 ARM64/EDK2 类真凶：`ExitBootServices` 因 `GetMemoryMap` 的 `MapKey` 在两次调用之间发生变化而循环重试；`SetVirtualAddressMap` 的 `EFI_UNSUPPORTED`/描述符对齐；`BS->SetTimer`/`WaitForEvent` 在 TPL_CALLBACK 下不被投递（Mu 的 DXE core timer 若把 notify 排到 TPL_CALLBACK，而 winload 在 TPL_CALLBACK 上自旋等它，就是**永久等**）。
- 本文件能提供的侧面证据：bootmgr 自己在 TPL_CALLBACK 上调 `WaitForEvent`（§3.3），说明它假定"raised TPL 下事件仍会被投递"——**这个假设在 Mu 上是否成立没人验证过**，而 winload 会用同一套假设。
- 判据：必须靠 E1/E4 区分；单纯看屏幕不行。

### 3【中等】设备/控制器枚举被 Mu 的 `ConnectController` 语义拖住

- bootmgr 的 EFI 设备层集中在 `0x10039a00–0x1003b400`：`ConnectController`(0x1003a128) + `Stall`(0x1003a19c) + `DisconnectController`(0x1003a490) + `LocateDevicePath`/`LocateHandle`/`HandleProtocol` 混在一起，是"重连→重新枚举→再打开"的形态。
- 已知同类经验：Mu 上 UFS LUN 4 扫描会让 `ConnectAll` 永久挂（skill 里记录过，`HideUfsLun4` 才绕过）。WinPE 引导走的是同一条 BDS/设备栈，**如果 v8 里 LUN 只藏了 4 而仍有别的慢/坏 LUN，会在这里长时间卡**。
- 判据：E4 的 hook 会直接看到 `ConnectController` 反复进入同一路径。

### 4【中等偏低】BGFX 资源缺失 → 图形/字体路径长等待或重试

- ESP 上若缺 `\boot\resources\bootres.dll` 或 `\boot\fonts\*`，会走 `BGFX_ERR: Failed to load the resource library` / `Failed to open a handle to the resource WIM` 分支。此时"logo+环"可能来自内嵌 fallback，而进度/动画的某些阶段会长时间等待或反复失败。
- 判据：离线核对 ESP 是否有 `\boot\resources\bootres.dll`；再对照 E1（stub）时画面行为。

### 5【低，但一旦命中就是"教科书式无限等"】BitLocker 网络解锁

- `FUN_10050a70`（1088 B）里 `WaitForEvent(1,&evt,&idx)` + `SetTimer` + 有界重试（`sub x25,x25,#1; cbnz`），错误串 `ERROR: Failed to send request for BitLocker network protocol`（rva 0xC870）。这是 **BitLocker 网络解锁客户端**，等的是网络应答。
- WinPE 一般不触发；但如果 BCD/策略里带了网络解锁/BitLocker 相关元素，这里会以"等网络超时"的形式长时间转圈。
- 判据：查 BCD 是否有相关元素（离线可查）；或 E4 看到 `WaitForEvent` 长时间不进不退。

### 6【基本排除】I/O 本身慢

- 20 MB/s 的顺序读（100 MB/5 s）已经很能说明介质不慢；而且 §4.2 的 `LoadImage` 前后没有重读逻辑。
- 除非"重读"发生在 WIM 展开里（同一段被读两遍），这归到 1。

---

## 6. ④ 可区分它们的实验设计（优先"不改固件"）

> 前提 E0：先离线确认 **Secure Boot 是否使能**（Mu 的配置/变量）；后面的 E1 会替换 `winload.efi`，SB 开启时会被 Code Integrity 拦掉，实验会变成"另一种失败"。

### E1（最强，纯介质改动）把 WIM 里的 `winload.efi` 换成自绘 stub

做法：DISM 挂载 `\sources\boot.wim` 的 index 1 → 覆盖 `\Windows\System32\Boot\winload.efi`（和/或 `\Windows\System32\winload.efi`）→ 提交 → 原样放回 ESP。stub 用他们已有的 Mu 工具链编一个 ARM64 EFI app 即可（几十行）。三种变体，一次只放一个：

| 变体 | stub 行为 | 观察 | 结论 |
|---|---|---|---|
| **A** | 直接把屏幕刷成纯色 + 写大字 `WINLOAD-STUB`，然后 `for(;;) Stall` | 屏幕是否变化 | **变 = 交接已发生**（问题在 winload 内或之后）；**不变 = 卡在 bootmgr 侧**（WIM/ramdisk/设备/BGFX） |
| **B** | 同上画字，然后 `return EFI_SUCCESS` | bootmgr 的反应（错误页/重启/黑屏） | 验证 StartImage 返回后的错误处理，补全控制流 |
| **C** | 画字 → `GetMemoryMap` → `ExitBootServices` → 再画一行（或写固定内存签名/串口）→ 死循环 | 第二行是否出现 | 区分"winload 早期"与"winload 后期/内核前" |

要点：
- 换 `winload.efi` **不动 BCD**（path 不变），所以这是单变量实验。
- 变体 A 的"屏幕不变"很有信息量：它证明 bootmgr **没有**走到 `StartImage`，那么 10 分钟一定花在 §5-1/3/4 上（再上 E2 就能锁定是哪一段）。
- 想更省事：stub 里先画字，再读 `EFI_LOADED_IMAGE`，把 `LoadOptions`/`FilePath` 的字符串也画出来——顺便验证 bootmgr 传参是否符合预期。

### E2（次强，纯配置改动）BCD 副本绕开 WIM/ramdisk

复制一份 BCD，把 OS 项的 `device`/`osdevice` 从 `ramdisk=[boot]\sources\boot.wim,{...}` 改成普通分区（`partition=\Device\...` 或 `[boot]`），`path` 指向 FAT 上的 `winload.efi` 副本。

- 若"10 分钟"变成"很快进入下一个失败点" ⇒ 时间确实花在 **WIM→ramdisk 材料化**（§5-1）。
- 若仍然一样慢 ⇒ 材料化不是瓶颈，去看 §5-2/3/4。
- 注意：这条会让 winload 找不到 ramdisk 而后续失败，**这是预期的**——我们要的是"到失败点的时间"，不是成功启动。

### E3（量级验证）把 WIM 做小

用 DISM 去掉可选组件（WinPE-WMI/Scripting/PowerShell/NetFX/HTA/Fonts…），把未压缩体积从 1.5 GiB 压到 <300 MB，其余不变。

- 明显变快/能过 ⇒ 证实 §5-1 的"解压+内存"瓶颈（并顺带验证 RAM 上限）。
- 没变化 ⇒ 排除 §5-1。

### E4（固件侧**被动**观测，不改行为）hook `LoadImage`/`StartImage`

在 Mu 里加一个小 DXE 驱动，在 `gBS->LoadImage` / `gBS->StartImage`（以及 `ConnectController` / `WaitForEvent`）外面包一层：打印 `DevicePath` 文本 + `EFI_STATUS` + 时间戳到 **FrameBufferSerialPort**（他们已有 `-r DEBUG` 的屏幕日志链路，skill 里写过）。

- 这是"一次就定性"的观测：能看到 winload 到底有没有被 `LoadImage`、`StartImage` 返回了什么。
- 风险低（纯包装、不改返回值），但它**是**固件改动——所以排在 E1/E2 之后。
- 若能顺手记录 `GetMemoryMap` 的 `MapKey` 变化和 `ExitBootServices` 返回码，§5-2 直接闭环。

### E5（零成本旁证）时间/热/电与"是否偶发前进"

- 记录：转圈 2 min / 10 min / 30 min / 60 min 时设备温度、电量下降速率、是否出现一次"跳帧/黑一下"。
- CPU 忙 + 发热 + 最终前进 ⇒ 吞吐/解压型（§5-1）。
- 冷、安静、永不前进 ⇒ 逻辑等待（§5-2/3/5）。

### E6（可选）QEMU 对照

同一 ESP+WIM 在 `winpe-qemu-20261130` 那套 QEMU(edk2/AVP) 里跑。若 QEMU 能进 WinPE 而真机不能 ⇒ 指向 Mu 设备栈/timer（§5-3/2）；若 QEMU 也一样卡在 logo ⇒ 指向镜像/BCD/材料化（§5-1）。

### 判据总表

| 观测 | 指向 |
|---|---|
| E1-A 屏幕变 | 交接已发生 → §5-2（winload 内） |
| E1-A 屏幕不变 | 卡在 bootmgr 侧 → §5-1/3/4 |
| E2 变快 | §5-1（WIM→ramdisk） |
| E3 变快 | §5-1（体积/内存） |
| E4 看到 `StartImage` 进入但永不返回 | §5-2（winload 内 UEFI 交互） |
| E4 看到 `ConnectController` 反复 | §5-3 |
| E4 看到 `WaitForEvent` 长时间不返回 | §5-2/5（timer 投递或网络） |
| 动画冻住 | 同步阻塞（读/Stall/死锁），不是事件等待 |
| 动画平滑但永不前进 | 事件等待型（timer 循环、网络、枚举重试） |

---

## 7. 未证 / 边界（别把这些当结论用）

1. **"转圈"归属未定**：bootmgr 的 BGFX 与 winload 用同一套 `bootres.dll` 资源画 logo+环，视觉连续；不靠 E1/E4 无法判定当前是谁在画。
2. **WIM→ramdisk 的"展开"函数没有定位到具体地址**：字符串与遥测名（`$SDI0001`、`Ramdisk device creation failed…`、`TcbLaunchRamDiskAllocationRetry`）足以证明这条路径存在，但 LZX 解压本体我没有逐函数跟进去；因此"1.5 GiB 展开"是**强推**而不是【已证】。
3. **`boot.sdi` 的 ramdisk 容量字段没解出来**：文件 3,170,304 B，头 0x400 处是 `PART` 块（0x410=0x2000 块大小、0x420=7、0x440=`WIM`、0x450=文件大小），**没找到明显的容量字段**。若要用"ramdisk 装不下 1.5 GiB"这条假设，需要另找工具/在 bootmgr 里下断点确认；本条位**待证**。
4. **winload.efi 侧未做静态分析**（它在 `boot.wim` 里，2,102,720 B，ARM64，subsystem 16）。§5-2 的所有内容都是"已知行为 + 本文件的侧面证据"，不是对 winload 的取证。
5. **"每处 BS 调用都在 TPL_CALLBACK 上"**是从 `0x101c6660` 记账 + `0x101682a8(w0=1)` 推断的包装语义，未在真机验证 TPL 值。
6. 未连设备、未刷写；本报告不改变任何镜像，所有实验都需要用户另行授权后在设备上执行。

---

## 8. 证据索引（地址一览，便于复核）

| 地址 | 内容 |
|---|---|
| 0x10023490 | PE EntryPoint：`bl 0x10037b10`（EfiInitialize） |
| 0x10037b10 | EfiInitialize：HandleProtocol(0x98) / AllocatePages(0x28)，构造 context |
| 0x10038f88–0x10038fa8 | gST=0x101dc8e0、gBS=0x101dc8d8 落盘 |
| 0x10039068 | `SetWatchdogTimer(0,0,0,NULL)`（关看门狗） |
| 0x10039c28 | `BlEfiLoadImage` 包装 |
| 0x10039ce4 | **唯一的 `BS->LoadImage`** |
| 0x10039e50 | GetMemoryMap（设备层） |
| 0x1003a128 / 0x1003a19c / 0x1003a490 | ConnectController / Stall / DisconnectController |
| 0x1004e9c4 / 0x1004eaa0 | SetTimer / Stall（wait 库） |
| 0x10050a70 | BitLocker 网络解锁客户端（含 WaitForEvent，有界重试） |
| 0x10050e1c | `WaitForEvent(1,&evt,&idx)` |
| 0x10095b14 | 另一处 `WaitForEvent(1,&evt,&idx)` |
| 0x100af8e0 | 读 BCD device/path + 启动 boot application |
| 0x100cc5c8 | `BlImgStartImage` |
| 0x100cc8a4 | **唯一的 `BS->StartImage`** |
| 0x10199000 | `.trans` MMU trampoline（0 callers） |
| rva 0x6560 / 0x65a0 | `\Windows\System32\winload.efi` / `...\boot\winload.efi` |
| rva 0x7F12 | Ramdisk 分配失败格式串 |
| rva 0xD058 | `$SDI0001` |
| rva 0x1A346C | "There isn't enough memory available to create a ramdisk device." |
| rva 0x20008 | 遥测名 `TcbLaunchRamDiskAllocationRetry` |
| rva 0x1F182 / 0x1F202 / 0x1F680 | BGFX 资源库 / 资源 WIM / progress 内存 |
| rva 0x1F510 / 0x1F580 | `\boot\resources\custom\bootres.dll` / `\boot\resources\bootres.dll` |

#!/system/bin/sh
# =============================================================================
# scan_fat_volumes.sh  —  TB331FC FAT 畸形卷只读扫描器（t3 产出）
# =============================================================================
# 目的：设备在 Android、adb 可用且已 root 时，把 UFS 每个 LUN 的每个分区头 512 B
#       读出来，按 Mu-Silicium / EDK2 EnhancedFatDxe 自己的判据复算这个分区
#       "会不会被 Fat 驱动当成一个 FAT 卷"、"是 FAT12/16/32"、"声明的卷大小
#       是否超过分区实际大小"，最后打印可疑清单。
#
# 为什么不用 `grep FAT32` 这种土办法：
#   - 偏移 82 (0x52) 的 8 字节 "FAT32   " 只在 FAT32 卷里有意义；
#     FAT12/FAT16 卷的类型字符串在偏移 54 (0x36)（本次实测的 logfs 就是这样：
#     0x36 处是 "FAT12   "，0x52 处是引导代码，不是字符串）。
#   - 真正决定驱动行为的不是字符串，而是 BPB 里算出来的簇数：
#     EnhancedFatDxe/Init.c 用 (TotSec - FirstClusterLba) >> log2(SecPerClus)
#     得到 MaxCluster，< 0xFF5 判 FAT12，否则 FAT16；FAT32 由 FatSz16==0 判。
#   所以本脚本两头都看：字符串只做旁证，结论一律以"按 EDK2 公式复算的几何"为准。
#
# 只读保证：
#   * 全程只有 `dd if=<块设备>` 单向读，没有任何 mkfs / dd of= / sgdisk / parted /
#     setprop / mount 操作；
#   * 唯一写盘的位置是 /data/local/tmp 下的临时目录（存 512 B 头和 byte 列表）；
#   * 不改分区表、不写分区、不动 boot 槽位。
#
# 用法：
#   adb push scan_fat_volumes.sh /data/local/tmp/
#   adb shell su -c 'sh /data/local/tmp/scan_fat_volumes.sh'
#   # 想把 TSV 拉回电脑：
#   adb shell su -c 'OUT_TSV=/data/local/tmp/fat.tsv sh /data/local/tmp/scan_fat_volumes.sh'
#   adb pull /data/local/tmp/fat.tsv
#
# 环境变量（都可选）：
#   BYNAME   默认 /dev/block/by-name
#   OUT_TSV  默认 /data/local/tmp/scan_fat_volumes.tsv（空字符串=不写文件）
#   ONLY     e.g. ONLY='bluetooth logfs' 只扫名字匹配这些关键字的设备
# =============================================================================

set -u

BYNAME="${BYNAME:-/dev/block/by-name}"
OUT_TSV="${OUT_TSV-/data/local/tmp/scan_fat_volumes.tsv}"
ONLY="${ONLY:-}"

# ---------------------------------------------------------------------------
# 0) 必须是 root：/dev/block/sdX 是块设备，普通用户 open 会被 SELinux/权限挡住
# ---------------------------------------------------------------------------
if [ "$(id -u)" != "0" ]; then
  if command -v su >/dev/null 2>&1; then
    echo "[i] 非 root，用 su 重新执行自己"
    exec su -c "sh $0"
  fi
  echo "ERROR: 需要 root 才能读 /dev/block 原始块设备" >&2
  exit 2
fi

TMP="${TMPDIR:-/data/local/tmp}/fat_scan.$$"
mkdir -p "$TMP" || { echo "ERROR: 无法创建临时目录 $TMP" >&2; exit 3; }
trap 'rm -rf "$TMP"' EXIT INT TERM

if [ -n "$OUT_TSV" ]; then
  : > "$OUT_TSV" 2>/dev/null || { echo "WARN: 无法写 $OUT_TSV，改为只打印" >&2; OUT_TSV=""; }
fi

# TSV 表头：每列含义写在 REPORT 里，这里给短名方便 awk 后续处理
[ -n "$OUT_TSV" ] && printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n' \
  name dev part_bytes uefi_lun bps spc totsec vol_bytes fatsz maxcluster fattype flags verdict >> "$OUT_TSV"

# ---------------------------------------------------------------------------
# 1) awk 主体：把 512 个十进制字节 + 分区实际大小 送进来，复算 EDK2 的判定
#    输入（-v）：name, psize（分区字节数）
#    输入（stdin）：每行一个 0..255 的十进制数，共 512 行
#    输出：一行 TSV
# ---------------------------------------------------------------------------
AWK_PROG='
function u16(o) { return b[o] + b[o+1]*256 }
function u32(o) { return b[o] + b[o+1]*256 + b[o+2]*65536 + b[o+3]*16777216 }
# 把 8 字节字符串读出来（不可打印字符换成 .）
# 注意：awk 里 "名字 (表达式)" 可能被当成函数调用，所以这里拆成两步拼接
function s8(o,   s,i,c,t) {
  s = ""
  for (i = 0; i < 8; i++) {
    c = b[o+i]
    if (c >= 32 && c < 127) t = sprintf("%c", c); else t = "."
    s = s t
  }
  return s
}
# 判定 bps 是不是 2 的幂并求 log2
function log2pow(v,   n) {
  n = 0
  while (v > 1) { if (v % 2 != 0) return -1; v = v / 2; n++ }
  return n
}
BEGIN { n = 0 }
{ b[n++] = $1 + 0 }
END {
  flags = ""
  verdict = "OK"
  fattype = "-"; maxcluster = -1; volbytes = 0; fatsz = 0

  # --- 先看这 512 B 像不像一个 FAT 引导扇区 -------------------------------
  bps     = u16(11)      # 0x0B BytsPerSec
  spc     = b[13]        # 0x0D SecPerClus
  rsvd    = u16(14)      # 0x0E RsvdSecCnt
  nfats   = b[16]        # 0x10 NumFATs
  rootent = u16(17)      # 0x11 RootEntCnt
  tot16   = u16(19)      # 0x13 TotSec16
  media   = b[21]        # 0x15 Media
  fat16   = u16(22)      # 0x16 FATSz16
  tot32   = u32(32)      # 0x20 TotSec32
  fat32sz = u32(36)      # 0x24 FATSz32
  sig     = b[510] + b[511] * 256   # 0x55AA（小端！b[510]=0x55, b[511]=0xAA）
  # 两处"类型字符串"：0x36=54 是 FAT12/16 卷的，0x52=82 是 FAT32 卷的
  tstr54  = s8(54)
  tstr82  = s8(82)

  # 明显不是 FAT：没有 0x55AA(=43605) 结尾，或关键字段为 0
  if (n < 512 || sig != 43605 || rsvd == 0 || nfats == 0 || bps == 0) {
    print name "\t" dev "\t" psize "\t" lun "\t" bps "\t" spc "\t0\t0\t0\t-1\t-\tnone\tNOT_FAT"
    exit
  }

  # --- 复刻 EnhancedFatDxe/Init.c 的拒绝条件（顺序与源码一致）-------------
  sectors = (tot16 != 0) ? tot16 : tot32     # Init.c:283-286 Sectors
  if (sectors == 0) { flags = flags ",NO_SECTORS" }

  # Init.c:288-292  FATSz16==0 就走 FAT32 分支
  isfat32 = (fat16 == 0)
  spf = isfat32 ? fat32sz : fat16

  # Init.c:304-306  SectorSize 必须是 2 的幂
  ba = log2pow(bps)
  if (ba < 0) flags = flags ",BPS_NOT_POW2"
  # Init.c:309-311  9..12 → 512/1K/2K/4K
  if (ba >= 0 && (ba < 9 || ba > 12)) flags = flags ",EDK2_REJECT_BPS_" bps

  # Init.c:313-320  SecPerClus 必须是 2 的幂且 <= 2^7
  sca = (spc > 0) ? log2pow(spc) : -1
  if (sca < 0) flags = flags ",SPC_NOT_POW2"
  if (sca > 7)  flags = flags ",EDK2_REJECT_SPC"

  # Init.c:322-329  Media 合法性
  if (media <= 247 && media != 240 && media != 0 && media != 1) flags = flags ",MEDIA_BAD"

  # Init.c:334-337  非 FAT32 的 RootEntries 不能为 0
  if (!isfat32 && rootent == 0) flags = flags ",ROOTENT_ZERO"

  # Init.c:361-374  几何复算
  rootsectors = int((rootent * 32 + bps - 1) / bps)
  fatlba      = rsvd
  rootlba     = nfats * spf + fatlba
  firstclus   = rootlba + rootsectors
  volbytes    = sectors * bps                       # ← VolumeSize（Init.c:371）
  if (sectors >= firstclus) maxcluster = int((sectors - firstclus) / spc)
  else maxcluster = -2                              # 下溢：UINTN 减法会变成天文数字

  if (maxcluster == -2) {
    # Sectors < FirstClusterLba：Init.c:374 是 UINTN 无符号减法，会下溢成 ~2^64。
    # 非 FAT32 会被 Init.c:382 的 ">=0xFFF5 ⇒ EFI_VOLUME_CORRUPTED" 挡住；
    # FAT32 分支只判 "<0xFFF5 ⇒ CORRUPTED"，下溢值轻松通过 ⇒ 带着天文数字 MaxCluster
    # 一路跑到 FileSpace.c:732 FatComputeFreeInfo()，那才是真正的"不返回"。
    if (isfat32) { fattype = "32*"; flags = flags ",UNDERFLOW_FAT32(WOULD_RUN_UNBOUNDED)" }
    else         { fattype = "?";   flags = flags ",UNDERFLOW_FAT16(EDK2_REJECTS)" }
  } else if (!isfat32) {
    # Init.c:381-391
    if (maxcluster >= 65525) { fattype = "?"; flags = flags ",CORRUPT_MAXCLUSTER" }
    else fattype = (maxcluster < 4085) ? "12" : "16"
  } else {
    # Init.c:392-402
    if (maxcluster < 65525) { fattype = "32"; flags = flags ",CORRUPT_MAXCLUSTER" }
    else fattype = "32"
  }

  fatsz = spf * bps                                 # Volume->FatSize
  # 自洽性：这张 FAT 表够不够放 maxcluster+2 个表项？
  need = (fattype == "12") ? (maxcluster + 2) * 3 / 2 : (maxcluster + 2) * 2
  if (fattype == "32") need = (maxcluster + 2) * 4
  if (maxcluster > 0 && fatsz > 0 && need > fatsz) flags = flags ",FAT_TOO_SMALL"

  # ★ topaz 补丁 (a)：卷声明大于分区实物 → 会读到分区外
  if (volbytes > psize) flags = flags ",TOPAZ_A_VOL>PART(" volbytes ">" psize ")"
  # ★ topaz 补丁 (b)：FAT12（topaz 机器上是 logfs，4 KiB 扇区）
  if (fattype == "12") flags = flags ",TOPAZ_B_FAT12"

  # 旁证：字符串和算出来的类型对不上（很多机型的分区都这样，只做参考）
  a = tstr54; gsub(/ +$/, "", a)
  if (a ~ /^FAT/ && fattype != "-" && a != ("FAT" fattype)) flags = flags ",STR54_" a
  a = tstr82; gsub(/ +$/, "", a)
  if (a ~ /^FAT/ && fattype != "-" && a != ("FAT" fattype)) flags = flags ",STR82_" a

  # 判词
  if (flags ~ /TOPAZ_/ || flags ~ /UNDERFLOW_FAT32/) verdict = "SUSPECT"
  else if (flags != "") verdict = "WARN"
  else verdict = "OK"
  sub(/^,/, "", flags)
  if (flags == "") flags = "none"

  print name "\t" dev "\t" psize "\t" lun "\t" bps "\t" spc "\t" sectors "\t" volbytes "\t" fatsz "\t" maxcluster "\t" fattype "\t" flags "\t" verdict
}
'

# ---------------------------------------------------------------------------
# 2) 主循环：遍历 /dev/block/by-name 里的每一个符号链接
# ---------------------------------------------------------------------------
TOTAL=0; NFAT=0; NSUS=0

# 先把结果收集到内存里，最后统一打印 + 生成可疑清单
RESULT="$TMP/result.tsv"
: > "$RESULT"

for link in "$BYNAME"/*; do
  [ -e "$link" ] || continue
  name=$(basename "$link")

  # ONLY 过滤（可空）
  if [ -n "$ONLY" ]; then
    hit=0
    for k in $ONLY; do
      case "$name" in *"$k"*) hit=1 ;; esac
    done
    [ "$hit" = "1" ] || continue
  fi

  # 2.1 解析符号链接拿到真正的块设备节点（/dev/block/sde5 这种）
  dev=$(readlink -f "$link" 2>/dev/null)
  if [ -z "$dev" ]; then
    dev=$(ls -l "$link" 2>/dev/null | sed -n 's/.* -> //p')
  fi
  [ -b "$dev" ] || continue

  # 2.2 分区实际大小（字节）
  psize=$(blockdev --getsize64 "$dev" 2>/dev/null)
  if [ -z "$psize" ] || [ "$psize" = "0" ]; then
    psize=$(stat -c %s "$dev" 2>/dev/null)
  fi
  [ -n "$psize" ] || psize=-1

  # 2.3 猜这个分区挂在哪个 UFS LUN 上
  #     TB331FC 的 Android 侧映射（已由 persist=sda2 / bluetooth_a=sde5 两个独立
  #     观测确认）：sda=LUN0, sdb=LUN1, sdc=LUN2, sdd=LUN3, sde=LUN4, sdf=LUN5
  base=$(basename "$dev")
  disk=$(echo "$base" | sed 's/[0-9]*$//')
  case "$disk" in
    sda) lun="0" ;; sdb) lun="1" ;; sdc) lun="2" ;;
    sdd) lun="3" ;; sde) lun="4" ;; sdf) lun="5" ;;
    *)   lun="?" ;;
  esac

  # 2.4 只读 512 B 引导扇区
  dd if="$dev" bs=512 count=1 2>/dev/null > "$TMP/boot.bin"
  sz=$(stat -c %s "$TMP/boot.bin" 2>/dev/null)
  [ "$sz" = "512" ] || { echo "[skip] $name ($dev) 读不到 512 B（sz=$sz）" >&2; continue; }

  # 2.5 转成一行一个十进制字节（toybox 有 od 用 od，没有就退回 hexdump）
  if command -v od >/dev/null 2>&1; then
    od -An -tu1 -v -N 512 "$TMP/boot.bin" | tr -s ' ' '\n' | sed '/^$/d' > "$TMP/bytes.txt"
  else
    hexdump -v -e '1/1 "%u\n"' -n 512 "$TMP/boot.bin" > "$TMP/bytes.txt"
  fi

  # 2.6 复算几何
  line=$(awk -v name="$name" -v dev="$dev" -v psize="$psize" -v lun="$lun" \
              "$AWK_PROG" "$TMP/bytes.txt")
  [ -n "$line" ] || continue

  TOTAL=$((TOTAL + 1))
  echo "$line" >> "$RESULT"

  fattype=$(echo "$line" | awk -F'\t' '{print $11}')
  verdict=$(echo "$line" | awk -F'\t' '{print $13}')
  [ "$fattype" != "-" ] && NFAT=$((NFAT + 1))
  [ "$verdict" = "SUSPECT" ] && NSUS=$((NSUS + 1))

  [ -n "$OUT_TSV" ] && echo "$line" >> "$OUT_TSV"
done

# ---------------------------------------------------------------------------
# 3) 打印全表
# ---------------------------------------------------------------------------
printf '\n'
printf '%-22s %-6s %-12s %-3s %-5s %-4s %-9s %-11s %-5s %-6s %s\n' \
  NAME NODE BYTES LUN BPS SPC TOTSEC VOLBYTES FAT MAXCLUS FLAGS/VERDICT
printf '%s\n' "--------------------------------------------------------------------------------------------------------------"
awk -F'\t' '{
  printf "%-22s %-6s %-12s %-3s %-5s %-4s %-9s %-11s %-5s %-6s %s [%s]\n",
         $1, $2, $3, $4, $5, $6, $7, $8, $9, $10, $12, $13
}' "$RESULT"

# ---------------------------------------------------------------------------
# 4) 可疑清单（这就是要带回 t3 报告里的东西）
# ---------------------------------------------------------------------------
printf '\n'
printf '================= SUSPECT / WARN =================\n'
if [ "$NSUS" = "0" ]; then
  echo "  (没有 SUSPECT)"
else
  awk -F'\t' '$13=="SUSPECT" {
    printf "  [SUSPECT] %-18s node=%-10s part=%-10s vol=%-10s fat=%s  %s\n", $1, $2, $3, $8, $11, $12
  }' "$RESULT"
fi
printf '\n'
awk -F'\t' '$13=="WARN" {
  printf "  [WARN   ] %-18s node=%-10s part=%-10s vol=%-10s fat=%s  %s\n", $1, $2, $3, $8, $11, $12
}' "$RESULT"
printf '\n'

# ---------------------------------------------------------------------------
# 5) 统计 + 结论提示
# ---------------------------------------------------------------------------
echo "总计扫描分区: $TOTAL   能当 FAT 卷打开: $NFAT   SUSPECT: $NSUS"
[ -n "$OUT_TSV" ] && echo "TSV 已写入: $OUT_TSV"
cat <<'HINT'

怎么读这张表
------------
* VOLBYTES 是 BPB 自己声明的卷大小（Init.c:371 VolumeSize），BYTES 是分区实物大小。
  VOLBYTES > BYTES  => 命中 topaz 补丁 (a)：Fat 驱动会把请求发到分区之外。
* FAT=12  => 命中 topaz 补丁 (b)（topaz 机器上是 logfs）。
* FAT_TOO_SMALL => 这张 FAT 表压根装不下 BPB 声明的簇数，目录/簇链读出来是垃圾。
* UNDERFLOW     => TotSec < FirstClusterLba，EDK2 里 UINTN 减法下溢：
                   - UNDERFLOW_FAT16：会被 Init.c:382 的 >=0xFFF5 检查挡掉（无害）
                   - UNDERFLOW_FAT32：FAT32 分支只判 "<0xFFF5"，下溢值轻松通过，
                     驱动会带着 ~2^64 的 MaxCluster 跑到 FileSpace.c:732 的
                     FatComputeFreeInfo()，这才是"真·不返回"
* LUN 列是猜的（按 sda..sdf = LUN0..LUN5）；UEFI 侧只认 VenHw GUID：
  LU0 860845C1-…  LU1 8D90D477-…  LU2 EDF85868-…  LU3 1AE69024-…
  LU4 D33F1985-…  LU5 4BA1D05F-…
  没有 HideUfsLun4 时，Fat 驱动能看见 LUN0..LUN4 的全部 GPT 分区。
HINT

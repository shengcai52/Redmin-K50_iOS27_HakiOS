#!/usr/bin/env python3
"""打包并严格校验 Redmi K50 (rubens) Android Boot v4 + XNUP 镜像（强制校验 cmdline 尾 NUL 与 v4 头字段）。"""
import argparse
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

DEFAULT_CMDLINE = (
    "ufs=2 bootcpu=4 cpus=8 epoch=1798358616 launchd_unsecure_cache=1 "
    "gpu=0 wifi=0 touchscreen=1 buttons=0 mtk_keys=1 haptic=0 sound=0 cam=0 serial=3 "
    "mali_gpu=1 mali_low=0 mali_gpuebpower=1 mali_opp=0 cpufreq_mhz=2850 dvfsrc=2 dvfsrc_dram=7 "
    "metal=3 camtl=1 siri_orb=0 arcturus_hud=0 fb_inuse=1 fb_queue=3 fb_fps=0 backlight=0 fb_filter=0 "
    "loader_return_after=1800"
)


def parse_v4(buf: bytes) -> dict:
    magic = buf[:8]
    ksz, rdsz, osver, hdrsz = struct.unpack_from("<IIII", buf, 8)
    hdrver = struct.unpack_from("<I", buf, 40)[0]
    khead = buf[4096:4100]
    return dict(len=len(buf), magic=magic, ksz=ksz, rdsz=rdsz, osver=osver, hdrsz=hdrsz, hdrver=hdrver, khead=khead)


def main() -> None:
    ap = argparse.ArgumentParser(description="打包并严格校验 rubens HakiOS boot_a 镜像")
    ap.add_argument("--hakios-tools", type=Path, required=True, help="hakios-xnu-kernel/tools 目录路径")
    ap.add_argument("--magiskboot", type=Path, required=True, help="magiskboot 可执行文件路径")
    ap.add_argument("--stock-boot", type=Path, required=True, help="原厂 Android boot_a.img（只读参考）")
    ap.add_argument("--base-kernel", type=Path, required=True, help="含 0x700100 UEFI 前缀与 loader.efi 的基准解包 kernel")
    ap.add_argument("--base-ramdisk-cpio", type=Path, required=True, help="Android 原厂 ramdisk.cpio")
    ap.add_argument("--xnu", type=Path, required=True, help="编译好的 mach.development.bcm2837")
    ap.add_argument("--flashboot-apfs", type=Path, required=True, help="打包好的 flashboot APFS 文件")
    ap.add_argument("--cmdline", default=DEFAULT_CMDLINE, help="XNU 启动参数（自动补齐末尾 NUL）")
    ap.add_argument("--output", type=Path, required=True, help="输出 boot_a 镜像路径")
    args = ap.parse_args()

    sys.path.insert(0, str(args.hakios_tools))
    import image as imgtool  # type: ignore

    prev_k = args.base_kernel.read_bytes()
    uefi_prefix = prev_k[:0x700100]
    prev_payload = prev_k[0x700100:]
    if prev_payload[:4] != b"XNUP":
        raise SystemExit("错误：base-kernel 在 0x700100 处缺少 XNUP 魔数")

    orig_list = list(imgtool.payload_entries(prev_payload))
    orig_dict = dict(orig_list)

    new_cmd = (args.cmdline.strip() + " ").encode("utf-8") + b"\x00"
    if len(new_cmd) >= 1024 or not new_cmd.endswith(b"\x00"):
        raise SystemExit("错误：cmdline 超过 1024 字节或缺少尾 NUL")

    xnu_bytes = args.xnu.read_bytes()
    apfs_bytes = args.flashboot_apfs.read_bytes()

    new_entries = []
    for k, v in orig_list:
        if k == "kernel":
            new_entries.append((k, xnu_bytes))
        elif k == "ramdisk":
            new_entries.append((k, apfs_bytes))
        elif k == "cmdline":
            new_entries.append((k, new_cmd))
        else:
            new_entries.append((k, v))

    new_payload = imgtool.payload_pack(new_entries)
    rt = dict(imgtool.payload_entries(new_payload))
    assert rt["cmdline"] == new_cmd and rt["cmdline"].endswith(b"\x00"), "XNUP cmdline 回环校验失败"
    assert len(rt["kernel"]) == len(xnu_bytes), "XNUP kernel 长度回环校验失败"
    assert len(rt["ramdisk"]) == len(apfs_bytes), "XNUP ramdisk 长度回环校验失败"
    assert rt["loader.efi"] == orig_dict["loader.efi"], "XNUP loader.efi 回环校验失败"

    with tempfile.TemporaryDirectory() as td:
        tdir = Path(td)
        shutil.copyfile(args.stock_boot, tdir / "boot.img")
        shutil.copyfile(args.base_ramdisk_cpio, tdir / "ramdisk.cpio")
        (tdir / "kernel").write_bytes(uefi_prefix + new_payload)
        subprocess.run([str(args.magiskboot), "repack", "boot.img", "new-boot.img"], cwd=tdir, check=True)
        args.output.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(tdir / "new-boot.img", args.output)

    orig_v4 = parse_v4(args.stock_boot.read_bytes())
    new_v4 = parse_v4(args.output.read_bytes())
    assert new_v4["len"] == 67108864, f"镜像长度异常: {new_v4['len']}"
    assert new_v4["magic"] == b"ANDROID!", f"magic 异常: {new_v4['magic']!r}"
    assert new_v4["hdrver"] == 4, f"header_version 异常: {new_v4['hdrver']}"
    assert (new_v4["rdsz"], new_v4["osver"], new_v4["hdrsz"]) == (
        orig_v4["rdsz"], orig_v4["osver"], orig_v4["hdrsz"]
    ), "v4 头关键字段与原厂 boot_a 不一致"
    assert new_v4["khead"][:2] == b"\x1f\x8b", f"kernel 非 gzip 头: {new_v4['khead'].hex()}"
    assert new_v4["ksz"] < 60 * 1024 * 1024, f"kernel 体积过大: {new_v4['ksz']}"
    print(f"打包与全项校验通过: {args.output} (ksz={new_v4['ksz']} / {new_v4['ksz']/1024/1024:.2f} MB)")


if __name__ == "__main__":
    main()

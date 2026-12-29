#!/usr/bin/env python3
"""将 arm64 Mach-O 二进制的 cpusubtype 设为 0x80000002 (arm64e PAC00) 并使用 ldid -S 重新签名。"""
import argparse
import struct
import subprocess
from pathlib import Path


def main() -> None:
    ap = argparse.ArgumentParser(description="标记 arm64e PAC00 并重新 ad-hoc 签名")
    ap.add_argument("binary", type=Path, help="目标 Mach-O 文件（如 HakiosMetal 或 libvulkan_panfrost.dylib）")
    ap.add_argument("--ldid", default="ldid", help="ldid 可执行文件路径（默认从 PATH 查找）")
    args = ap.parse_args()

    with args.binary.open("r+b") as f:
        magic, cputype, cpusub = struct.unpack("<III", f.read(12))
        if magic != 0xFEEDFACF or cputype != 0x0100000C:
            raise SystemExit(f"错误：不是 64 位 ARM64 Mach-O（magic={hex(magic)}, cputype={hex(cputype)}）")
        f.seek(8)
        f.write(struct.pack("<I", 0x80000002))
    print(f"已更新 cpusubtype: {hex(cpusub)} -> 0x80000002 ({args.binary})")

    subprocess.run([args.ldid, "-S", str(args.binary)], check=True)

    # 校验头与 LC_CODE_SIGNATURE
    buf = args.binary.read_bytes()
    _, _, new_sub, _, ncmds, _ = struct.unpack_from("<IIIIII", buf, 0)
    off = 32
    has_cs = False
    for _ in range(ncmds):
        cmd, cmdsize = struct.unpack_from("<II", buf, off)
        if cmd == 0x1D:
            has_cs = True
        off += cmdsize
    if new_sub != 0x80000002 or not has_cs:
        raise SystemExit("校验失败：cpusubtype 或 LC_CODE_SIGNATURE 异常")
    print(f"校验通过: size={len(buf)} B, cpusubtype=0x{new_sub:08x}, LC_CODE_SIGNATURE={has_cs}")


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""将用户从个人设备 vendor 分区合法提取的 mali_csffw.bin 转换为 XNU 编译所需的 hakios_mali_fw.h。"""
import argparse
import hashlib
from pathlib import Path


def main() -> None:
    ap = argparse.ArgumentParser(description="从 mali_csffw.bin 生成 hakios_mali_fw.h（不入库）")
    ap.add_argument("input_bin", type=Path, help="本地 mali_csffw.bin 路径")
    ap.add_argument("output_h", type=Path, help="输出头文件路径（如 <XNU_SRC>/bsd/dev/board/hakios_mali_fw.h）")
    args = ap.parse_args()

    data = args.input_bin.read_bytes()
    sha = hashlib.sha256(data).hexdigest()

    lines = [
        "/* 自动生成：来自用户个人设备提取的 mali_csffw.bin，严禁提交至公开仓库 */",
        f"/* size={len(data)} bytes, sha256={sha} */",
        "#ifndef _HAKIOS_MALI_FW_H_",
        "#define _HAKIOS_MALI_FW_H_",
        "#include <stdint.h>",
        f"static const unsigned char hakios_mali_fw_bin[{len(data)}] = {{",
    ]
    for i in range(0, len(data), 12):
        chunk = ", ".join(f"0x{b:02x}" for b in data[i : i + 12])
        lines.append(f"\t{chunk},")
    lines += [
        "};",
        f"static const unsigned int hakios_mali_fw_bin_len = {len(data)}u;",
        "#endif /* _HAKIOS_MALI_FW_H_ */",
        "",
    ]
    args.output_h.parent.mkdir(parents=True, exist_ok=True)
    args.output_h.write_text("\n".join(lines), encoding="utf-8")
    print(f"已生成 {args.output_h} ({len(data)} 字节, sha256={sha})")


if __name__ == "__main__":
    main()

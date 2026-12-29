#!/usr/bin/env python3
"""开源合规与隐私脱敏提交前自动化审计脚本：发现任何违规文件或敏感字符串立即返回非零退出码。"""
import re
import sys
from pathlib import Path

FORBIDDEN_EXTS = {
    ".img", ".apfs", ".gz", ".ipsw", ".bin", ".dtb", ".metallib",
    ".dylib", ".a", ".o", ".elf", ".efi", ".payload", ".cpio", ".pem", ".key",
}
FORBIDDEN_NAMES = {
    "hakios_mali_fw.h", "mali_csffw.bin", "HANDOFF.md", "HANDOFF_LOG.md", "pl_lk.log",
}
FORBIDDEN_PATTERNS = [
    (re.compile(r"VSBMG6LFQ4AIUGXS", re.I), "真机设备序列号"),
    (re.compile(r"C:[\\/]+Users[\\/]+SHENG", re.I), "本地 Windows 绝对路径"),
    (re.compile(r"/home/sheng(?:/|\b)"), "本地 WSL 家目录路径"),
    (re.compile(r"E:[\\/]+K50ios", re.I), "本地工作盘路径"),
    (re.compile(r"/mnt/e/K50ios", re.I), "本地 WSL 挂载盘路径"),
    (re.compile(r"BEGIN (RSA |EC |OPENSSH )?PRIVATE KEY"), "私钥内容"),
]


def main() -> int:
    root = Path(__file__).resolve().parent.parent
    errors = []

    for p in sorted(root.rglob("*")):
        if ".git" in p.parts:
            continue
        if not p.is_file():
            continue
        rel = p.relative_to(root)
        # 跳过审计脚本自身的正则字面量
        if rel.as_posix() == "scripts/audit_open_source_compliance.py":
            continue
        if p.name in FORBIDDEN_NAMES:
            errors.append(f"[禁止文件] {rel}")
        if p.suffix.lower() in FORBIDDEN_EXTS:
            errors.append(f"[禁止二进制/闭源后缀] {rel}")

        # 扫描文本内容
        try:
            text = p.read_text(encoding="utf-8", errors="ignore")
        except Exception as exc:
            errors.append(f"[读取失败] {rel}: {exc}")
            continue

        for pat, desc in FORBIDDEN_PATTERNS:
            for m in pat.finditer(text):
                line_no = text.count("\n", 0, m.start()) + 1
                errors.append(f"[敏感信息:{desc}] {rel}:{line_no} -> {m.group(0)!r}")

    if errors:
        print("开源合规与脱敏审计 FAILED：")
        for e in errors:
            print("  -", e)
        return 1
    print(f"开源合规与脱敏审计 PASS！已扫描 {root}，零闭源资产、零隐私残留。")
    return 0


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env bash
# 从用户本地合法解包的 iOS 27.2 rootfs 中，拷贝系统裁剪缺失的关键 .metallib 至 flashboot 树。
# 注意：刻意不拷贝 RenderBox.framework/archive.metallib（MTLBinaryArchive 专有格式），仅保留 default.metallib。
set -euo pipefail

if [ "$#" -ne 2 ]; then
  echo "用法: $0 <IOS_ROOTFS_DIR> <FLASHBOOT_TREE_DIR>" >&2
  exit 1
fi

ROOTFS="$1"
DST="$2/lib/metallib"
mkdir -p "$DST"

FILES=(
  "System/Library/PrivateFrameworks/RenderBox.framework/default.metallib"
  "System/Library/PrivateFrameworks/CoreUI.framework/default.metallib"
  "System/Library/Frameworks/CoreImage.framework/default.metallib"
  "System/Library/PrivateFrameworks/CinematicFraming.framework/default.metallib"
  "System/Library/PrivateFrameworks/CinematicCommunication.framework/default.metallib"
  "System/Library/Frameworks/PencilKit.framework/default.metallib"
  "System/Library/PrivateFrameworks/VisionKitCore.framework/default.metallib"
  "System/Library/PrivateFrameworks/NanoUniverse.framework/default.metallib"
  "System/Library/PrivateFrameworks/NanoUniverse.framework/NUNICalliopeShadersCompanion.metallib"
  "System/Library/PrivateFrameworks/ClockKitUI.framework/default.metallib"
  "System/Library/ExtensionKit/Extensions/DynamicBackgroundPosterExtension.appex/default.metallib"
  "System/Library/ExtensionKit/Extensions/GradientBackgroundPosterExtension.appex/default.metallib"
)

for rel in "${FILES[@]}"; do
  src="$ROOTFS/$rel"
  if [ -f "$src" ]; then
    fw="$(basename "$(dirname "$rel")")"
    fn="$(basename "$rel")"
    mkdir -p "$DST/$fw"
    cp -f "$src" "$DST/$fw/$fn"
    echo "已拷贝: $fw/$fn"
  else
    echo "跳过（未找到）: $rel" >&2
  fi
done

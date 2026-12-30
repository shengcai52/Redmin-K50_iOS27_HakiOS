# Redmi K50 (`rubens`, MT6895) HakiOS + iOS 27.2 Mali-G610 Metal 真机点亮与排障手记

> 说明：本文档由真机研发留痕自动脱敏生成，已移除真机设备序列号与本机绝对路径；文中涉及的闭源固件与系统镜像均需用户自行从个人设备合法提取。

---

- 改动文件与范围：仅刷写分区 `boot_a`（镜像 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp2-diag.img`），本助手未改任何源码/脚本/镜像；已将 keys.img 备份至 `<WORK_ROOT>/backup/`；本次为零编译基于 `repack_ios27_dsu_keys` 重建 XNUP payload
- 改动目的：放开单核限制做 60 秒 SMP（cpus=2）取证，观察次核启动（psci/secondary）及潜在 fault 线索
- boot-args 变更：`cpus=1→cpus=2`、`loader_return_after=1800→60`、追加 `keep_words=psci,secondary,fault`；其余参数保持 `ufs=2 bootcpu=4 epoch=1798358616 launchd_unsecure_cache=1 gpu=0 wifi=0 touchscreen=1 buttons=0 mtk_keys=1 haptic=0 sound=0 cam=0 serial=3` 不变
- 实机结果：v4 头校验全过（len=67108864、magic=ANDROID!、hdrver=4、hdrsz=1584、rdsz/osver 相等、ksz 差 27B、khead=1F-8B-08-00），唯一设备 `<DEVICE_SERIAL>`，`flash boot_a` 与 `reboot` 均退出码 0 且含 Finished；已重启，等待实机观察
- 下一步建议：开机观察约 60 秒后取回 loader 日志（重点搜 `psci` / `secondary` / `fault` 及 `loader_return_after` 触发后的 LAST 5KB OF LIVE LOG），视结果决定是否回刷 keys.img 或原厂 boot_a

### [2026-12-28 / SMP 双核进桌面 360s 实测刷机] 变更与验证记录
- 改动文件与范围：仅刷写分区 `boot_a`（镜像 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp2-360.img`），本助手未改任何源码/脚本/镜像；本次零编译基于 `repack_ios27_dsu_keys` 重建 XNUP payload
- 改动目的：已通过 pac.c 确认无 `__DATA,__pac_keys` 故 secondary-entry not found 属无 PAC 构建预期行为；在 cpus=2 下实测双核进入桌面耗时与流畅度
- boot-args 变更：`cpus=1→cpus=2`、`loader_return_after=1800→360`、追加 `keep_words=psci,secondary,fault`；其余参数保持 `ufs=2 bootcpu=4 epoch=1798358616 launchd_unsecure_cache=1 gpu=0 wifi=0 touchscreen=1 buttons=0 mtk_keys=1 haptic=0 sound=0 cam=0 serial=3` 不变
- 实机结果：v4 头校验全过（len=67108864、magic=ANDROID!、hdrver=4、hdrsz=1584、rdsz/osver 相等、ksz 差 29B、khead=1F-8B-08-00），唯一设备 `<DEVICE_SERIAL>`，`flash boot_a` 与 `reboot` 均退出码 0 且含 Finished；已重启，等待实机观察双核进桌面耗时与流畅度
- 下一步建议：实测双核进桌面耗时与触控流畅度，若异常可回刷 `rubens-hakios-ios27-dsu-keys.img`（单核）或 `backup\boot_a.img`（原厂 Android）

### [2026-12-28 / 恢复原厂 Android 14] 变更与验证记录
- 改动文件与范围：仅刷写分区 `boot_a`，使用原厂备份 `<WORK_ROOT>/backup/boot_a.img`（只读未改动，SHA256 `186286C6592FCE6757CDFC0845E8FDE16FF657B88C36234F8785CBD0141C2578`，len=67108864）；未修改任何源码/脚本/镜像
- 改动目的：结束 `rubens-hakios-ios27-dsu-smp2-360.img`（cpus=2 双核进桌面耗时与流畅度）实测，返回 Android 系统
- boot-args 变更：随原厂 boot_a 恢复为原厂启动参数（不再使用 hakios cmdline）
- 实机结果：唯一 fastboot 设备 `<DEVICE_SERIAL>` 刷入成功（Finished，退出码 0）并重启（退出码 0）；adb 确认 `sys.boot_completed=1`、`ro.build.version.release=14`、`ro.boot.slot_suffix=_a`，已正常回到 Android 14（slot _a）
- 下一步建议：如需继续 hakios 测试，重新进 fastboot 后按流程刷对应测试镜像即可；当前系统保持原厂 Android 可用状态

### [2026-12-28 / SMP 双核 SpringBoard 第一现场诊断刷机] 变更与验证记录
- 改动文件与范围：仅刷写分区 `boot_a`（镜像 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp2-sbdiag.img`），本助手未改任何源码/脚本/镜像；本次零编译基于 `repack_ios27_dsu_keys` 重建 XNUP payload
- 改动目的：smp2-360 进桌面耗时由约 3m30s 缩至 3m02s，但设置上滑 2/3 处出现白菊花 respring 且现场被后续 safetyalertsd 崩溃循环覆盖；本轮抓 SpringBoard/backboardd 退出第一现场
- boot-args 变更：`cpus=1→cpus=2`、`loader_return_after=1800→360`，临时追加 `panic_on_error_exit=SpringBoard,backboardd` 与 `keep_words=psci,SpringBoard,backboardd`；其余参数保持 keys 基线不变
- 实机结果：v4 头校验全过（len=67108864、magic=ANDROID!、hdrver=4、hdrsz=1584、rdsz/osver 相等、ksz 差 55B、khead=1F-8B-08-00），唯一设备 `<DEVICE_SERIAL>`，`flash boot_a` 与 `reboot` 均退出码 0 且含 Finished；已重启，待实机观察
- 下一步建议：复现进桌面与设置上滑操作，若触发 panic 则读取屏幕 panic 日志（或 360s loader_return 日志）定位 SpringBoard/backboardd 退出原因

### [2026-12-28 / SMP 双核 pbuf 可读 panic 文本抓取刷机] 变更与验证记录
- 改动文件与范围：仅刷写分区 `boot_a`（镜像 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp2-pbuf.img`），本助手未改任何源码/脚本/镜像；上游已在 `osfmk/arm64/loader_return.c` 过滤 debug_buf 压缩 stackshot 二进制并仅输出 <=3584 字节可读 panic 文本，增量编译 `mach.development.bcm2837` 并重建 XNUP payload
- 改动目的：抓取设置上滑 2/3 处 SpringBoard/backboardd 退出的可读 panic 文本（避免压缩 stackshot 二进制刷屏淹没日志）
- boot-args 变更：保持 `cpus=2`、`loader_return_after=360`、`panic_on_error_exit=SpringBoard,backboardd` 与 `keep_words=psci,SpringBoard,backboardd` 不变
- 实机结果：v4 头校验全过（len=67108864、magic=ANDROID!、hdrver=4、hdrsz=1584、rdsz/osver 相等、ksz 差 208B、khead=1F-8B-08-00），唯一设备 `<DEVICE_SERIAL>`，`flash boot_a` 与 `reboot` 均退出码 0 且含 Finished；已重启，待实机观察
- 下一步建议：复现设置上滑 2/3 处操作触发 SpringBoard/backboardd panic，待 360s loader_return 后读取可读 panic 文本定位退出根因

### [2026-12-28 / SMP 四核 cpus=4 扩展测试刷机] 变更与验证记录
- 改动文件与范围：仅刷写分区 `boot_a`（镜像 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp4-pbuf.img`），本助手未改任何源码/脚本/镜像；本次基于 `repack_ios27_dsu_smp2_pbuf` 零编译重建 XNUP payload，保留 pbuf 补丁内核与 `loader_return_after=360`
- 改动目的：已完成 gpu=0 下 backboardd[36] QuartzCore ogl-context.cpp:1309 push_surface 断言排查并设止损线，转入多核扩展与 Mali-G610 准备；验证四核启动耗时与桌面流畅度
- boot-args 变更：`cpus=2→cpus=4`，移除 `panic_on_error_exit`；保留 `loader_return_after=360`、`keep_words=psci,SpringBoard,backboardd` 及其余基线参数不变
- 实机结果：v4 头校验全过（len=67108864、magic=ANDROID!、hdrver=4、hdrsz=1584、rdsz/osver 相等、ksz 差 20B、khead=1F-8B-08-00），唯一设备 `<DEVICE_SERIAL>`，`flash boot_a` 与 `reboot` 均退出码 0 且含 Finished；已重启，待实机观察
- 下一步建议：实测 cpus=4 下进桌面耗时与桌面/触控流畅度，评估四核稳定性，后续推进 Mali-G610 准备

### [2026-12-28 / SMP 全 8 核 cpus=8 测试刷机] 变更与验证记录
- 改动文件与范围：仅刷写分区 `boot_a`（镜像 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp8-pbuf.img`），本助手未改任何源码/脚本/镜像；本次在确认 `MAX_CPUS>=8` 后基于 `repack_ios27_dsu_smp4_pbuf` 零编译重建 XNUP payload，保留 pbuf 补丁内核、`bootcpu=4` 与 `loader_return_after=360`
- 改动目的：smp4-pbuf 干净跑满 360s、亮屏至锁屏耗时 2m43s 且体感更流畅；本轮验证全 8 核（A55+A78）启动耗时与稳定性
- boot-args 变更：仅 `cpus=4→cpus=8`，其余参数（含 `bootcpu=4`、`loader_return_after=360`、`keep_words=psci,SpringBoard,backboardd` 等）保持不变
- 实机结果：v4 头校验全过（len=67108864、magic=ANDROID!、hdrver=4、hdrsz=1584、rdsz/osver 相等、ksz 差 1B、khead=1F-8B-08-00），唯一设备 `<DEVICE_SERIAL>`，`flash boot_a` 与 `reboot` 均退出码 0 且含 Finished；已重启，待实机观察
- 下一步建议：实测 cpus=8 下亮屏至锁屏/桌面耗时与运行稳定性，确认 8 核（A55+A78）是否全部在线且无异常 reset/panic

### [2026-12-28 / 恢复原厂 Android 14（smp8-pbuf 测试后）] 变更与验证记录
- 改动文件与范围：仅刷写分区 `boot_a`，使用原厂备份 `<WORK_ROOT>/backup/boot_a.img`（只读未改动，SHA256 `186286C6592FCE6757CDFC0845E8FDE16FF657B88C36234F8785CBD0141C2578`，len=67108864）；未修改任何源码/脚本/镜像
- 改动目的：结束 `rubens-hakios-ios27-dsu-smp8-pbuf.img`（cpus=8 全核 A55+A78）测试，返回 Android 系统
- boot-args 变更：随原厂 boot_a 恢复为原厂启动参数（不再使用 hakios cmdline）
- 实机结果：唯一 fastboot 设备 `<DEVICE_SERIAL>` 刷入成功（Finished，退出码 0）并重启（退出码 0）；adb 确认 `sys.boot_completed=1`、`ro.build.version.release=14`、`ro.boot.slot_suffix=_a`，已正常回到 Android 14（slot _a）
- 下一步建议：如需继续 hakios 测试，重新进 fastboot 后按流程刷对应测试镜像即可；当前系统保持原厂 Android 可用状态

### [2026-12-28 / MT6895 Mali 只读状态探针刷机] 变更与验证记录
- 改动文件与范围：仅刷写分区 `boot_a`（镜像 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp8-mprobe.img`），本助手未改任何源码/脚本/镜像；上游新增纯只读 `bsd/dev/board/mtk_mali_probe.c` 并挂载于 `drivers.c`，增量编译退出码 0，打包 `rubens-hakios-ios27-dsu-smp8-mprobe.img`
- 改动目的：验证 MT6895 MFGPLL / MFGCFG / TOPCKGEN / SPM 只读寄存器状态，为后续 Mali-G610 准备收集硬件现状
- boot-args 变更：在 smp8-pbuf 基线（cpus=8、loader_return_after=360 等）上新增 `mali_probe=1` 且 `keep_words` 加入 `mali_probe`
- 实机结果：v4 头校验全过（len=67108864、magic=ANDROID!、hdrver=4、hdrsz=1584、rdsz/osver 相等、ksz 差 843B、khead=1F-8B-08-00），唯一设备 `<DEVICE_SERIAL>`，`flash boot_a` 与 `reboot` 均退出码 0 且含 Finished；已重启，待实机观察
- 下一步建议：开机后查看屏幕或 360s loader_return 日志中 `mali_probe` 相关输出，确认 MFGPLL/MFGCFG/TOPCKGEN/SPM 寄存器读值与 Mali-G610 电源/时钟状态

### [2026-12-28 / MT6895 Mali 探针回显增强刷机（mprobe2）] 变更与验证记录
- 改动文件与范围：仅刷写分区 `boot_a`（镜像 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp8-mprobe2.img`），本助手未改任何源码/脚本/镜像；上游在 `loader_return.c` 的 LAST 5KB OF LIVE LOG 前新增 `g_mali_probe_buf` 回显，增量编译通过并打包 `rubens-hakios-ios27-dsu-smp8-mprobe2.img`
- 改动目的：避免 `mali_probe` 启动早期输出被后续内核日志挤出窗口，确保回传时拿到 MT6895 MFGPLL/MFGCFG/TOPCKGEN/SPM 基线读数
- boot-args 变更：沿用 `mprobe` 参数（`cpus=8`、`loader_return_after=360`、`mali_probe=1`、`keep_words` 含 `mali_probe` 等）不变
- 实机结果：v4 头校验全过（len=67108864、magic=ANDROID!、hdrver=4、hdrsz=1584、rdsz/osver 相等、ksz 差 203B、khead=1F-8B-08-00），唯一设备 `<DEVICE_SERIAL>`，`flash boot_a` 与 `reboot` 均退出码 0 且含 Finished；已重启，待实机观察
- 下一步建议：待 360s `loader_return` 后读取屏幕 `g_mali_probe_buf` 回显段与 LAST 5KB 日志，获取 MFGPLL/MFGCFG/TOPCKGEN/SPM 基线读数

### [2026-12-28 / Mali-G610 Stage 1 上电测试刷机（mali1）] 变更与验证记录
- 改动文件与范围：仅刷写分区 `boot_a`（镜像 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp8-mali1.img`），本助手未改任何源码/脚本/镜像；上游导出 `mtk_fts.c` 加锁 PMIF 封装并升级 `mtk_mali_probe.c` 为 Stage 1 `mali=1`（SPM aoc_up -> MFG1..12 上电 -> MFG1 门控 -> bus_protect_release -> MT6368 VBUCK2 -> 26MHz 晶振 -> 读 GPU_ID `0xa8670004`），同时保留 `mali_probe=1` 只读及 `mali_pdc`/`mali_pll`/`mali_gates` 零编译开关
- 改动目的：验证 MT6895 Mali-G610 Stage 1 电源/时钟链路点亮并读取 GPU_ID（期望 `0x...` 非 0/非 ffffffff）及寄存器状态
- boot-args 变更：镜像内打包 Stage 1 `mali=1` 相关 cmdline（保留 `mali_probe=1` 只读与 cpus=8 / loader_return_after=360 基线，具体以打包 cmdline 为准）
- 实机结果：v4 头校验全过（len=67108864、magic=ANDROID!、hdrver=4、hdrsz=1584、rdsz/osver 相等、ksz 差 1132B、khead=1F-8B-08-00），唯一设备 `<DEVICE_SERIAL>`，`flash boot_a` 与 `reboot` 均退出码 0 且含 Finished；已重启，待实机观察
- 下一步建议：观察是否正常进桌面及 360s `loader_return` 屏幕回显中 `mali_probe` / GPU_ID (`0xa8670004`) 读数；若上电卡死或黑屏，进 fastboot 回刷 mprobe2 或原厂 boot_a

### [2026-12-28 / Mali Stage 1 full（300MHz MFGPLL+PDC+ACP gates）180s 回返测试刷机] 变更与验证记录
- 改动文件与范围：仅刷写分区 `boot_a`（镜像 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp8-mali1-full-180.img`），本助手未改任何源码/脚本/镜像；上游零编译开启 `mali_pdc=1 mali_pll=1 mali_gates=1` 并调整回返时间打包
- 改动目的：因 8 核开机压至 2m15s，将 `loader_return_after` 从 360 调整为 180 以在约 4 分钟回返日志；验证 300 MHz MFGPLL、PDC 与 ACP/master gates
- boot-args 变更：`loader_return_after` 360→180，零编译开启 `mali_pdc=1 mali_pll=1 mali_gates=1`（基于 mali1 的 cpus=8 / mali=1 / mali_probe=1 等基线）
- 实机结果：v4 头校验全过（len=67108864、magic=ANDROID!、hdrver=4、hdrsz=1584、rdsz/osver 相等、ksz 差 18B、khead=1F-8B-08-00），唯一设备 `<DEVICE_SERIAL>`，`flash boot_a` 与 `reboot` 均退出码 0 且含 Finished；已重启，待实机观察
- 下一步建议：约 4 分钟后读取 `loader_return` 屏幕回显（含 g_mali_probe_buf），确认 300 MHz MFGPLL 锁定、PDC 状态、ACP/master gates 释放与 GPU_ID `0xa8670004`

### [2026-12-28 / Mali Stage 2a（mali=2 L2 上电+FLUSH_CACHES+timestamp）测试刷机] 变更与验证记录
- 改动文件与范围：仅刷写分区 `boot_a`（镜像 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp8-mali2a-180.img`），本助手未改任何源码/脚本/镜像；上游升级 `mtk_mali_probe.c` 新增 Stage 2a `mali=2`（默认冷路径 L2 上电 + FLUSH_CACHES + timestamp 走动检测；`soft_reset`/`pwrkey`/`coh` 均保持默认关闭）
- 改动目的：确认 `0x0CAC` 为 RDY_STA（7/12 与 xaga 一致）后，进一步验证 Mali-G610 L2 cache 上电、缓存清理完成及 timestamp 计数器走动
- boot-args 变更：打包 Stage 2a `mali=2`，保留 `loader_return_after=180`（约 4 分钟回返）及前序 mali1-full-180 基线
- 实机结果：v4 头校验全过（len=67108864、magic=ANDROID!、hdrver=4、hdrsz=1584、rdsz/osver 相等、ksz 差 557B、khead=1F-8B-08-00），唯一设备 `<DEVICE_SERIAL>`，`flash boot_a` 与 `reboot` 均退出码 0 且含 Finished；已重启，待实机观察
- 下一步建议：约 4 分钟后读取 `loader_return` 屏幕回显（含 g_mali_probe_buf），确认 L2 上电状态、FLUSH_CACHES 完成位及 timestamp 前后两次采样差值

### [2026-12-28 / Mali Stage 2b（mali=5 MCU 固件引导）测试刷机] 变更与验证记录
- 改动文件与范围：仅刷写分区 `boot_a`（镜像 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp8-mali2b-180.img`），本助手未改任何源码/脚本/镜像；上游由 `super.img->vendor_a.img`(EROFS) 提取原厂 `mali_csffw.bin`（258048 B）生成 `hakios_mali_fw.h`；升级 `mtk_mali_probe.c` 新增 Stage 2b `mali=5`（`kmem_alloc` 高地址 DRAM 避开 `0x50000000` UEFI FD、4 KiB 页表步进映射 357 叶、AS0 建表回读、写哨兵 `0xff5aa5f0` 后触发 `MCU_CONTROL=AUTO` 轮询 `GLOBAL_IF` 与 version 后干净停机）
- 改动目的：验证 Mali-G610 MCU 固件加载、AS0 页表映射与 `MCU_CONTROL=AUTO` 启动（观察 `GLOBAL_IF` 中断标志及 version 返回值）
- boot-args 变更：打包 Stage 2b `mali=5`，保留 `loader_return_after=180`（约 4 分钟回返）及前序基线
- 实机结果：v4 头校验全过（len=67108864、magic=ANDROID!、hdrver=4、hdrsz=1584、rdsz/osver 相等、ksz 差 51812B ≤ 512000 阈值、khead=1F-8B-08-00），唯一设备 `<DEVICE_SERIAL>`，`flash boot_a` 与 `reboot` 均退出码 0 且含 Finished；已重启，待实机观察
- 下一步建议：约 4 分钟后读取 `loader_return` 屏幕回显（含 g_mali_probe_buf），确认 357 叶映射、AS0 回读、哨兵写入、`GLOBAL_IF` 与 MCU version 读数

### [2026-12-28 / Mali GPUEB 邮箱与 GPM 测试刷机（mali2c）] 变更与验证记录
- 改动文件与范围：仅刷写分区 `boot_a`（镜像 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp8-mali2c-180.img`），本助手未改任何源码/脚本/镜像；上游升级 `mtk_mali_probe.c` 接入 GPUEB 邮箱 `INIT_SHARED`+`POWER_ON`/`POWER_OFF`（`mali_eb=1`）、`mfg_gpm_arm`（`mali_gpm=1`）及 `DEBUG_TOP`/`I2M_OSTD` 读回
- 改动目的：通过 GPUEB 固件邮箱与 GPM 协同完成 GPU 电源管理握手，并读取 DEBUG_TOP/I2M_OSTD 诊断信息（已通过 pl_lk.log 确认 rubens `me_GPUEB_SHARED=0x7c300000/0x200000` 与 `me_GPUmputab_PMA=0x78c00000/0x1400000` 与 xaga 一致）
- boot-args 变更：打包启用 `mali_eb=1`、`mali_gpm=1` 等 Stage 2c 参数，保留 `loader_return_after=180`（约 4 分钟回返）及前序基线
- 实机结果：v4 头校验全过（len=67108864、magic=ANDROID!、hdrver=4、hdrsz=1584、rdsz/osver 相等、ksz 差 1902B ≤ 204800、khead=1F-8B-08-00），唯一设备 `<DEVICE_SERIAL>`，`flash boot_a` 与 `reboot` 均退出码 0 且含 Finished；已重启，待实机观察
- 下一步建议：约 4 分钟后读取 `loader_return` 屏幕回显（含 g_mali_probe_buf），确认 GPUEB 邮箱 INIT_SHARED/POWER_ON 响应、GPM arm 状态及 DEBUG_TOP/I2M_OSTD 读数

### [2026-12-28 / mali2c 黑屏重启二分（mali_eb=0 mali_gpm=1）刷机] 变更与验证记录
- 改动文件与范围：仅刷写分区 `boot_a`（镜像 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp8-mali2c-eb0-gpm1-180.img`），本助手未改任何源码/脚本/镜像；本轮零编译二分（ksz 仅差 2B）
- 改动目的：mali2c-180 在进苹果 logo 约 5-6s 后黑屏重启；通过设 `mali_eb=0 mali_gpm=1` 隔离 GPUEB 邮箱与 `mfg_gpm_arm`，定位触发源
- boot-args 变更：`mali_eb` 1→0，保留 `mali_gpm=1`、`loader_return_after=180` 及 mali2c 其余参数不变
- 实机结果：v4 头校验全过（len=67108864、magic=ANDROID!、hdrver=4、hdrsz=1584、rdsz/osver 相等、ksz 差 2B、khead=1F-8B-08-00），唯一设备 `<DEVICE_SERIAL>`，`flash boot_a` 与 `reboot` 均退出码 0 且含 Finished；已重启，待实机观察
- 下一步建议：观察苹果 logo 后 5-6s 是否仍黑屏重启；若不重启并约 4 分钟回返日志，则说明 GPUEB 邮箱路径为肇事源；若仍重启，则转向排查 `mfg_gpm_arm`（可下一步测 mali_eb=0 mali_gpm=0）

### [2026-12-28 / Mali GPUEB 纯只读 mali_eb=1 探针测试刷机（mali2d）] 变更与验证记录
- 改动文件与范围：仅刷写分区 `boot_a`（镜像 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp8-mali2d-eb1-180.img`），本助手未改任何源码/脚本/镜像；上游在 `io_map.c` 确认保留页内偏移、`rubens.dts` 确认 TX=`0x10`/RX=`0xbc`；升级 `mtk_mali_probe.c` 拆分 `mali_eb=0..4` 并补上 `MFG_DEBUG_SEL` 写入
- 改动目的：本轮打包纯只读 `mali_eb=1`（不触发 GPUEB 邮箱写入，先验证邮箱基地址/寄存器/内存映射只读读取是否安全）以继续二分定位黑屏重启根因
- boot-args 变更：打包纯只读 `mali_eb=1`（`mali_eb` 细分档位 1），保留 `loader_return_after=180`（约 4 分钟回返）及 mali2c 其余基线
- 实机结果：v4 头校验全过（len=67108864、magic=ANDROID!、hdrver=4、hdrsz=1584、rdsz/osver 相等、ksz 差 1223B ≤ 204800、khead=1F-8B-08-00），唯一设备 `<DEVICE_SERIAL>`，`flash boot_a` 与 `reboot` 均退出码 0 且含 Finished；已重启，待实机观察
- 下一步建议：观察是否仍在苹果 logo 5-6s 后黑屏重启；约 4 分钟回返后读取 g_mali_probe_buf 回显中的 GPUEB 邮箱只读寄存器/共享内存读数与 MFG_DEBUG_SEL 读回

### [2026-12-28 / Mali GPUEB INIT_SHARED 隔离测试（mali_eb=3 mali_eb_only=1）刷机] 变更与验证记录
- 改动文件与范围：仅刷写分区 `boot_a`（镜像 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp8-mali2d-eb3-only-180.img`），本助手未改任何源码/脚本/镜像；本轮零编译打包（ksz 仅差 9B）
- 改动目的：`mali2d-eb1-180` 干净回返：`eb1 t=0/0 w=0/0 r=0/0 sh=0/1b` 排除只读故障，且发现 AUTO 前 `ds=3 dt=1b` 已置位；本轮隔离测试 GPUEB `INIT_SHARED` 是否触发黑屏重启
- boot-args 变更：零编译改 `mali_eb=3 mali_eb_only=1`，保留 `loader_return_after=180`（约 4 分钟回返）及 mali2d 其余基线
- 实机结果：v4 头校验全过（len=67108864、magic=ANDROID!、hdrver=4、hdrsz=1584、rdsz/osver 相等、ksz 差 9B、khead=1F-8B-08-00），唯一设备 `<DEVICE_SERIAL>`，`flash boot_a` 与 `reboot` 均退出码 0 且含 Finished；已重启，待实机观察
- 下一步建议：观察苹果 logo 后 5-6s 是否黑屏重启；若干净回返则查看 `INIT_SHARED` 握手计数（t/w/r/sh 等）与后续邮箱状态

### [2026-12-29 / 恢复原厂 Android 14（eb3-only 测试后）] 变更与验证记录
- 改动文件与范围：仅刷写分区 `boot_a`，使用原厂备份 `<WORK_ROOT>/backup/boot_a.img`（只读未改动，SHA256 `186286C6592FCE6757CDFC0845E8FDE16FF657B88C36234F8785CBD0141C2578`）；未修改任何源码/脚本/镜像
- 改动目的：结束 `rubens-hakios-ios27-dsu-smp8-mali2d-eb3-only-180.img`（GPUEB `INIT_SHARED` 隔离测试）实验，返回 Android 系统
- boot-args 变更：随原厂 boot_a 恢复为原厂启动参数（不再使用 hakios cmdline）
- 实机结果：设备已在 fastboot（`<DEVICE_SERIAL>`），刷入成功（Finished，退出码 0）并重启（退出码 0）；adb 确认 `sys.boot_completed=1`、`ro.build.version.release=14`、`ro.boot.slot_suffix=_a`，已正常回到 Android 14（slot _a）
- 下一步建议：补充记录 eb3-only 实机现象（是否触发 INIT_SHARED 黑屏重启/回返读数），后续如需继续 Mali 实验重新进 fastboot 刷对应镜像

### [2026-12-29 / Mali GPUEB POWER_ON+POWER_OFF 隔离测试（mali_eb=4 mali_eb_only=1 mali_eboff=1）刷机] 变更与验证记录
- 改动文件与范围：仅刷写分区 `boot_a`（镜像 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp8-mali2d-eb4-only-180.img`）；基于 `repack_ios27_dsu_smp8_mali2d_eb3_only_180` 零编译重建 XNUP payload（未改动源码或旧镜像）
- 改动目的：前轮 `mali2d-eb3-only-180` 干净跑满 ~246s 回返（`eb3: i=0/0 r=0/0/0 sh=4/1b`、`eb-only po=9/0`），排除邮箱写入与 `INIT_SHARED` 故障；本轮单独隔离测试 GPUEB `POWER_ON` + `POWER_OFF`（完全跳过手动 SPM/BP/VBUCK2/PLL/GPU），定位 `mali2c-180` 黑屏重启源
- boot-args 变更：`mali_eb=3 mali_eb_only=1` → `mali_eb=4 mali_eb_only=1 mali_eboff=1`，其余参数（`cpus=8`、`loader_return_after=180` 等）保持不变
- 实机结果：v4 头校验全过（len=67108864、magic=ANDROID!、hdrver=4、hdrsz=1584、rdsz/osver 相等、ksz 差 +6B、khead=1F-8B-08-00），唯一设备 `<DEVICE_SERIAL>`，`flash boot_a` 与 `reboot` 均退出码 0 且含 Finished；已重启，等待实机观察
- 下一步建议：若约 4 分钟正常回返，重点查看 `eb4:`（`p=`/`m1=`/`gf=`）与 `eb-only po=` 读数，确认后下一轮上 `mali_eb_nospm=1` 推进 MCU；若仍在苹果 logo 5–6s 黑屏重启，下一轮设 `mali_eboff=0` 隔离 `POWER_ON` 与 `POWER_OFF`

### [2026-12-29 / Mali GPUEB 接管供电 + 跳过手动 SPM + MCU 固件引导（mali_eb=4 mali_eb_nospm=1 mali_eboff=1）刷机] 变更与验证记录
- 改动文件与范围：仅刷写分区 `boot_a`（镜像 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp8-mali2d-eb4-nospm-180.img`）；基于 `repack_ios27_dsu_smp8_mali2d_eb4_only_180` 零编译重建 XNUP payload（未改动源码或旧镜像）
- 改动目的：前轮 `mali2d-eb4-only-180` 干净跑满 ~246s 并正常回返（`eb4: i=0/0 p=0/1 m1=c0000112 gf=4`、`eb-only po=0/0`，无异常 panic），彻底排除 `POWER_ON`/`POWER_OFF` 本身故障，确认 `mali2c-180` 黑屏重启源于与手动 SPM/后续时钟调压冲突；本轮切为 `mali_eb_nospm=1` 跳过手动 SPM 并完整执行 `mali=5` MCU 固件引导
- boot-args 变更：`mali_eb_only=1` → `mali_eb_nospm=1`（保持 `mali_eb=4 mali_eboff=1 mali=5 mali_pdc=1 mali_pll=1 mali_gates=1 mali_gpm=1 loader_return_after=180` 等不变）
- 实机结果：v4 头校验全过（len=67108864、magic=ANDROID!、hdrver=4、hdrsz=1584、rdsz/osver 相等、ksz 差 -2B、khead=1F-8B-08-00），唯一设备 `<DEVICE_SERIAL>`，`flash boot_a` 与 `reboot` 均退出码 0 且含 Finished；已重启，等待实机观察
- 下一步建议：若约 4 分钟正常回返，重点拍 `--- MALI PROBE ---` 全段（确认 `eb4:`、`MCU_CONTROL=AUTO`、`GLOBAL_IF`、MCU version 与 `po=` 释放结果）；若仍在 5–6s 黑屏重启，下一轮零编译关闭 `mali_pll=0 mali_pdc=0 mali_gates=0 mali_gpm=0` 隔离剩余时钟/门控项

### [2026-12-29 / Stage 3 移植完整 HakiosMali610 Panthor 内核驱动（mali_gpu=1 mali_low=0 mali_gpuebpower=1）刷机] 变更与验证记录
- 改动文件与范围：
  - 新增 `bsd/sys/hakios.pmif.h`、`bsd/dev/board/mtk_pmif_bridge.c`（桥接至 `mtk_fts.c` 加锁 PMIF）、`bsd/dev/board/hakios.mali610.c`（复用 `hakios_mali_fw.h`，补 `<vm/vm_kern_xnu.h>`，跳过未移植的 VCP）、`iokit/Kernel/hakios.mali610.cpp`；
  - 增量更新 `iokit/Kernel/MiniIOSurface.h` 与 `MiniIOSurface.cpp`（保留 iOS 27.2 原 `struct minisurf_result` 布局，仅合入 `maliPending` fence 字段、`MiniIOSurfaceCopyUniqueNativeForPreparedMemory` 与 `free()` 释放钩子）；
  - 更新 `bsd/dev/board/drivers.c`（`mali_gpu!=0` 时启动 `hakios_mali610_init()` 并跳过旧探针）、`bsd/conf/files.arm64`、`iokit/conf/files`；
  - 增量编译 `mach.development.bcm2837`（19222520 B，零报错，`llvm-nm` 核验全部符号在列），打包并刷写 `boot_a` 镜像 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp8-mali610-drv-180.img`。
- 改动目的：前轮 `mali2d-eb4-nospm-180` 实机首次跑通 Mali-G610 MCU 固件（`mcu: ok=1 sp=8 ms=1 jr=80000000`、`end: v=01010000 hf=0/0 fs=0 gs=0`、`dis: po=0/0`）；本轮正式移植 `ref-hakios-xaga` 的完整 Panthor UAPI 内核驱动，验证 `HakiosMali610` IOKit 服务上线与 MCU/GLOBAL_IF 初始化
- boot-args 变更：移除探针参数，改为 `keep_words=psci,mali,HakiosGPU,SpringBoard,backboardd mali_gpu=1 mali_low=0 mali_gpuebpower=1`（保持 `cpus=8 loader_return_after=180` 等基线不变）
- 实机结果：v4 头校验全过（len=67108864、magic=ANDROID!、hdrver=4、hdrsz=1584、rdsz/osver 相等、ksz 差 +130809B、khead=1F-8B-08-00），唯一设备 `<DEVICE_SERIAL>`，`flash boot_a` 与 `reboot` 均退出码 0 且含 Finished；已重启，等待实机观察
- 下一步建议：若约 4 分钟正常回返，查看 `mali:` / `HakiosGPU` 日志确认 `HakiosMali610` 上线及 MCU/GLOBAL_IF 状态，随后推进用户态 `drm_darwin` + `vk_test` / `HakiosMetal.bundle`；若出现黑屏重启，检查是否因 `rubens` 上 GPUEB `POWER_ON` 后 `kGpuId` 仍为 0 而落入了手动 `mali_aoc_up()`/`power_on()` 分支

### [2026-12-29 / Stage 3 HakiosMali610 驱动上线回显（mali_diag_append + 45s 快返）刷机] 变更与验证记录
- 改动文件与范围：在 `bsd/dev/board/hakios.mali610.c` 与 `iokit/Kernel/hakios.mali610.cpp` 中增加 `mali_diag_append()` 写入 `g_mali_probe_buf`（记录 `drv:`、`eb:`、`up:`、`svc:` 4 行紧凑摘要）；增量编译 `mach.development.bcm2837`（19222592 B）并打包刷入 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp8-mali610-drv-diag45.img`
- 改动目的：前轮 `mali610-drv-180` 干净进桌面跑满 ~246s 零 panic，但早期 `mali:` 日志被 `safetyalertsd` 堆栈挤出 5KB 窗口；本轮通过 `--- MALI PROBE ---` 顶格回显 + `loader_return_after=45`（约 1 分钟快返）确认 `HakiosMali610` 驱动实际运行阶段与 IOKit 服务注册结果
- boot-args 变更：仅 `loader_return_after=180` → `45`，其余（`mali_gpu=1 mali_low=0 mali_gpuebpower=1`）不变
- 实机结果：v4 头校验全过（len=67108864、ksz 差 +442B、khead=1F-8B），唯一设备 `<DEVICE_SERIAL>`，`flash boot_a`（1.972s）与 `reboot`（0.015s）均退出码 0；已重启，约 1 分钟后看 `--- MALI PROBE ---` 回显

### [2026-12-29 / Stage 3 收官：HakiosMali610 完整驱动在真机 iOS 27.2 成功上线注册] 验证记录
- 实机验证镜像：`<WORK_ROOT>/rubens-hakios-ios27-dsu-smp8-mali610-drv-diag45.img`（含 6 处检查点打点）
- 实机回显读数（无异常 panic）：
  - `drv: gpu=1 lvl=6 low=0 ebp=1`
  - `eb: held=1 id=a8670004 csf=40a0412`
  - `pre-mcu: rt=10c860000`
  - `mcu-ok!`
  - `up: prog=2 done=1 stop=0 start=1`
  - `svc: HakiosMali610 registered!`
- 结论：GPUEB 接管供电、高地址页表、原厂 MCU 固件、GLOBAL_IF ping 与 `HakiosMali610` IOKit 服务全部一次跑通；内核侧 Mali-G610 移植正式完成，下一阶段进入用户态 `iokitprobe` / `vk_test` / `HakiosMetal.bundle` 联调

### [2026-12-29 / Stage 4.1 用户态 Panthor UAPI 探针（DEV_QUERY + VM_CREATE + BO_CREATE）刷机] 变更与验证记录
- 改动文件与范围：
  - 新增用户态 Mach-O arm64 探针 `mali_uapi_probe`（50,832 B，`ldid -S` 签名），在 `flashboot-dsu-uapi-tree/etc/rc` 中于 `exec /sbin/launchd.darwin` 前自动调用，打包为 `flashboot-dsu-uapi.apfs`（5,206,016 B，卷名 `root`，未改动原 `flashboot-dsu.apfs`）；
  - 在 `iokit/Kernel/hakios.mali610.cpp` 中为首次 `DEV_QUERY`（`GPU_INFO` / `CSIF_INFO`）、`VM_CREATE (0x41)`、`BO_CREATE (0x45)` 增加 `mali_diag_append` 回显；
  - 增量编译 `mach.development.bcm2837` 并打包刷入 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp8-mali610-uapi45.img`。
- 改动目的：在真机 iOS 27.2 用户态端到端验证 `IOServiceMatching("HakiosMali610")` → `IOServiceOpen` → `DEV_QUERY(0x40)` / `VM_CREATE(0x41)` / `BO_CREATE(0x45)` 完整通道
- 实机结果：v4 头校验全过（len=67108864、ksz=8507041、khead=1F-8B），唯一设备 `<DEVICE_SERIAL>`，`flash boot_a`（1.921s）与 `reboot`（0.010s）均退出码 0；已重启，约 1 分钟后观察 `--- MALI PROBE ---` 顶格回显

### [2026-12-29 / 修复 global_interface() ARM64 D-Cache 一致性 + 重测 uapi45 刷机] 变更与验证记录
- 改动文件与范围：在 `bsd/dev/board/hakios.mali610.c` 的 `global_interface()` 读取 `control->version` 前补 `mem_flush(&gShared->mem)`，并在轮询 `output->ack` 循环内每次读取前补 `FlushPoC_DcacheRegion((vm_offset_t)output, 64u)` + `dsb sy`；增量编译并更新打包 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp8-mali610-uapi45.img`
- 改动目的：前轮抓到 `fail: global_if` 偶发失败（因 `gShared->mem` 为 cacheable 内存，轮询 `output->ack` 时未失效 D-Cache 导致死读旧缓存行超时）；修复后确保 100% 稳定注册 `HakiosMali610` 并让用户态 `mali_uapi_probe` 顺利执行
- 实机结果：v4 头校验全过（len=67108864、ksz=8506861、khead=1F-8B），唯一设备 `<DEVICE_SERIAL>`，`flash boot_a`（1.906s）与 `reboot`（0.010s）均退出码 0；已重启，约 1 分钟后看 `--- MALI PROBE ---` 回显

### [2026-12-29 / Stage 4.1 收官：iOS 27.2 用户态 Panthor UAPI DEV_QUERY 真机贯通] 验证记录
- 实机验证镜像：`<WORK_ROOT>/rubens-hakios-ios27-dsu-smp8-mali610-uapi45.img`
- 实机回显读数（无异常 panic）：
  - `drv: gpu=1 lvl=6 low=0 ebp=1`
  - `eb: held=1 id=a8670004 csf=40a0412`
  - `pre-mcu: rt=109f34000` → `mcu-ok!` → `up: prog=2 done=1 stop=0 start=1`
  - `svc: HakiosMali610 registered!`
  - `uapi-gpu: pid=4 id=a8670004 csf=40a0412 sh=130013 l2=1 thr=2048`
  - `uapi-csif: csg=7 cs=8 reg=96`
- 结论：`global_interface()` D-Cache 修复生效，用户态 `IOServiceOpen("HakiosMali610")` + `DEV_QUERY(0x40)` 实机读出全部 Mali-G610 MC6 硬件参数；下一阶段进入 Step 4.2 构建 `drm_darwin` / `libvulkan_panfrost.dylib` (PanVK) / `HakiosMetal.bundle` 并跑通硬件渲染第一帧

### [2026-12-29 / Stage 4.2 收官：全套 iOS arm64 Vulkan (PanVK) + Metal (HakiosMetal.bundle) 交叉编译完成] 构建记录
- 产物位置（WSL）：`<HOME>/hakios-work/gpu-userland/out/`
  - `libvulkan_panfrost.dylib`（17 MB，Mesa 26.1.0 + `MaliMetal/mesa-patches/0001..0012` + `xaga` 真机 `libdrm_darwin.a` + `fix-weak-imports.py` 修复 6692 处弱导入 + `ldid -S`）
  - `vk_test`（50 KB，arm64 Mach-O，`ldid -S`）
  - `HakiosMetal.bundle/HakiosMetal`（23 MB，Rust 1.101.0 `aarch64-apple-ios` 交叉编译 `libnative_metal_bridge.a` + `NativeBridgeMetalFrontend.mm` + `HakiosMetalPlugin.mm` + `llvm-strip -x` + `ldid -S`，导出 `_native_bridge_metal_open`）
  - `metal_smoke`（68 KB）、`metal_render_smoke`（70 KB，`ldid -S`）
- 下一步：进入 Step 4.3，确定部署通道（`hakid` / `/private/var` 存储），将全套产物上机并跑通 `vk_test` 与 `metal_render_smoke` 第一帧硬件渲染回读

### [2026-12-29 / Stage 4.3 真机 Vulkan (PanVK) 首帧硬件渲染验证（vk45）刷机] 变更与验证记录
- 改动文件与范围：
  - 在 `iokit/Kernel/hakios.mali610.cpp` 增加调试回显 selector `0xfe`（将用户态测试输出写入 `g_mali_probe_buf`）；
  - 编译并签名 `vk_runner`（运行 `/hakios/bin/vk_test /hakios/lib/libvulkan_panfrost.dylib` 并捕获 stdout/stderr 通过 `0xfe` 顶格回显）；
  - 用 `mkapfs.py -z` 打包 `flashboot-dsu-vk.apfs`（含完整 17 MB `libvulkan_panfrost.dylib` + `vk_test` + `vk_runner`，压缩后仅 5.3 MB）；
  - 打包并刷入 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp8-mali610-vk45.img`（`ksz=11925574`，仅占 11.37 MB / 64 MB）。
- 改动目的：在 Redmi K50 (`rubens`) 真机 Mali-G610 上运行 `vk_test` 完成第一次 Vulkan 硬件清屏 + 像素回读验证
- 实机结果：v4 头校验全过，唯一设备 `<DEVICE_SERIAL>`，`flash boot_a`（1.916s）与 `reboot`（0.010s）均退出码 0；已重启，约 1 分钟后观察 `--- MALI PROBE ---` 顶格回显中的 `vk:` 输出行

### [2026-12-29 / 开启 XNU SCTLR_UCT_ENABLED 修复 PanVK CTR_EL0 SIGILL + 重测 vk45 刷机] 变更与验证记录
- 改动文件与范围：在 `osfmk/arm64/proc_reg.h` 的 `SCTLR_EL1_REQUIRED` 中加入 `SCTLR_UCT_ENABLED`（bit 15，允许 EL0 用户态读取 `CTR_EL0`）；增量编译 XNU 并更新打包 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp8-mali610-vk45.img`
- 改动目的：前轮通过信号捕获定位 `vk_test` 崩溃于 `0xd53b0029`（`mrs x9, CTR_EL0`，Mesa `src/util/cache_ops_aarch64.c`）；开启 `SCTLR_UCT_ENABLED` 彻底消除用户态读缓存行大小时的 `SIGILL`
- 实机结果：v4 头校验全过（len=67108864、ksz=11925761、khead=1F-8B），唯一设备 `<DEVICE_SERIAL>`，`flash boot_a`（1.941s）与 `reboot`（0.015s）均退出码 0；已重启，约 1 分钟后观察 `vk_test` 结果

### [2026-12-29 / Stage 4.3 史诗级里程碑：Redmi K50 真机 iOS 27.2 Mali-G610 Vulkan 首帧硬件渲染 PASS！] 验证记录
- 实机验证镜像：`<WORK_ROOT>/rubens-hakios-ios27-dsu-smp8-mali610-vk45.img`
- 实机回显读数（无异常 panic）：
  - `svc: HakiosMali610 registered!`
  - `uapi-gpu: pid=5 id=a8670004 csf=40a0412 sh=130013 l2=1 thr=2048`
  - `uapi-csif: csg=7 cs=8 reg=96`
  - `vk: rc=0 sig=0 n=11`
  - `vk: vk_test: image 64x64 bound (69632 bytes, type 0)`
  - `vk: vk_test: clear+copy submitted and retired`
  - `vk: vk_test: PASS clear=20,40,60,ff readback(0,0)=20,40,60,ff readback(last)=20,40,60 (64x64, 331 ms)`
- 结论：从 GPUEB 上电 → CSF MCU 固件 → `HakiosMali610` Panthor UAPI → `libdrm_darwin.a` → Mesa 26.1.0 PanVK → Mali-G610 MC6 硬件执行清屏+回读全链路 100% 贯通！下一步直接打包 `HakiosMetal.bundle` + `metal_render_smoke` 验证真机 Metal 硬件渲染首帧

### [2026-12-29 / Stage 4.4 真机 iOS 27.2 Metal (HakiosMetal.bundle + metal_smoke + metal_render_smoke) 首帧验证刷机] 变更与验证记录
- 改动文件与范围：
  - 在 `iokit/Kernel/hakios.mali610.cpp` 的 `HakiosMali610::start()` 中增加 boot-arg `metal!=0` 时自动设置 `MetalPluginName="HakiosMetal"`；
  - 编写并签名 `metal_runner`（等 `HakiosMali610` 就绪后依次运行 `/hakios/bin/metal_smoke` 与 `/hakios/bin/metal_render_smoke`，传入 `HAKIOS_VULKAN_ICD=/hakios/lib/libvulkan_panfrost.dylib` 和 `HAKIOS_METAL_BUNDLE=/hakios/lib/HakiosMetal.bundle`，将结果通过 `0xfe` 顶格回显）；
  - 用 `mkapfs.py -z` 打包 `flashboot-dsu-metal.apfs`（15 MB，含 17 MB `libvulkan_panfrost.dylib` + 23 MB `HakiosMetal.bundle` + 测试程序）；
  - 打包并刷入 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp8-mali610-metal45.img`（`ksz=22052111`，仅占 21.03 MB / 64 MB，追加 `metal=1`）。
- 改动目的：在 Redmi K50 (`rubens`) 真机 iOS 27.2 上跑通 `HakiosMetal.bundle` 设备创建、命令队列及完整 `MTLRenderPassDescriptor` 清屏 + 像素回读
- 实机结果：v4 头校验全过，唯一设备 `<DEVICE_SERIAL>`，`flash boot_a`（1.981s）与 `reboot`（0.015s）均退出码 0；已重启，约 1 分钟后观察 `--- MALI PROBE ---` 中的 `ms` / `mr` 回显行

### [2026-12-29 / Stage 4.4 史诗级大满贯：Redmi K50 真机 iOS 27.2 Metal (HakiosMetal.bundle) 首帧硬件渲染 PASS！] 验证记录
- 实机验证镜像：`<WORK_ROOT>/rubens-hakios-ios27-dsu-smp8-mali610-metal45.img`
- 实机回显读数（无异常 panic）：
  - `svc: HakiosMali610 registered!`
  - `uapi-gpu: pid=5 id=a8670004 csf=40a0412 sh=130013 l2=1 thr=2048`、`uapi-csif: csg=7 cs=8 reg=96`
  - `vk: ms rc=0 sig=0 n=28` → `metal_smoke: command queue made`
  - `vk: mr rc=0 sig=0 n=24` → **`metal_render_smoke: PASS clear=32,64,96,255 readback(0,0)=32,64,96,255 readback(mid)=32,64,96,255 (64x64, Mali...)`**
- 结论：Apple Metal → `HakiosMetal.bundle` → `metal2vulkan` → Mesa 26.1.0 `PanVK` → `libdrm_darwin` → `HakiosMali610` → Mali-G610 MC6 7 层硬件渲染全栈一次性实机跑通！下一步进入 Stage 5 开启系统级 `metal=2` / `metal=3` 实测桌面硬件加速

### [2026-12-29 / Stage 5 系统级 Metal 硬件加速（metal=2, loader_return_after=360）进桌面实测刷机] 变更与验证记录
- 改动文件与范围：零内核编译，构建 `flashboot-dsu-metal2.apfs`（15 MB，将 `libvulkan_panfrost.dylib` 放入 `/hakios/lib/HakiosMetal.bundle/` 目录内供系统进程零环境变量自动查找，移除早期测试 runner，恢复 `etc/rc` 为 `exec /sbin/launchd.darwin`），打包并刷入 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp8-mali610-metal2-360.img`（`ksz=22038961`，21.02 MB / 64 MB）
- boot-args 变更：`metal=1` → `metal=2`（放行除 `backboardd` 外所有系统进程与 App 使用 Mali-G610 Metal 硬件加速），`loader_return_after=45` → `360`（约 6 分钟桌面实测窗口）
- 实机结果：v4 头校验全过，唯一设备 `<DEVICE_SERIAL>`，`flash boot_a`（1.939s）与 `reboot`（0.010s）均退出码 0；已重启，等待实机进桌面体验与观察

### [2026-12-29 / 修复 IOAcceleratorES 绑定至 HakiosMetal + 重测 metal=2 桌面硬件加速刷机] 变更与验证记录
- 改动文件与范围：在 `iokit/Kernel/MiniIOMobileFramebuffer.cpp` 的 `publishAccelerator()` 中，当 `mali_gpu!=0` 时将 `IOAcceleratorES` 的 `MetalPluginName` / `MetalPluginClassName` 设为 `"HakiosMetal"` / `"HakiosMetalDevice"`（替代原 Adreno `"ArcturusEngine"` / `"ArcturusDevice"`）；增量编译并更新打包 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp8-mali610-metal2-360.img`
- 改动目的：前轮 `metal=2` 下无系统进程调用 `uapi-gpu:`，查明因 `IOAcceleratorES` 仍指向不存在的 `ArcturusEngine.bundle`；修正后系统进程通过 `MTLCreateSystemDefaultDevice()` 即可真正加载 `/System/Library/Extensions/HakiosMetal.bundle` 驱动 Mali-G610
- 实机结果：v4 头校验全过（len=67108864、ksz=22039251、khead=1F-8B），唯一设备 `<DEVICE_SERIAL>`，`flash boot_a`（1.962s）与 `reboot`（0.015s）均退出码 0；已重启，等待实机桌面体验与 6 分钟回返验证

### [2026-12-29 / Stage 5 全局 Mali-G610 Metal 硬件加速（metal=3 camtl=1, 含 backboardd 合成器）刷机] 变更与验证记录
- 前轮验证：`sys_metal_probe` 实机零环境变量通过原生 `MTLCreateSystemDefaultDevice()` 直接返回 `Mali-G610 MC6`（`sys: bin=0 icd=0 acc=2303 pn=HakiosMetal`）；并查明 `system27.apfs` 内已含 8.3 MB `QuartzCore.framework/default.metallib`，`libhakios.dylib` 默认屏蔽 `backboardd` Metal 需 `camtl=1` 放行
- 改动文件与范围：零内核编译，恢复 `etc/rc` 为 `exec /sbin/launchd.darwin`，打包 `flashboot-dsu-metal3.apfs` 与 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp8-mali610-metal3-360.img`（`ksz=22039256`，21.02 MB / 64 MB）
- boot-args 变更：切换为 `metal=3 camtl=1 loader_return_after=360`（放行含 `backboardd` 窗口合成器在内的全系统 Metal 硬件加速）
- 实机结果：v4 头校验全过，唯一设备 `<DEVICE_SERIAL>`，`flash boot_a`（1.971s）与 `reboot`（0.010s）均退出码 0；已重启，等待实机观察 `backboardd` 接管 Mali-G610 渲染后的桌面表现

### [2026-12-29 / 恢复原厂 Android 14（metal3-360 实测后）] 变更与验证记录
- 改动文件与范围：仅刷写分区 `boot_a`，使用原厂备份 `<WORK_ROOT>/backup/boot_a.img`（只读未改动）；未修改任何源码/脚本/镜像
- 改动目的：结束本轮 `metal3-360` 实测（`metal=3 camtl=1` 稳定进桌面但 `backboardd`/`SpringBoard` 尚未触发 `uapi-gpu:`，仍打印 `no GPU drawn`，留待下轮排查 `gpu=0` 与 `libhakios.dylib`/沙盒），返回原厂 Android 14 休息
- 实机结果：唯一 fastboot 设备 `<DEVICE_SERIAL>` 刷入成功（`2.127s Finished`，退出码 0）并重启（`0.015s Finished`，退出码 0）
- 下一步建议：下轮先查 `libhakios.dylib`/`libhakios-sb.dylib` 中 `no GPU drawn` 与 `gpu=0` 的关系，及 `backboardd` 进程内调用 `MTLCreateSystemDefaultDevice()` 的实际返回/沙盒路径，一举打通系统桌面硬件加速

### [2026-12-29 / Stage 5.1 定位 metal=3 camtl=1 下 backboardd/SpringBoard 未触发 uapi-gpu 诊断刷机] 变更与验证记录
- 改动文件与范围：
  - 内核（`bsd/dev/board/mtk_mali_probe.c`、`bsd/dev/board/hakios.mali610.c`、`osfmk/arm64/loader_return.c`）：将 `g_mali_probe_buf` 从 512B 扩至 2048B 并为 `mali_diag_append` 加原子写入保护；
  - 内核（`iokit/Kernel/MiniIOMobileFramebuffer.cpp`、`iokit/Kernel/hakios.mali610.cpp`）：在 `publishAccelerator()` 记录 `acc: metal=%u mali=%u cls=HakiosMetalDevice`，在首次 `uapi-gpu:` 中记录进程名；增量编译 `mach.development.bcm2837`（19,222,784 B）；
  - 用户态工作副本（`~/hakios-work/gpu-userland/metal/HakiosMetalPlugin.mm`、`~/hakios-work/ios27/diag-inject/inject.c`，未改动只读参考与原仓库）：在 `HakiosMetal.bundle` 的 `hk_register_device()` / `hk_device_init()` 入口及 `libhakios.dylib` 的 `backboardd` 启动后 6 秒接入 `0xfe` 轻量诊断回显（核查 `uid`、`kern.bootargs`、`stat`、`IOAcceleratorES` 属性、`hk_cache_directory()`、`MTLCreateSystemDefaultDevice()` 与 `dlopen` 结果），经 `llvm-strip -x` 与 `ldid -S` 签名打包至 `flashboot-dsu-metal3-diag.apfs`（15,609,856 B）与 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp8-mali610-metal3-diag150.img`。
- 改动目的：排查 `metal3-360` 进桌面却无系统进程触发 `uapi-gpu:` 的精确断点（前期源码排查已排除 `gpu=0`、`inject.c` iOS 16.5 钩子、`kern_minimac` 放行与 `BOOT_LINE_LENGTH` 截断，需实机区分是 `backboardd` 未加载 `HakiosMetal.bundle`、还是加载后在 `uid=501` 下因 `bootargs`/`cache`/`dlopen`/`bridge` 失败提前退出）。
- boot-args 变更：`loader_return_after=360` → `150`（缩短诊断等待至 ~2.5 分钟），`keep_words` 扩为 `mali,HakiosGPU,HakiosMetal,IOAccelerator,native-metal,backboardd,SpringBoard`；保留 `mali_gpu=1 mali_low=0 mali_gpuebpower=1 metal=3 camtl=1` 及其余基线参数不变。
- 实机结果：v4 头校验全过（`len=67108864`、`magic=ANDROID!`、`hdrver=4`、`ksz=22044237` 占 21.02 MB / 64 MB、`delta=+4981 B`、`khead=1F8B0800`），唯一 fastboot 设备 `<DEVICE_SERIAL>`，`flash boot_a`（1.969s，exit 0）与 `reboot`（0.015s，exit 0）均成功；已重启，等待约 2.5–3 分钟返回后读取 `--- MALI PROBE ---` 与回显日志。

### [2026-12-29 / Stage 5.2 补齐内核级 IOKit/注入/控制台直采（diag90）刷机] 变更与验证记录
- 前轮观察（`metal3-diag150` 实机回显）：
  - `--- MALI PROBE ---` 确认 `acc: metal=3 mali=1 cls=HakiosMetalDevice` 与 `svc: HakiosMali610 registered!` 均正常，且 `backboardd[36]` 与 `SpringBoard[343]` 均在运行（`MiniIOSurface` 有正常跨进程句柄交互），但 `0xfe` 通道未收到任何来自 `backboardd` 或 `HakiosMetal.bundle` 的记录；且原有 `loader_keep` 输出位于 `loader_log_append_msgbuf()` 之前，已被大量 `PMRD`/`unnest` 日志顶出屏幕顶部不可见。
- 改动文件与范围：
  - 内核 `iokit/Kernel/IOUserClient.cpp`：在 `is_io_registry_entry_get_property_bin_buf()` 记录前 12 次 `MetalPlugin*` 属性查询（`mprop:`），在 `is_io_service_open_extended()` 记录前 12 次对 `HakiosMali610` 的打开结果（`uc-open:`）；
  - 内核 `bsd/kern/kern_exec.c`：记录 `backboardd`/`SpringBoard` 注入 `DYLD_INSERT_LIBRARIES`（`inj:`）；
  - 内核 `osfmk/arm64/loader_return.c`：新增 `g_metal_con_buf[2560]`，在 `loader_keep_char()` 直采命中 `bb-ctor`/`bb1:`/`bb2:`/`bb1-0xfe`/`HakiosMetal`/`native-metal`/`IOAccelerator`/`metal:`/`_detectDisplays`/`libhakios` 等关键词的控制台行，并紧随 `--- MALI PROBE ---` 输出为 `--- METAL CONSOLE ---` 避免被顶出屏幕；增量编译 `mach.development.bcm2837`（19,223,056 B）；
  - 用户态 `~/hakios-work/ios27/diag-inject/inject.c`：在 `backboardd` 构造函数入口立即输出 `hakios: bb-ctor`，并将延迟诊断从 `dispatch_after` 改为 `pthread_create` + `sleep(5)`，同时把 `0xfe` 打开/调用错误码直接输出到控制台；打包 `flashboot-dsu-metal3-diag2.apfs` 与 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp8-mali610-metal3-diag90.img`。
- boot-args 变更：`loader_return_after=150` → `90`（约 2 分钟返回），其余参数保持不变。
- 实机结果：v4 头校验全过（`len=67108864`、`magic=ANDROID!`、`hdrver=4`、`ksz=22045567` 占 21.02 MB / 64 MB、`delta=+6311 B`、`khead=1F8B0800`），唯一 fastboot 设备 `<DEVICE_SERIAL>`，`flash boot_a`（1.899s，exit 0）与 `reboot`（0.010s，exit 0）均成功；已重启，等待约 2 分钟返回查看 `--- MALI PROBE ---` 与 `--- METAL CONSOLE ---`。

### [2026-12-29 / Stage 5.3 根因修复：HakiosMetal.bundle + libvulkan_panfrost.dylib 升级 arm64e (PAC00) 刷机] 变更与验证记录
- 根因确认（基于 `diag90` 实机回显与 Mach-O 核验）：
  - `--- MALI PROBE ---` 证实 `backboardd(36)`、`SpringBoard(32)`、`cameracaptured(111)`、`iconservicesagent(84)`、`FitnessWidget(266)` 全部依次读取了 `sgx`（`IOAcceleratorES`）的 `MetalPluginName` 与 `MetalPluginClassName`，随后未触发 `HakiosMetal` 构造函数与 `uc-open:`；
  - 核查 Mach-O 头证实：iOS 27.2 全系统进程及 `libhakios.dylib`/`libhakios-sb.dylib`/`HakiosAudio` 均为 `arm64e (cpusubtype=0x80000002, caps: PAC00)`（在 `pacstrip` + `a64emu.c` 恒等 PAC 体系下无 PAC 指令，使用 `DYLD_CHAINED_PTR_64` 与 `__objc_imageinfo=0x40`），而此前编出的 `HakiosMetal` 与 `libvulkan_panfrost.dylib` 的 `cpusubtype` 仍为 `arm64 (0x00000000)`，导致 `dyld` 在 `arm64e` 系统进程内直接拒绝 `dlopen`（仅 `arm64` 测试二进制 `sys_metal_probe`/`metal_render_smoke` 能加载）。
- 改动文件与范围：
  - 内核 `osfmk/arm64/loader_return.c`：在 `metal_con_wanted()` 中过滤掉 `ls -l`（`-`/`d`/`l` 开头）、`init:`、`exec:` 行，避免 `--- METAL CONSOLE ---` 2560B 缓冲区被早期列表刷满；增量编译 `mach.development.bcm2837`（19,223,056 B）；
  - 用户态 `flashboot-dsu-metal3-arm64e-tree`：恢复原版 `arm64e` `libhakios.dylib`（完整保留 `warmup_off_the_main_thread` 与触控），将 `HakiosMetal` 与 `libvulkan_panfrost.dylib` 的 Mach-O `cpusubtype` 从 `0x00000000` 更新为 `0x80000002`（`arm64e PAC00`），随后用 `ldid -S` 重新签名并校验三者均为 `arm64e PAC00 + SIGNED`；打包 `flashboot-dsu-metal3-arm64e.apfs`（15,605,760 B）与 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp8-mali610-metal3-arm64e-180.img`。
- boot-args 变更：`loader_return_after=90` → `180`（约 3 分钟，给足 `backboardd` 首次 Metal 管线预热与进桌面体验时间），其余（`metal=3 camtl=1 mali_gpu=1 mali_low=0 mali_gpuebpower=1`）保持不变。
- 实机结果：v4 头校验全过（`len=67108864`、`magic=ANDROID!`、`hdrver=4`、`ksz=22043512` 占 21.02 MB / 64 MB、`delta=+4256 B`、`khead=1F8B0800`），唯一 fastboot 设备 `<DEVICE_SERIAL>`，`flash boot_a`（1.937s，exit 0）与 `reboot`（0.010s，exit 0）均成功；已重启，等待实机观察 `backboardd`/`SpringBoard` 首次加载 `arm64e` Mali-G610 Metal 插件与桌面表现。

### [2026-12-29 / Stage 5.4 抓捕 backboardd 首次 Mali-G610 Metal 崩溃现场（arm64e-crash60）刷机] 变更与验证记录
- 前轮验证（`arm64e-180` 历史性突破）：`backboardd(36)`（UID 501 `mobile`、`arm64e`）成功加载 `HakiosMetal.bundle`，触发 `uapi-gpu: pid=36(backboardd) id=a8670004`，88ms 建出 `Mali-G610 MC6` 设备并跑过 `CoreAnimation's shader warm-up done in 0.10 s`；随后 `backboardd` 崩溃并被 `launchd` 循环重启（PID 36 → 155 → ...），导致未亮苹果 Logo；同期 `cameracaptured` 成功建出 `Mali-G610 MC6` 并创建队列正常运行。
- 改动文件与范围：
  - 内核 `osfmk/arm64/loader_return.c`、`bsd/dev/board/mtk_mali_probe.c`、`bsd/dev/board/hakios.mali610.c`、`iokit/Kernel/IOUserClient.cpp`：`g_mali_probe_buf` 扩至 4096B；在 `hk_crash_report()` 中将前 2 次 `backboardd`/`SpringBoard` 崩溃的 signal/PC/LR/FAR/ESR/slide、20 层帧回溯与镜像基址（含 `HakiosMetal`/`backboardd`）直写至 `--- BB CRASH ---`；修复 `metal_con_wanted` 跳过前导空格的 `ls -l` 列表行；将 `mprop:`/`uc-open:` 上限缩至 4 条；增量编译 `mach.development.bcm2837`（19,239,536 B）；
  - 用户态 `~/hakios-work/gpu-userland/metal/HakiosMetalPlugin.mm`：仅对 `backboardd` 放行前 28 条 `0xfe` 诊断，并将 `hk_bridge_missing`（`MISS`）、`hk_bridge_problem`（`PROB`）与 `hk_bridge_console`（`CON`）转发至 `0xfe`（绕开 `backboardd` `NSLog` 不达控制台的限制），重编 `arm64e PAC00` + `ldid -S` 签名，打包 `flashboot-dsu-metal3-arm64e-crash.apfs` 与 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp8-mali610-metal3-arm64e-crash60.img`。
- boot-args 变更：`loader_return_after=180` → `60`（约 1.5 分钟快返），其余不变。
- 实机结果：v4 头校验全过（`len=67108864`、`magic=ANDROID!`、`hdrver=4`、`ksz=22023611` 占 21.00 MB / 64 MB、`khead=1F8B0800`），唯一 fastboot 设备 `<DEVICE_SERIAL>`，`flash boot_a`（1.966s，exit 0）与 `reboot`（0.015s，exit 0）均成功；已重启，等待约 1.5 分钟返回读取 `--- MALI PROBE ---`、`--- BB CRASH ---` 与 `--- METAL CONSOLE ---`。

### [2026-12-29 / Stage 5.5 补齐 PanVK 缺失的 FramebufferFetch 扩展与 host-pointer 对齐（fbfetch240）刷机] 变更与验证记录
- 前轮验证（`arm64e-crash60` 精准抓捕）：
  - `backboardd` 已成功加载 `HakiosMetal.bundle`、建出 `Mali-G610 MC6`、创建 828×1792 `BGRA` IOSurface 并开始编译 `QuartzCore` 着色器，但在编译片元着色器 `luma_boost_lph` 时被 `metal2vulkan` 拒绝：`Unsupported { feature: FramebufferFetch, needs: AnyOf([[Feature(RasterizationOrderColorAttachmentAccess)], [Feature(FragmentShaderPixelInterlock)]]) }`，随后 `backboardd` 主动 `abort`：`namespace 13 code 0x4: Metal failed to build render pipeline`；
  - 排查并审计 `MaliMetal/mesa-patches/0001..0012` 发现因 Mesa 26.1.0 上下文差异，此前有两处关键 hunk 未合入 `panvk_vX_physical_device.c`：
    1. `0006` Hunk #1：扩展表缺失 `.EXT_rasterization_order_attachment_access = true`（导致 Mesa 公共层把 `.rasterizationOrderColorAttachmentAccess` 清零）；
    2. `0004` Hunk #2：属性表缺失 `.minImportedHostPointerAlignment = 4096`（`VK_EXT_external_memory_host` 零拷贝 IOSurface 必需对齐）。
- 改动文件与范围：
  - `~/hakios-work/gpu-userland/src/mesa/src/panfrost/vulkan/panvk_vX_physical_device.c`：补齐 `.EXT_rasterization_order_attachment_access = true` 与 `.minImportedHostPointerAlignment = 4096`；
  - 增量 `ninja` 重编 `libvulkan_panfrost.dylib`（16,896,912 B），并按 `MaliMetal/mesa-build/build-mesa-ios.sh` 运行 `fix-weak-imports.py`（将 6692/6886 个 flat-namespace 弱导入绑定到本镜像，减少 `backboardd` 0.8s 及扩展 1.4–2.6s `dyld` 耗时），标记 `arm64e (0x80000002)` 并 `ldid -S` 重新签名；
  - 打包 `flashboot-dsu-metal3-arm64e-fbfetch.apfs` 与 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp8-mali610-metal3-arm64e-fbfetch240.img`。
- boot-args 变更：`loader_return_after=60` → `240`（约 4 分钟窗口，足够首次 Metal 着色器翻译、进锁屏/桌面实测触控与设置上滑），其余不变。
- 实机结果：v4 头校验全过（`len=67108864`、`magic=ANDROID!`、`hdrver=4`、`ksz=22024257` 占 21.00 MB / 64 MB、`khead=1F8B0800`），唯一 fastboot 设备 `<DEVICE_SERIAL>`，`flash boot_a`（2.001s，exit 0）与 `reboot`（0.015s，exit 0）均成功；已重启，等待实机观察 Mali-G610 硬件加速桌面。

### [2026-12-29 / Stage 5.6 修复 Mali 帧同步撕裂闪烁、Metal 刷屏掉帧与 SpringBoard 崩溃（sync240）刷机] 变更与验证记录
- 前轮里程碑（`fbfetch240` 真机首次点亮 Mali-G610 MC6 Metal 硬件加速 iOS 27.2 桌面与 Liquid Glass 毛玻璃弹窗）：用户实测反馈有真实毛玻璃效果，但画面存在水平撕裂/闪烁且帧率不高；日志抓出 3 大根因：显示扫描输出缺 Mali fence/D-Cache/`fbReading`/`fb_inuse`/`SwapWait` 同步且 `mt6895RefreshMain` 200ms 定时线程并发抢刷 `fBase`、`NativeBridgeMetalFrontend.mm` 对只读资产回退无上限刷 `NBLOG`+`0xfe`、`SpringBoard` 在 `prewarmOrbViewShaders` (`0x226749a6c`) 处 `SIGABRT`。
- 改动文件与范围：
  - 内核 `MiniIOSurface.h/.cpp`：补齐 `MiniIOSurfaceUse()`（`fb_inuse=1`）；
  - 内核 `MiniIOMobileFramebuffer.cpp`：`SWAP_QUEUE=3`、`fSwapSnaps`、`present()` 锁外 `hakios_mali_surface_snapshot_fences()` + 同 `sid` 防重叠入队、`kFBMethodSwapWait` (`waitSwapSlot`) 双缓冲背压、`show()` 调用 `hakios_mali_surface_wait_snapshot()`（等待 Mali GPU + CPU D-Cache 失效）及 `drawLayer()`/`drawYUV()` 成对 `s->fbReading`、出队统一收拢至 `presenter()`、`mt6895DisplayFlush()` 前加 `dsb sy` 并在进入图形模式后暂停 `mt6895RefreshMain` 后台 200ms 抢刷；增量编译 `mach.development.bcm2837`（19,240,032 B）；
  - 用户态 `NativeBridgeMetalFrontend.mm` + `HakiosMetalPlugin.mm`：将 `no-copy buffer refused` 限流为仅前 2 次，关闭 `hk_bridge_console`/`hk_bridge_problem` 的高频 `0xfe` 同步调用并取消每次日志同步 `fflush`，重编 `HakiosMetal`（`arm64e 0x80000002` + `ldid -S`）；
  - 用户态 `libhakios-sb.dylib`：按 `darwin/userland/inj26.sh` 24B119 官方配方在独立目录重编，保留全部 24B119 钩子与 `inject_statusbar.c`/`heic_vt.c`/`CMPhoto` 弱链接，更新 `prewarmOrbViewShaders` 地址至 `0x226749a6cUL` 并扩展 `gpu_draws()` 识别 `HakiosMali610` + `metal>=3`，经 `pacstrip` + `ldid -S` 签名；
  - 打包 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp8-mali610-metal3-arm64e-sync240.img`。
- boot-args 变更：在 240 秒测试周期中新增 `siri_orb=0 fb_inuse=1 fb_queue=3 fb_fps=1`，`keep_words` 调整为 `mali,HakiosMetal,SpringBoard,backboardd,fps,MiniIOMobileFramebuffer`。
- 实机结果：v4 头校验全过（`len=67108864`、`magic=ANDROID!`、`hdrver=4`、`ksz=22024159` 占 21.00 MB / 64 MB、`khead=1F8B`），唯一 fastboot 设备 `<DEVICE_SERIAL>`（`current-slot: a`），`flash boot_a`（1.977s，exit 0）与 `reboot`（0.016s，exit 0）均成功；首刷因 XNUP `cmdline` 漏尾 `\x00` 停在 `XNULOADER v3` 恢复界面，已补 `\x00` 重打包（`ksz=22024160`）并补刷 `boot_a`（1.954s，exit 0）重启（0.015s，exit 0）；等待实机验证撕裂闪烁消除、帧率提升与 `SpringBoard` 零崩溃。


### [2026-12-29 / Stage 5.7 修复 SpringBoard RenderBox 缺 default.metallib 崩溃 + MT6895 异步刷屏流水线提速（rb-fast240）刷机] 变更与验证记录
- 前轮精准定位（`sync240` 实机回显与 `dyld_shared_cache` 符号化）：
  1. **卡死亮“菊花”根因**：`siri_orb=0` 已成功消除 `prewarmOrbViewShaders` 崩溃且 `gpu_draws()=true` 放行了锁屏毛玻璃，随后 `SpringBoard` 进入 `RenderBox.framework`（SwiftUI 渲染器），在 `RenderBox + 0x201b4` 调用 `-[NSBundle URLForResource:@"default" withExtension:@"metallib"]` 返回 `nil`，触发 `RenderBox precondition failure: unable to find default.metallib in ...` → `SIGABRT` 循环重启；核查确认系 `system27.apfs` 制作时未加 `--metal`，`image-tree-prune` 裁掉了 `RenderBox.framework/{default,archive}.metallib` 及 `CoreUI`/`CoreImage`/`CinematicFraming`/`CinematicCommunication` 等框架的 `.metallib`。
  2. **23.5 FPS 帧率瓶颈实锤**：`MiniIOMobileFramebuffer` 实测 `waiting for the GPU` 仅 **`793 us` (0.79 ms)**，`0 swaps came before the GPU work`，但 `in the driver` 高达 **`40531 us` (40.53 ms)**，将帧率硬锁在 ~23.5 FPS；元凶是 `mt6895DisplayFlush()` 每次先用粗糙 `IOSleep(1)` 等 TE，发完 `DSI START` 后又同步死等整帧 `mtk_wait_dsi_idle()`，导致单帧横跨 2–3 个刷新周期且阻塞下一帧 GPU 渲染。
- 改动文件与范围：
  - 用户态 `flashboot-dsu-metal3-arm64e-tree/lib/metallib/`：免重刷 4.3 GiB DSU，直接从 `rootfs` 拷贝 8 个关键 UI 框架缺失的 `.metallib`（`RenderBox/{default,archive}`、`CoreUI`、`CoreImage/default`、`CinematicFraming`、`CinematicCommunication`、`PencilKit`、`VisionKitCore`，未压缩 4.4 MB，APFS 压缩仅增 ~1.48 MB）；
  - 用户态 `~/hakios-work/gpu-userland/metal/HakiosMetalPlugin.mm`：在 `hk_register_device()` 中新增 `hk_install_metallib_fallback()`，对 `NSBundle` 的 `URLForResource:withExtension:` / `URLForResource:withExtension:subdirectory:` / `pathForResource:ofType:` / `pathForResource:ofType:inDirectory:` 做无侵入回退（仅当原结果返回 `nil` 且请求 `.metallib` 时查找 `/hakios/lib/metallib/<Framework>.framework/<name>.metallib`），重编 `HakiosMetal` 并执行 `llvm-strip -x` + `arm64e (0x80000002)` + `ldid -S` 签名；
  - 内核 `~/hakios-work/xnu-12377-hakios/iokit/Kernel/MiniIOMobileFramebuffer.cpp`：将 `mtk_wait_dsi_idle()` / `mtk_wait_dsi_te()` 从 `IOSleep(1)` 改为 `250 us` 粒度 `clock_delay_until`；拆分 `mt6895DisplayWaitIdle()` 移至 `show()` 写 `fBase` 之前（零覆写撕裂），图形模式下 `mt6895DisplayFlush()` 发完 `DSI START` 后立即返回（GPU 渲染与 DSI 扫描硬件并行重叠）；新增 5 秒周期分段统计 `mt6895 (N f): pre_idle=... draw=... te=... kick=...`；增量编译 `mach.development.bcm2837`（19,240,368 B）；
  - 打包 `flashboot-dsu-metal3-arm64e-rb-fast.apfs`（17,068,032 B）与 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp8-mali610-metal3-arm64e-rb-fast240.img`。
- boot-args 变更：沿用 `sync240` 全部参数（`metal=3 camtl=1 siri_orb=0 fb_inuse=1 fb_queue=3 fb_fps=1 loader_return_after=240`），通过 `payload_entries` 回环校验确保 `cmdline` 尾 `\x00` 完整。
- 实机结果：v4 头校验全过（`len=67108864`、`magic=ANDROID!`、`hdrver=4`、`ksz=23492886` 占 22.40 MB / 64 MB、`khead=1F8B0800`），唯一 fastboot 设备 `<DEVICE_SERIAL>`（`current-slot: a`），`flash boot_a`（1.947s，exit 0）与 `reboot`（0.010s，exit 0）均成功；已重启，等待实机观察 `SpringBoard` 解锁进桌面、`--- BB CRASH ---` 清零及帧率与 `mt6895` 分段耗时。


### [2026-12-29 / Stage 5.8 根治 36.4ms 显示缩放瓶颈（L1 行缓冲+源行复用+去软背光二次拷贝）+ 补齐锁屏壁纸 metallib（fps60-240）刷机] 变更与验证记录
- 前轮验证与实锤定位（`rb-fast240` 实机里程碑）：
  1. `--- BB CRASH ---` 彻底清零，`SpringBoard` 零崩溃稳定进桌面与设置，画面不再闪烁撕裂，Liquid Glass 毛玻璃基本正常，`metallib fallback` 成功命中；
  2. 新增的 MT6895 分段打点一锤定音：`mt6895 (48 f): pre_idle=272 us, draw=36372 us, te=9204 us, kick=5 us`——异步刷屏流水线使 `pre_idle` 降至 0.27 ms，而 **`draw` 独占 36.37 ms** 是低帧率唯一元凶：因 `rubens` 启用了 `HAKIOS_BACKLIGHT_SOFT`，进桌面亮度调低后每帧先双线性插值写入 18.4 MB `fBackBuffer`，再由 `toPanel()` 用 `volatile uint32_t *` 逐 4 字节标量乘背光写入 18.4 MB Device-GRE `fBase`；
  3. 同步定位后台 `AegirPoster`（天文锁屏壁纸）循环 `SIGABRT` 源于 `NanoUniverse.framework` / `ClockKitUI.framework` 缺失 `.metallib`。
- 改动文件与范围：
  - 用户态 `flashboot-dsu-metal3-arm64e-tree/lib/metallib/`：追加复制 `NanoUniverse.framework/{default,NUNICalliopeShadersCompanion}.metallib`、`ClockKitUI.framework/default.metallib`、`DynamicBackgroundPosterExtension.appex/default.metallib`、`GradientBackgroundPosterExtension.appex/default.metallib`，消除 `AegirPoster` 崩溃循环与锁屏壁纸异常；
  - 内核 `~/hakios-work/xnu-12377-hakios/iokit/Kernel/MiniIOMobileFramebuffer.cpp`：
    - 为主绘制线程与 helper 线程各分配堆上 L1 友好行缓冲 `fLineBuf` / `fHelperLineBuf[7]`（`fPanelWidth * 4 B`）；
    - 在 `drawRows()` 的最近邻路径（`fb_filter=0`）增加源行复用（3200/1792 跳过 44% 重复水平缩放）+ 4 路展开写入 `lineBuf` + 整行 128-bit `memcpy` 突发写合并至 `fBase`；`fb_filter=1` 同样改为经 `lineBuf` + 整行 `memcpy`；
    - 优化 `toPanel()` 去掉 `volatile` 改为 64-bit 双像素处理；在 `mt6895` 5 秒统计行追加 `th=%u flt=%u bb=%u` 核验参数；增量编译 `mach.development.bcm2837`（19,240,584 B）；
  - 打包 `flashboot-dsu-metal3-arm64e-fps60.apfs`（17,661,952 B）与 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp8-mali610-metal3-arm64e-fps60-240.img`。
- boot-args 变更：在 `rb-fast240` 基线上追加 `backlight=0 fb_filter=0`（关闭 18.4 MB 软背光二次拷贝，启用源行复用+突发写入快速路径；371 B，含尾 `\x00` 回环校验通过）。
- 实机结果：v4 头校验全过（`len=67108864`、`magic=ANDROID!`、`hdrver=4`、`ksz=24076706` 占 22.96 MB / 64 MB、`khead=1F8B0800`），唯一 fastboot 设备 `<DEVICE_SERIAL>`（`current-slot: a`），`flash boot_a`（1.931s，exit 0）与 `reboot`（0.010s，exit 0）均成功；已重启，等待实机观察流畅度与新 `fps:` / `mt6895` 分段耗时。


### [2026-12-29 / Stage 5.9 消除 backboardd heap 刷屏风暴+自动堆扩容 + VSync 硬件 TE 锁相（te60-240）刷机] 变更与验证记录
- 前轮验证与实锤定位（`fps60-240` 实机数据）：
  1. 显示缩放瓶颈 10 倍级击穿：`MiniIOMobileFramebuffer: mt6895 (13 f, th=4 flt=0 bb=0): pre_idle=1 us, draw=3712 us, te=7958 us, kick=4 us`，`draw` 从 **36.37 ms 骤降至 3.71 ms**（提速 9.8 倍），`pre_idle` 仅 1 us，`AegirPoster` 与 `SpringBoard` 崩溃全部清零；
  2. 抓出剩余卡顿的两处根因：
     - `NativeBridgeMetalFrontend.mm:3934` 在 `QuartzCore` 自动 `MTLHeap` 满额回退时，每次无上限同步执行 5 次 FFI 查询并狂刷 `NSLog("native-metal: heap texture refused: ...")`（每秒几十上百条拖慢 `backboardd`），且 PanVK 对齐/tiling 余量需求略大于 Apple GPU 估算，导致 768 KB 堆频繁触发独立 `BO_CREATE` 回退；
     - `MiniIOMobileFramebuffer` 的软件 `armVSync()` 自由运行未与硬件 AMOLED TE 边沿同步，相位错位时易跨帧掉至 33 ms（30 FPS）。
- 改动文件与范围：
  - 用户态 `~/hakios-work/gpu-userland/MaliMetal/metal-plugin/frontend/NativeBridgeMetalFrontend.mm`：将 `heap texture refused` 的 FFI 诊断与 `NSLog` 限流为仅前 2 次；在 `newHeapWithDescriptor:` 中为自动堆（`<=16 MB`）分配 1.5 倍页对齐余量，大幅减少 `OutOfMemory(Heap)` 回退；重编 `HakiosMetal` 并执行 `llvm-strip -x` + `arm64e (0x80000002)` + `ldid -S` 签名；
  - 内核 `~/hakios-work/xnu-12377-hakios/iokit/Kernel/MiniIOMobileFramebuffer.cpp`：将 `mtk_wait_dsi_idle()` / `mtk_wait_dsi_te()` 轮询粒度细化至 `150 us`；每次捕获硬件 TE 边沿时记录 `gMtkLastTeAbs`；在 `IOMobileFramebufferUserClient::armVSync()` 中将软件 VSync 相位精准锁相至 `gMtkLastTeAbs + k * period`（静止超 250 ms 自动回退常规周期）；增量编译 `mach.development.bcm2837`（19,240,616 B）；
  - 打包 `flashboot-dsu-metal3-arm64e-te60.apfs`（17,661,952 B）与 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp8-mali610-metal3-arm64e-te60-240.img`。
- boot-args 变更：沿用 `fps60-240` 全部参数（含 `backlight=0 fb_filter=0`），通过 `payload_entries` 回环校验确保 `cmdline` 尾 `\x00` 完整。
- 实机结果：v4 头校验全过（`len=67108864`、`magic=ANDROID!`、`hdrver=4`、`ksz=24076941` 占 22.96 MB / 64 MB、`khead=1F8B0800`），唯一 fastboot 设备 `<DEVICE_SERIAL>`（`current-slot: a`），`flash boot_a`（1.909s，exit 0）与 `reboot`（0.010s，exit 0）均成功；已重启，等待实机观察流畅度及帧率/帧间隔分布。


### [2026-12-29 / Stage 5.10 解锁 Mali-G610 OPP 0 满血频率（mali_opp=0）+ 过滤 cam=0 相机争抢 CSG + 关闭 Arcturus 弹窗（opp0-240）刷机] 变更与验证记录
- 前轮验证与实锤定位（`te60-240` 实机数据）：
  1. `heap texture refused` 刷屏风暴已完全消失；显示驱动侧已极其高效：`MiniIOMobileFramebuffer: 78 frames in 5016 ms, 14820 us each in the driver (pre_idle=1565 us, draw=3821 us, te=9422 us, kick=4 us)`；
  2. 帧率卡在 21–30 FPS 的真正瓶颈已 100% 锁定在 **`after 22147 us waiting for the GPU`（22.15 ms）**：此前未传 `mali_opp`，GPUEB `POWER_ON` 后 Mali-G610 停在最低待机频点；
  3. 同步发现 `cameracaptured` 在 `cam=0` 下仍循环重启并占满 Mali 7 个 CSG 槽位（`active_csgs=7 err=28`），且 `libhakios-sb.dylib` 附带的老 Adreno `Arcturus Shader Cache` 弹窗需要 `arcturus_hud=0` 关闭。
- 改动文件与范围：
  - 用户态 `~/hakios-work/gpu-userland/metal/HakiosMetalPlugin.mm`：在 `hk_shown_to_this_process()` 中，当 `cam=0` 时排除 `cameracaptured`，避免其无意义创建/崩溃并耗尽全系统 Mali CSG 槽位；重编 `HakiosMetal` 并完成 `llvm-strip -x` + `arm64e (0x80000002)` + `ldid -S` 签名；
  - 内核 `~/hakios-work/xnu-12377-hakios/bsd/dev/board/hakios.mali610.c`：在 GPUEB `CMD_COMMIT(TARGET_STACK / TARGET_GPU)` 后新增 `mali_diag_append("opp: ...")` 回显确认提频结果；增量编译 `mach.development.bcm2837`（19,240,616 B）；
  - 打包 `flashboot-dsu-metal3-arm64e-opp0.apfs`（17,661,952 B）与 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp8-mali610-metal3-arm64e-opp0-240.img`。
- boot-args 变更：在 `te60-240` 基线上追加 `mali_opp=0 arcturus_hud=0`（397 B，经 `payload_entries` 回环校验尾 `\x00` 完整）。
- 实机结果：v4 头校验全过（`len=67108864`、`magic=ANDROID!`、`hdrver=4`、`ksz=24077263` 占 22.96 MB / 64 MB、`khead=1F8B0800`），唯一 fastboot 设备 `<DEVICE_SERIAL>`（`current-slot: a`），`flash boot_a`（1.945s，exit 0）与 `reboot`（0.010s，exit 0）均成功；已重启，等待实机验证 `opp:` 回显、`waiting for the GPU` 耗时骤降与桌面流畅度。


### [2026-12-29 / Stage 5.11 移植 MT6895 CSRAM CPU DVFS 提频（cpufreq_mhz=2850）+ 接入 MALI PROF 全项硬件剖析（cpu2850-240）刷机] 变更与验证记录
- 前轮验证与定位（`opp0-240` 实机回显）：
  1. `opp: stack=0 rc=0 ack=0` 与 `opp: top=0 rc=0 ack=0` 证实 GPUEB OPP 0 提频已成功下发，`cameracaptured` 不再抢占 CSG 槽位，图 6 的 `Arcturus Shader Cache` 弹窗已消除；
  2. 显示驱动持续高效：`draw=3614 us`、`pre_idle=1 us`、`kick=5 us`；但 `waiting for the GPU` 仍高达 `40155 us`，且机身完全不发烫，高度指向 MT6895 开机默认 CPU 停在 ~1.0–1.17 GHz 低频档（`nmb_device_open` 耗 508 ms）以及需要核查 Mali `snap_wait (poll_avg vs post_dc_avg)`、`gpueb freq/pll` 与 `sh_rdy` 掩码。
- 改动文件与范围：
  - 内核 `~/hakios-work/xnu-12377-hakios/osfmk/arm64/loader_return.c`：在 `--- MALI PROBE ---` 后新增调用 `hakios_mali_prof_format()` 输出完整 `--- MALI PROF ---`（含 `gpueb` 真实频率/PLL、`hw` shader core 掩码、`snap_wait` 的 `poll_avg`/`post_dc_avg` 及 `submit` 拆解）；
  - 内核 `~/hakios-work/xnu-12377-hakios/bsd/dev/board/mtk_mali_probe.c`、`bsd/dev/board/drivers.c`：移植自 `ref-hakios-xaga` 的纯芯片级 MT6895 CSRAM CPU DVFS 提频（`hakios_mt6895_cpufreq_init()`，校验 `0x0011bc00` 魔数 `0x55aa55aa` 与 `HW_STATE!=0`，纯查工厂 LUT 写 `PERF_STATE`，不触碰 PMIC，读回 `APMIXEDSYS` 提频前后 LL/BL/B 真实 MHz 并输出 `cpu:` 至 `--- MALI PROBE ---`）；增量编译 `mach.development.bcm2837`（19,240,760 B）；
  - 打包 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp8-mali610-metal3-arm64e-cpu2850-240.img`。
- boot-args 变更：在 `opp0-240` 基线上追加 `cpufreq_mhz=2850`（414 B，经 `payload_entries` 回环校验尾 `\x00` 完整）。
- 实机结果：v4 头校验全过（`len=67108864`、`magic=ANDROID!`、`hdrver=4`、`ksz=24078128` 占 22.96 MB / 64 MB、`khead=1F8B0800`），唯一 fastboot 设备 `<DEVICE_SERIAL>`（`current-slot: a`），`flash boot_a`（1.966s，exit 0）与 `reboot`（0.010s，exit 0）均成功；已重启，等待实机验证开机/桌面提速及 `cpu:`、`--- MALI PROF ---` 真实硬件读数。


### [2026-12-29 / Stage 5.12 修复回返抢占关闭上下文取锁断言，改为无锁 MALI PROF 快照（cpu2850-prof180）刷机] 变更与验证记录
- 前轮突破与发现（`cpu2850-240` 实机回显）：
  1. MT6895 CSRAM CPU 提频大获全胜：`cpu: tgt=2850 LL=1999->1999 BL=1399->2849 B=499->2849 MHz`（大核 4..6 提频 2.04×、核 7 提频 5.71×，全部达到 MT6895 工厂 LUT 满血上限，用户反馈体感明显提升且机身有正常温热感）；
  2. 回返时在 `loader_return.c`（抢占关闭上下文）直接调用 `hakios_mali_prof_format()` 触发内部 `gMaliApiLock` mutex 断言（`Attempt to take mutex with preemption disabled`），截断了 `--- MALI PROF ---` 与 `--- LAST 5KB OF LIVE LOG ---` 输出。
- 改动文件与范围：
  - 内核 `bsd/dev/board/mtk_mali_probe.c`、`iokit/Kernel/MiniIOMobileFramebuffer.cpp`、`osfmk/arm64/loader_return.c`：新增静态缓冲区 `g_mali_prof_buf[1024]`，改为在 `MiniIOMobileFramebuffer` 的 5 秒周期统计（可抢占正常内核线程上下文）中安全刷新 `hakios_mali_prof_format()`，`loader_return.c` 仅纯内存只读输出 `g_mali_prof_buf`（零加锁、零 panic）；增量编译 `mach.development.bcm2837`（19,240,744 B）；
  - 打包 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp8-mali610-metal3-arm64e-cpu2850-prof180.img`。
- boot-args 变更：仅将 `loader_return_after=240` 调为 `180`（约 3 分钟快返获取完整 X 光报告），其余（含 `cpufreq_mhz=2850 mali_opp=0 arcturus_hud=0 backlight=0 fb_filter=0`）不变，尾 `\x00` 回环校验通过。
- 实机结果：v4 头校验全过（`len=67108864`、`magic=ANDROID!`、`hdrver=4`、`ksz=24077931` 占 22.96 MB / 64 MB、`khead=1F8B0800`），唯一 fastboot 设备 `<DEVICE_SERIAL>`（`current-slot: a`），`flash boot_a`（1.991s，exit 0）与 `reboot`（0.015s，exit 0）均成功；已重启，等待约 3 分钟后读取完整 `--- MALI PROF ---` 与 `fps:` 报告。


### [2026-12-29 / Stage 5.13 移植 MT6895 DVFSRC LPDDR5 6400 MT/s 满血内存带宽 + 消除 Mali 2.4ms 粗粒度睡眠（dram6400-180）刷机] 变更与验证记录
- 前轮 X 光完整读数（`cpu2850-prof180` 实机验证）：
  1. **CPU 2.85 GHz 全面生效**：`nmb_device_open` 从 508 ms 降至 **178 ms**（2.85×），`draw` 从 3614 us 降至 **1861 us（1.86 ms）**；
  2. **GPU 硬件参数全部满血**：`--- MALI PROF ---` 证实 `gpueb: opp=(top=1,stk=0) freq=(top=880000kHz,stk=852000kHz) pll=(gpu=880000kHz,stk=851999kHz)`、6 核全开 `sh_rdy=0x130013`、`l2_vm=1(c=8493,nc=21)`、`post_dc_avg=90 us`、`poll_avg=7790 us`；
  3. **发现最后两处瓶颈**：
     - `waiting for the GPU (16.29 ms) + pre_idle (2.40 ms) + draw (1.86 ms) = 20.55 ms` 仅超出 60 Hz 周期（16.67 ms）3.88 ms，被压到下一个 TE；其中 `hakios.mali610.cpp:1256` 的 `IOSleep(1)` 实测平均每次空睡 ~2.4 ms（`last_polls=72` 耗时 23.1 ms）；
     - **LPDDR5 内存频率（DVFSRC）** 在 LK 交接时处于关闭低频档（`LEVEL=0`），限制了 Liquid Glass 多层毛玻璃片元着色器的显存吞吐带宽。
- 改动文件与范围：
  - 内核 `iokit/Kernel/hakios.mali610.cpp`：将 `hakios_mali_surface_wait_snapshot()` 中第 64–200 次轮询由粗粒度 `IOSleep(1)` 改为 `200 us` 精确 `clock_delay_until`，消除每次 2.4 ms 过度睡眠；
  - 内核 `bsd/dev/board/mtk_mali_probe.c`、`bsd/dev/board/drivers.c`：移植自 `ref-hakios-xaga` 的 `hakios_mt6895_dvfsrc_init()`（纯走 MTK 官方 TF-A SMC `0xc2000506` `MTK_SIP_DVFSRC_INIT` + `SW_REQ[15:12]=7` 锁定 LPDDR5 6400 MT/s OPP 26，不碰 PMIC、保留 boot lock 防回返掉频，输出 `dram:` 至 `--- MALI PROBE ---`）；增量编译 `mach.development.bcm2837`（19,240,784 B）；
  - 打包 `<WORK_ROOT>/rubens-hakios-ios27-dsu-smp8-mali610-metal3-arm64e-dram6400-180.img`。
- boot-args 变更：在 `cpu2850-prof180` 基线上追加 `dvfsrc=2 dvfsrc_dram=7`（437 B，尾 `\x00` 回环校验通过）。
- 实机结果：v4 头校验全过（`len=67108864`、`magic=ANDROID!`、`hdrver=4`、`ksz=24078771` 占 22.96 MB / 64 MB、`khead=1F8B0800`），唯一 fastboot 设备 `<DEVICE_SERIAL>`（`current-slot: a`），`flash boot_a`（1.920s，exit 0）与 `reboot`（0.016s，exit 0）均成功；已重启，等待约 3 分钟实机验证 LPDDR5 6400 MT/s 生效、`waiting for the GPU` 降幅与实际滑动帧率。


### [2026-12-29 / Stage 6.0 正式版收官：清理全部临时调试抓点 + 去除 RenderBox archive.metallib（metal-release）刷机] 变更与验证记录
- 改动文件与范围：
  - 内核彻底清理临时诊断抓点：`iokit/Kernel/IOUserClient.cpp`（去 `mprop:`/`uc-open:`）、`bsd/kern/kern_exec.c`（去 `inj:`）、`osfmk/arm64/loader_return.c`（去 `--- MALI PROBE/PROF/BB CRASH/METAL CONSOLE ---`）、`iokit/Kernel/MiniIOMobileFramebuffer.cpp`（去 `g_mali_prof_buf`/`acc:`）、`iokit/Kernel/hakios.mali610.cpp`（去 `0xfe`/`uapi-gpu:`）、`bsd/dev/board/hakios.mali610.c`（去 `mali_diag_append`）、`bsd/dev/board/mtk_mali_probe.c`（`cpufreq`/`dvfsrc` 改为标准 `printf`）；保留全部核心优化与硬件提频；增量编译 `mach.development.bcm2837`（19,240,128 B）；
  - 用户态 `HakiosMetalPlugin.mm`：移除 `hk_diag_send` / `0xfe`，保留 `NSBundle` `.metallib` 回退与 `cam=0` 排除 `cameracaptured`，重编 `HakiosMetal`（`arm64e 0x80000002` + `ldid -S`）；
  - 移除 `flashboot-dsu-metal3-arm64e-tree/lib/metallib/RenderBox.framework/archive.metallib`（仅留 `default.metallib` 消除 `iconservicesagent` `BinaryArchive` 报错，原始 `rootfs` 未动）；
  - 打包 `flashboot-dsu-metal-release.apfs`（17,260,544 B）与 `<WORK_ROOT>/rubens-hakios-ios27-dsu-mali610-metal-release.img`。
- boot-args 变更：切换为干净正式版参数（`cpus=8 mali_gpu=1 mali_low=0 mali_gpuebpower=1 mali_opp=0 cpufreq_mhz=2850 dvfsrc=2 dvfsrc_dram=7 metal=3 camtl=1 siri_orb=0 arcturus_hud=0 fb_inuse=1 fb_queue=3 fb_fps=0 backlight=0 fb_filter=0 loader_return_after=1800`，359 B，尾 `\x00` 回环校验通过）。
- 实机结果：v4 头校验全过（`len=67108864`、`magic=ANDROID!`、`hdrver=4`、`ksz=23680552` 占 22.58 MB / 64 MB、`khead=1F8B0800`），唯一 fastboot 设备 `<DEVICE_SERIAL>`（`current-slot: a`），`flash boot_a`（1.935s，exit 0）与 `reboot`（0.011s，exit 0）均成功；已重启进入干净正式版 30 分钟体验。


### [2026-12-29 / 恢复原厂 Android 14（metal-release 体验后）] 变更与验证记录
- 改动文件与范围：仅刷写分区 `boot_a`，使用原厂备份 `<WORK_ROOT>/backup/boot_a.img`（只读未改动）；未修改任何源码/脚本/镜像。
- 改动目的：结束本轮正式版 `rubens-hakios-ios27-dsu-mali610-metal-release.img` 体验，返回原厂 Android 系统。
- 实机结果：唯一 fastboot 设备 `<DEVICE_SERIAL>`（`current-slot: a`），`flash boot_a`（`1.991s Finished`，exit 0）与 `reboot`（`0.015s Finished`，exit 0）均成功；已重启返回 Android 14。


### [2026-12-30 / Stage 6.1 MT6895 双管线 OVL1_2L 双缓冲翻页 + 异步 TE 提交线程（flip180）刷机] 变更与验证记录
- 改动文件与范围：
  - 内核 `~/hakios-work/xnu-12377-hakios/iokit/Kernel/MiniIOMobileFramebuffer.cpp`：新增 MT6895 双管线 `OVL1_2L`（`DISP0+0x04F40`/`DISP1+0x04F40` 及 `0x04F4C` MSB）双缓冲翻页与后台异步提交线程 `mt6895FlipMain()`（`mtk_flip=1` 默认开启；启动校验 `ovl0Pa == vinfo.v_physaddr` 并计算右半屏偏移 `right_off`，优先在 32-bit 物理空间分配 18.4 MB 连续 Write-Combining Buffer B 并做 8 字节对齐初始拷贝；图形模式下 `mt6895PrepareDrawBuffer()` 零等待切后台缓冲、`mt6895DisplayFlush()` 投递后立即返回，彻底剥离 `pre_idle` 与 `te` 阻塞，失败自动回退单缓冲）；5 秒 `mt6895` 统计追加 `flip=%u fl=%u dr=%u`；增量编译 `mach.development.bcm2837`（19,240,840 B，零警告零错误）；
  - 复用 `flashboot-dsu-metal-release.apfs`（17,260,544 B），经 `pack_and_verify_boot_v4.py` 打包并校验 `<WORK_ROOT>/rubens-hakios-ios27-dsu-mali610-metal-flip180.img`。
- boot-args 变更：基于正式版参数新增 `mtk_flip=1 fb_fps=1 keep_words=MiniIOMobileFramebuffer,mt6895,fps,mali`，`loader_return_after=180`（3 分钟实测与自动回返读取帧率日志）。
- 实机结果：v4 头与 XNUP 尾 `\x00` 回环校验全过（`len=67108864`、`ksz=23681623` 占 22.58 MB / 64 MB、`khead=1F8B`），唯一设备 `<DEVICE_SERIAL>`（`current-slot: a`），`flash boot_a`（`1.978s Finished`，exit 0）与 `reboot`（`0.015s Finished`，exit 0）均成功；已重启，等待实机观察流畅度及 3 分钟回返后的 `flip=1` / `fps:` 数据。


### [2026-12-30 / Stage 6.2 修复双缓冲回返未归位 OVL1_2L 至 Buffer A 导致日志不可见（flip120）刷机] 变更与验证记录
- 根因定位（`flip180` 实机复盘）：系统已正常进入 `Settings -> General -> About` 且画面完整无撕裂，但 `loader_return_after=180` 触发 `loader_return()` 时 `hakios_display_quiesce()` 仅调用高通路径 `gFlipping->flipQuiesce()`（`rubens` 上为 `NULL`），未将 MT6895 `OVL1_2L`（`0x14004F40` / `0x14404F40`）切回 LK 原始帧缓冲 Buffer A（`vinfo.v_physaddr`），导致 `XNULOADER` 绘制在 Buffer A 的回返日志不可见、屏幕定格在 Buffer B 画面。
- 改动文件与范围：
  - 内核 `~/hakios-work/xnu-12377-hakios/iokit/Kernel/MiniIOMobileFramebuffer.cpp`：新增无锁 `mt6895DisplayQuiesce()`（关抢占安全，不取任何 `IOLock`，纯寄存器忙等 `DSI0` 空闲并清 `0x1706C bit 16`，随后调用 `mt6895ProgramOvlAddr(gMtkFlipPA[0])` 将主/副管线 `OVL1_2L` 强制归位至 Buffer A），并接入 `hakios_display_quiesce()`；增量编译 `mach.development.bcm2837`（19,240,840 B，零警告零错误）；
  - 打包并全项校验 `<WORK_ROOT>/rubens-hakios-ios27-dsu-mali610-metal-flip120.img`（`loader_return_after=120` 缩短至 2 分钟快返，其余参数与 `flip180` 一致）。
- 实机结果：v4 头与 XNUP 尾 `\x00` 回环校验全过（`len=67108864`、`ksz=23682055` 占 22.58 MB / 64 MB、`khead=1F8B`），唯一设备 `<DEVICE_SERIAL>`（`current-slot: a`），`flash boot_a` 与 `reboot` 均成功；等待 2 分钟实机验证回返日志正常显示及双缓冲实测帧率。


### [2026-12-30 / Stage 6.3 MT6895 AMOLED 原生硬件背光控制（MIPI DCS 0x51，flip-bl150）刷机] 变更与验证记录
- 前轮验证（`flip120` 第 1 项双缓冲翻页大获全胜）：
  - `mt6895DisplayQuiesce()` 完美将 OVL1_2L 归位至 Buffer A，完整打印全部回返日志；
  - `mt6895 (... flip=1 fl=1152 dr=1): pre_idle=0 us, draw=2137..2430 us, te=7219..8233 us, kick=4 us`，`in the driver` 由 `14.82 ms` 骤降至 **`2.14–2.44 ms`**（提速 6.9×），`pre_idle` 清零至 `0 us`，滑动峰值帧率从 `33.1 FPS` 提升至 **`38.1 FPS`**（稳态 `34.4–38.1 FPS`，`fl=1152` 仅丢 1 帧）。
- 改动文件与范围（推进第 2 项：AMOLED 原生硬件背光）：
  - 内核 `~/hakios-work/xnu-12377-hakios/iokit/Kernel/MiniIOMobileFramebuffer.cpp`：新增 `hakios_mt6895_dsi_set_backlight(uint32_t raw, bool quiesce)` 与 `bl_hs` tunable（默认 `1` → HS Long Write `0x0A`），在 `gMtkDispLock` 互斥保护下（`quiesce=true` 无锁供 `loader_return` 调用）通过 `DSI0 CMDQ`（`0x17D00`/`0x17D04` + `0x17060=0x8002`）发送 3 字节 MIPI DCS `0x51`（12-bit 大端，匹配 `rubens.dts` `l11a_38_0a_0a_dsc_cmd` `max-hw-brightness=4095` 及 `pl_lk.log` 默认亮度 `1024`），并清 `0x1706C bit 16` 防止误触 OVL 像素流；
  - 内核 `~/hakios-work/xnu-12377-hakios/bsd/dev/board/backlight.c`：为 `mt6895` 在 `backlight!=0` 时自动启用 `BL_DCS` 硬件后端（`40..4095`，2 字节大端，`raw_restore=1024`），使 `hakios_backlight_soft()` 返回 `false`（零软背光拷贝、`bb=0` 零性能损耗），同时将 `dcs_start()`/`dcs_send()`/`hakios_backlight_quiesce()` 对接至 `hakios_mt6895_dsi_set_backlight()`；增量编译 `mach.development.bcm2837`（19,241,200 B，零警告零错误）；
  - 打包并全项校验 `<WORK_ROOT>/rubens-hakios-ios27-dsu-mali610-metal-flip-bl150.img`。
- boot-args 变更：在 `flip120` 基础上将 `backlight=0` 切换为 `backlight=2 bl_hs=1`，`keep_words` 改为 `backlight,hakios-brightness,MiniIOMobileFramebuffer,mt6895,fps`，`loader_return_after=150`。
- 实机结果：v4 头与 XNUP 尾 `\x00` 回环校验全过（`len=67108864`、`ksz=23682823` 占 22.59 MB / 64 MB、`khead=1F8B`），唯一设备 `<DEVICE_SERIAL>`（`current-slot: a`），`flash boot_a` 与 `reboot` 均成功；等待实机测试控制中心亮度滑块、息屏/亮屏响应及 `bb=0` 零损耗确认。


### [2026-12-30 / Stage 6.4 修正 l11a AMOLED 0x51 封包为原厂 LP 模式 (0x02) + 11-bit (0..2047) + 开启 bl_trace=1 定位滑条幅度（flip-bl2-120）刷机] 变更与验证记录
- 根因定位（只读反汇编原厂 OS2.0.5.0 `lk.img` `lcm_setbacklight @ 0x5276c` 与 `DSI_set_cmdq_V3 @ 0x43520`）：
  1. 原厂 `l11a_38_0a_0a_dsc_cmd` 面板的 `0x51` 亮度位宽为 **11-bit（`0..2047`，`ubfx w9, w19, #8, #3`，默认表 `0x03 0xFF`）** 而非 12-bit `0..4095`，此前 `raw_max=4095` 导致高字节溢出；
  2. 原厂 LK Command Mode 下发 `0x51` 使用 **`config = 0x02`（LP Long Packet：`DSI_CMDQ0 = 0x00033902`、`DSI_CMDQ_SIZE = 0x00008002`）** 而非 HS `0x0A`。
- 改动文件与范围：
  - 内核 `~/hakios-work/xnu-12377-hakios/iokit/Kernel/MiniIOMobileFramebuffer.cpp`：将 `bl_hs` 默认改为 `0`（LP `0x02`），按原厂 `0x527a0`/`0x4356c` 严格限制 `raw <= 0x07FF`（`(raw >> 8) & 0x07`）并直接写入 `0x17060 = 0x00008002U`；
  - 内核 `~/hakios-work/xnu-12377-hakios/bsd/dev/board/backlight.c`：将 `mt6895` 范围修正为 `20..2047`（`raw_restore=1024`），在 `sysctl_level` 与 `dcs_send` 打印前 12–16 次亮度变更；增量编译 `mach.development.bcm2837`（19,241,232 B，零警告）；
  - 打包并全项校验 `<WORK_ROOT>/rubens-hakios-ios27-dsu-mali610-metal-flip-bl2-120.img`（追加 `bl_hs=0 bl_level=200 bl_trace=1`、`loader_return_after=120`，验证开机即调暗 + 控制中心/设置滑条 `CoreBrightness` 实际写入键与值）。
- 实机结果：v4 头与 XNUP 尾 `\x00` 回环校验全过（`len=67108864`、`ksz=23683020` 占 22.59 MB / 64 MB、`khead=1F8B`），唯一设备 `<DEVICE_SERIAL>`（`current-slot: a`），`flash boot_a` 与 `reboot` 均成功；等待实机肉眼观察开机亮度变化与控制中心/设置滑条响应。


### [2026-12-30 / Stage 6.5 升级 libhakios-brightness.dylib 打通 iOS 27.2 CBBrightnessControlAvailable 与 BKDisplayBrightnessController（flip-bl3-150）刷机] 变更与验证记录
- 前轮验证（`flip-bl2-120` 硬件调光真机实锤打通 + 抓出滑条回弹根因）：
  1. 用户亲眼确认开机进入 XNU/苹果 Logo 阶段出现明显亮度变化，实锤 LP `0x02` (`0x00033902`) + 11-bit (`0..2047`) DCS `0x51` 硬件驱动已完全控制三星 E4 AMOLED 面板；
  2. `bl_trace=1` 日志实锤控制中心滑条回弹原因：`backboardd` 查询 `BrightnessSystem copy CBBrightnessControlAvailable` 未被原版 `libhakios-brightness.dylib` 拦截而返回 `NO`，导致 `BKDisplayBrightnessController` 拒绝设置亮度并不再调用 `setProperty:forKey:@"DisplayBrightness"`；且反查 iOS 27.2 `backboardd` 发现其 `DisplayBrightness` 传参可为含 `"Brightness"`/`"Commit"` 键的 `CFDictionary`。
- 改动文件与范围（零内核改动，仅升级用户态 `libhakios-brightness.dylib`）：
  - 独立工作副本 `~/hakios-work/ios27/brightness-build/inject_brightness.c`（未修改只读 `hakios-xnu-kernel`）：
    1. 在 `BrightnessSystem`/`BrightnessSystemClient` Hook 中新增拦截 `CBBrightnessControlAvailable` 返回 `kCFBooleanTrue`、`DisplayInitialBrightness` 返回当前内核亮度，并增强 `to_kernel()` 同时支持 `CFNumber` 与 `CFDictionary`（提取 `Brightness`/`DisplayBrightness`/`BrightnessLevel`）；
    2. 新增 `backboardd` 内部 `BKDisplayBrightnessController` 直接 Hook（严格 `types_of()` 签名校验）：`brightnessLevelControlAvailable` 返回 `1`、`brightnessLevel`/`systemDisplayBrightness` 返回 `hw.backlight.level / 1000.0f`、`setDisplayBrightness:permanently:` 与 `setBrightnessLevel:reason:options:` 实时写入 `hw.backlight.level` 并透传原方法；
  - 编译为 `arm64e (0x80000002)` + `ldid -S` 签名（`69,872 B`），更新 `flashboot-dsu-metal3-arm64e-tree/lib/libhakios-brightness.dylib`，以卷名 `root` 重打包 `flashboot-dsu-metal-bl3.apfs`（17,260,544 B）与 `<WORK_ROOT>/rubens-hakios-ios27-dsu-mali610-metal-flip-bl3-150.img`。
- boot-args 变更：在 `flip-bl2-120` 基础上将 `bl_level=200` 调整为 `bl_level=400`，`loader_return_after=150`（保留 `bl_trace=1` 核验所有 Hook 命中情况）。
- 实机结果：v4 头与 XNUP 尾 `\x00` 回环校验全过（`len=67108864`、`ksz=23685212` 占 22.59 MB / 64 MB、`khead=1F8B`），唯一设备 `<DEVICE_SERIAL>`（`current-slot: a`），`flash boot_a` 与 `reboot` 均成功；等待实机测试控制中心与设置中的亮度滑条是否自由拖动、不再回弹且实时调光。


### [2026-12-30 / Stage 6.6 MT6895 只读 BQ28Z610 电池电量与充电状态监控（flip-bl-bat150）刷机] 变更与验证记录
- 前轮里程碑（`flip-bl3-150` 第 2 项 AMOLED 硬件背光彻底通关）：
  - 用户真机确认控制中心/设置亮度滑条自由可调、实时平滑改变硬件亮度且电源键实现真正息屏与亮屏；
  - `mt6895 (... th=4 flt=0 bb=0 flip=1 fl=1366 dr=0): pre_idle=0 us, draw=1783..1971 us`，零软背光拷贝、零丢帧，回返无锁恢复亮度 `1024`。
- 改动文件与范围（推进第 3 项：电池电量与充电状态只读监控）：
  - 核查 `rubens.dts` 与 `pl_lk.log` 实锤 Redmi K50 电量计为 **TI `BQ28Z610`**（`i2c@11d04000` / I2C7，从地址 `0x55`，时钟门控 `IMP_IIC_WRAP_S 0x11d07000` bit 4），充电/PMU 为 **`MT6375`**（`i2c@11280000` / I2C5，从地址 `0x34`，时钟门控 `IMP_IIC_WRAP_C 0x11282000` bit 0）；
  - 内核 `~/hakios-work/xnu-12377-hakios/bsd/dev/board/battery.c`：新增纯只读 MT6895 I2C 8-bit `DATA_PORT` SMBus 采样器与 `mt6895_battery_thread`（5 秒轮询，绝不触碰 PMIC 供电轨或充电限流，访问 MMIO 前严格检查/回读确认时钟门控开启），读取 BQ28Z610 的电压(`0x08`)、有符号电流(`0x0c`)、温度(`0x06`)、SOC(`0x2c`)、循环次数(`0x2a`)、满充/设计/剩余容量(`0x12`/`0x3c`/`0x10`) 与 `BatteryStatus(0x0a)`（DSG/FC 判定充电/放电/满电），同时只读观测 MT6375 `0x00`/`0x34`/`0xe0`，通过现有 `hakios_battery_report()` → `HakiosBattery (IOPMPowerSource)` 上报给 iOS 状态栏与设置；增量编译 `mach.development.bcm2837`（19,241,448 B，零警告零错误）；
  - 复用 `flashboot-dsu-metal-bl3.apfs`，打包并全项校验 `<WORK_ROOT>/rubens-hakios-ios27-dsu-mali610-metal-flip-bl-bat150.img`。
- boot-args 变更：在 `flip-bl3-150` 基础上追加 `battery=1`，将 `bl_level` 调至 `500` 并关闭 `bl_trace=1`，`keep_words=battery,HakiosBattery,backlight,mt6895`，`loader_return_after=150`。
- 实机结果：v4 头与 XNUP 尾 `\x00` 回环校验全过（`len=67108864`、`ksz=23686707` 占 22.59 MB / 64 MB、`khead=1F8B`），唯一设备 `<DEVICE_SERIAL>`（`current-slot: a`），`flash boot_a` 与 `reboot` 均成功；等待实机观察状态栏真实电量、插拔充电线闪电状态变化及回返采样日志。


### [2026-12-30 / Stage 6.7 移植 MT6895 USB MTU3 CDC-ECM 有线网卡 (en0) + 加密电池读数打印（flip-bl-bat-usb150）刷机] 变更与验证记录
- 前轮里程碑（`flip-bl-bat150` 第 3 项电池监控真机实锤点亮）：
  - 右上角状态栏首次正常显示真实电池百分比 **`59%`** 与白色电量图标（代码无任何硬编码假值，未通过 BQ28Z610 I2C7 合法性校验时不调用 `hakios_battery_report()`，故 `59%` 为真实芯片读数）；
  - 双缓冲与背光保持满血：`mt6895 (83 f, th=4 flt=0 bb=0 flip=1 fl=1057 dr=1): pre_idle=0 us, draw=1759 us`。
- 改动文件与范围（推进第 4A 项：MT6895 USB MTU3 CDC-ECM 有线网络 + 电池明细核验）：
  - 核查 `rubens.dts` 实锤 4 个 USB MMIO 基址与 `ref-hakios-xaga` 100% 一致：`usb0@11201000` (`MAC`)、`11203e00` (`IPPC`)、`usb-phy0@11e40000` (`PHY`)、`usb_dp_selector@10005600` (`DP_SEL`)；且同步查明双扬声器功放为 `i2c@11281000` `0x34`/`0x35` (`goodix,tfa9874`) + `mt6895-afe@1e100000`，留待下阶段推进；
  - 内核新增 `~/hakios-work/xnu-12377-hakios/bsd/dev/board/mtk_usb.c`（基于 `ref-hakios-xaga` `hakios.mt6895_usb.c` 移植，适配 `<sys/board/input.h>`/`<sys/board/net.h>`，stub 掉 `xaga` 专有回返符号，为 `hakios_mt6895_usb_quiesce()` 中的 `while (usb_thread_busy)` 增加 50 ms 超时防死锁），注册于 `bsd/conf/files`，接入 `bsd/dev/board/drivers.c`（`hakios_mt6895_usb_init()`，`usb=2` 挂载为 `en0`）与 `osfmk/arm64/loader_return.c`（`hakios_mt6895_usb_quiesce()` 回返干净断连以利 fastboot 重枚举）；
  - 内核 `bsd/dev/board/battery.c`：将 `battery: mt6895` 读数日志频次从每 60 秒改为每 15 秒，便于在回返尾日志直接核验电压/电流/温度/充电状态与 `MT6375` 读数；增量编译 `mach.development.bcm2837`（19,260,464 B，零警告零错误）；
  - 打包并全项校验 `<WORK_ROOT>/rubens-hakios-ios27-dsu-mali610-metal-flip-bl-bat-usb150.img`。
- boot-args 变更：在 `flip-bl-bat150` 基础上追加 `usb=2`，`keep_words=usb:,battery:,backlight:,mt6895`，`loader_return_after=150`。
- 实机结果：v4 头与 XNUP 尾 `\x00` 回环校验全过（`len=67108864`、`ksz=23696485` 占 22.60 MB / 64 MB、`khead=1F8B`），唯一设备 `<DEVICE_SERIAL>`（`current-slot: a`），`flash boot_a` 与 `reboot` 均成功；等待实机观察电脑端 USB 设备枚举、`en0` 网卡注册及 `battery: mt6895` 明细核验。


### [2026-12-30 / Stage 6.8 接入 MT6375 实时充电插拔识别 + 双 TFA9874 扬声器与 AFE 只读探测（flip-bl-chg-audro150）刷机] 变更与验证记录
- 前轮验证（`flip-bl-bat-usb150` 三重实锤突破）：
  1. **MT6895 USB MTU3 驱动一次点亮**：Windows 托盘直接识别出 `HakiOS phone`，且回返时 `usb: quiesced (dev ctl 0x90 power 0x64a0)` 干净断连无缝交还 fastboot（`Android Bootloader Interface`）；
  2. **BQ28Z610 + MT6375 读数 100% 真实实锤**：`battery: mt6895 SOC=60% V=3965 mV I=-375 mA T=28.25 C stw=0x40 ext=0 st=2 cyc=953 full=4610/5500 mAh chg=1(0x72/0x4/0xc1)`（设计容量 5500 mAh、953 循环后 4610 mAh 精确吻合真机）；
  3. **定位“插线未弹充电闪电”根因**：电脑 USB 500 mA 供电下满血整机净放电 `-375 mA`，故 `BQ28Z610` `stw=0x40 (DSG=1)`，但 `MT6375` 已明确报出 `chg_stat=0x04 (FAST_CHARGE)` 与 `chg_stat0=0xc1 (VBUS_RDY/PWR_RDY)`；此前未以 `MT6375` 为主判据导致 `ext=0`。
- 改动文件与范围：
  - 内核 `~/hakios-work/xnu-12377-hakios/bsd/dev/board/battery.c`：
    1. 以 `MT6375` `CHG_STAT (0x34)`（`ic_stat 1..7`）与 `CHG_STAT0 (0xe0 bit0)` 为主判据上报 `external` 与 `status`（`1=charging / 4=full / 2=discharging`），轮询提速至 2 秒且插拔状态变更立即打印；
    2. 新增纯只读 `mt6895_audio_spk_probe_ro_once()`：检查 `i2c-6 (0x11281000)` 时钟门控并读取左右双扬声器功放 `TFA9874 (0x34/0x35)` 的 `rev`/`sys0`/`sta0`（16-bit 大端），同时只读检查音频电源域 `SPM+0x0e14`、`INFRA_PROT+0x0220` 与 `TOPCKGEN+0x90/0xa0`（绝不写任何未上电寄存器），为下轮扬声器出声摸底；增量编译 `mach.development.bcm2837`（19,260,584 B，零警告）；
  - 打包并全项校验 `<WORK_ROOT>/rubens-hakios-ios27-dsu-mali610-metal-flip-bl-chg-audro150.img`。
- boot-args 变更：保持 `flip-bl-bat-usb150` 全部参数，将 `keep_words` 更新为 `battery:,audio_spk_ro:,usb:,mt6895`。
- 实机结果：v4 头与 XNUP 尾 `\x00` 回环校验全过（`len=67108864`、`ksz=23697535` 占 22.60 MB / 64 MB、`khead=1F8B`），唯一设备 `<DEVICE_SERIAL>`（`current-slot: a`），`flash boot_a` 与 `reboot` 均成功；等待实机测试插拔充电线闪电响应及读取 `audio_spk_ro:` 双功放与 AFE 现场数据。


### [2026-12-30 / Stage 6.9 移植 MT6895 AFE DL1 SRAM DMA + I2S3 + 双 TFA9873/9874 立体声 CoreAudio 扬声器驱动（flip-bl-chg-spk150）刷机] 变更与验证记录
- 前轮里程碑（`flip-bl-chg-audro150` 第 3 项电池电量与充电实时插拔识别全通）：
  - 图 2 实锤 0.3 秒级精准插拔响应：插线时 `chg=1(0x72/0x4/0xc1) -> ext=1 st=1`，拔线 `t=213.8s usb: intr 0x1 suspend` 后 `t=214.1s` `chg=1(0x72/0/0) -> ext=0 st=2` 并立刻触发 `PMRD: kPMPowerSource = 1`；用户确认充电识别与状态栏反馈正常。
- 改动文件与范围（推进第 4B 项：双立体声扬声器出声）：
  - 逐项核实 `rubens.dts` 与 `ref-hakios-xaga` 的音频硬件拓扑 100% 一致：左右扬声器功放 `i2c-6 (0x11281000)` `0x34`/`0x35`、共用 `reset-gpio = 213 (0xd5)`、`spk-sw-gpio = 160 (0xa0)`、`I2S3` 引脚 `GPIO21/22/24 (mode 1)`、`AFE @ 0x1e100000` + `Audio SRAM @ 0x1e102000` + `SMC 0xc2000517`；
  - 新增内核驱动 `~/hakios-work/xnu-12377-hakios/bsd/dev/board/mtk_speaker.c`（2400 行，基于 `ref-hakios-xaga` 生产级 CoreAudio Sink 适配：去除 `KTZ8863A` 依赖，保留 `REV == 0x0b73` 铁血安全门卫防误写非匹配芯片、保留 `-12 dB` 安全上限与自动静音断电、新增关抢占无锁 `hakios_mt6895_speaker_quiesce()` 供 `loader_return` 调用、通过 `hakios_audio_set_sink()` 接管 `/dev/hakios-audio`）；
  - 注册于 `bsd/conf/files`，接入 `drivers.c`（`hakios_mt6895_speaker_init()`，由 `sound=1` 控制）、`loader_return.c`（`hakios_mt6895_speaker_quiesce()`）与 `battery.c`（每 16 秒随电池日志输出 `audio_spk_ro:` 与 `spk:` 实时状态）；增量编译 `mach.development.bcm2837`（19,295,776 B，零警告零错误）；
  - 打包并全项校验 `<WORK_ROOT>/rubens-hakios-ios27-dsu-mali610-metal-flip-bl-chg-spk150.img`。
- boot-args 变更：在 `flip-bl-chg-audro150` 基础上将 `sound=0` 切换为 `sound=1`，`keep_words=mtk_speaker:,spk:,audio_spk_ro:,audio-sink,battery:`，`loader_return_after=150`。
- 实机结果：v4 头与 XNUP 尾 `\x00` 回环校验全过（`len=67108864`、`ksz=23710513` 占 22.61 MB / 64 MB、`khead=1F8B`），唯一设备 `<DEVICE_SERIAL>`（`current-slot: a`），`flash boot_a` 与 `reboot` 均成功；等待实机在 Settings -> Sounds & Haptics 试听铃声与锁屏音，并查看回返尾日志的 `spk:` / `audio_spk_ro:` 状态。


### [2026-12-30 / Stage 6.10 补齐真机 TFA9874 (rev=0x0c74) 官方初始化与上电序列（flip-bl-chg-tfa74-150）刷机] 变更与验证记录
- 前轮诊断（`flip-bl-chg-spk150` 实机回返屏日志实锤）：
  - `audio_spk_ro: cg_c=0 L(ok=1 rev=0xc74 sys0=0x01 sta0=0x17) R(ok=1 rev=0xc74 sys0=0x01 sta0=0x17) aud_pd(ack=3 sram=0 prot=1 clk=1)`；
  - `spk: L(ok=1 rev=0xc74 rc=19) R(ok=1 rev=0xc74 rc=19) init=0 reg=0 run=0 st=0/0 out=0 pk=0/0`；
  - 证实 Redmi K50 (`rubens`) 左右双扬声器功放为真 **NXP/Goodix TFA9874 (`REV=0x0c74`)**（非 TFA9873 `0x0b73`），前轮 `REV == 0x0b73` 安全门卫成功拦截误写返回 `ENODEV (19)`；且音频电源域 `aud_pd(ack=3 sram=0 prot=1 clk=1)` 已就绪。
- 改动文件与范围：
  - 核对开源 Linux 内核 `tfa_init.c`（`tfa9874_specific` `case 0x0c74` V1.16）与 `tfa9874_tfafieldnames.h`，确认 TFA9874 与 TFA9873 的关键寄存器/位域差异：`TDME=0x2040`、`TDMSLOTS=0x2103`、`TDMSPKG=0x6163`、无 `SBSL`、时钟与功放就绪状态在 `STATUS_FLAGS1 (0x11)`（`CLKS=bit7 / SWS=bit13 / AMPS=bit14`）；
  - 修改 `~/hakios-work/xnu-12377-hakios/bsd/dev/board/mtk_speaker.c`：保留 `REV` 安全门卫（仅放行 `0x0b73` 或 `0x0c74`），新增 `0x0c74` 专属初始化分支（写入 `tfa9874_specific` 13 项寄存器 + 48 kHz 2ch 32-bit I2S 从机位域 + 左右声道 slot 0/1 映射 + 回读校验）、适配 `tfa_power_on_one_locked()` 的 TFA9874 无 DSP 上电与 `0x11` 轮询，并在 `spk:` 尾日志追加 `s1=%#x/%#x` 输出两颗功放的 `STATUS_FLAGS1`；
  - 增量编译 `mach.development.bcm2837`（19,295,912 B，零警告零错误），打包并全项校验 `<WORK_ROOT>/rubens-hakios-ios27-dsu-mali610-metal-flip-bl-chg-tfa74-150.img`（`ksz=23711329 / 22.61 MB`）。
- boot-args 变更：保持 `flip-bl-chg-spk150` 参数不变（`sound=1`、`loader_return_after=150`）。
- 实机结果：v4 头与 XNUP 尾 `\x00` 回环校验全过，唯一设备 `<DEVICE_SERIAL>`（`current-slot: a`），`flash boot_a`（1.920s，exit 0）与 `reboot`（0.010s，exit 0）均成功；等待实机在设置 -> 声音与触感试听铃声/锁屏音，并核验回返日志 `spk:` 中的 `rc=0`、`init=1`、`reg=1`、`out>0` 与 `s1` 状态。


### [2026-12-30 / Stage 6.11 修复 Audio SRAM 上 bzero (dc zva) / memcpy 触发的 ARM64 设备内存对齐异常（flip-bl-chg-tfa74-fix-150）刷机] 变更与验证记录
- 前轮验证与根因实锤（`flip-bl-chg-tfa74-150` 实机回返屏日志）：
  1. **双 TFA9874 (`0x0c74`) 初始化 100% 一次通过**：`spk: L(ok=1 rev=0xc74 rc=0) R(ok=1 rev=0xc74 rc=0) init=1 reg=1`、`sys0=0x11`；
  2. **首次触屏触发系统音效启动播音时命中 panic**：`Unaligned kernel data abort. at pc 0xfffffff007d65c24, lr 0xfffffff007681d70, esr 0x96000061, far 0xfffffff9334be040`；
  3. 反汇编实锤：`pc 0xfffffff007d65c24` 为 `_bzero` 内的 `dc zva, x3`，调用者为 `mtk_speaker.c:715` 对 `ml_io_map_wcomb` 映射的 32 KB Audio SRAM (`0x1e102000`) 执行 `bzero`（此前的 `0x5a5a1234`/`0xa5a58765` 32 位读写测试已通过）；ARM64 架构禁止在 Device/wcomb 内存上执行 `dc zva`（必触发 `DFSC=0x21` 对齐异常）。
- 改动文件与范围：
  - 修改 `~/hakios-work/xnu-12377-hakios/bsd/dev/board/mtk_speaker.c`：
    1. 将 `afe_dl1_acquire_ring()` 中对 `i2c_afe_sram_va` 的 `bzero()` 替换为 32 位对齐 `volatile uint32_t *` 清零循环；
    2. 将 `afe_dl1_ring_write_at()` 在 `is_sram == true` 路径的 `memcpy()` 替换为 32 位对齐 `volatile uint32_t *` 拷贝（含非 4 字节对齐回退与 `dsb sy`），彻底杜绝 `dc zva` 与非对齐 SIMD 访问；
  - 增量编译 `mach.development.bcm2837`（19,295,912 B，零警告零错误），打包并全项校验 `<WORK_ROOT>/rubens-hakios-ios27-dsu-mali610-metal-flip-bl-chg-tfa74-fix-150.img`（`ksz=23711542 / 22.61 MB`）。
- boot-args 变更：保持 `flip-bl-chg-tfa74-150` 参数不变（`sound=1`、`loader_return_after=150`）。
- 实机结果：v4 头与 XNUP 尾 `\x00` 回环校验全过，唯一设备 `<DEVICE_SERIAL>`（`current-slot: a`），`flash boot_a`（1.929s，exit 0）与 `reboot`（0.010s，exit 0）均成功；等待实机正常触控、试听锁屏音/铃声并验证不再触发 panic。


### [2026-12-30 / Stage 6.12 打通 I2S3 GPIO21/22/24 Mode 1 复用 + 修正 TFA9874 TDME 锁存顺序与外部时钟选择（flip-bl-chg-tfa74-i2s-150）刷机] 变更与验证记录
- 前轮验证（`flip-bl-chg-tfa74-fix-150` 实机回返屏日志）：
  - 彻底消除 Audio SRAM `dc zva` panic，CoreAudio 全程稳定输出 `out=113213` 帧（~2.36 秒），`pk=5753/1438`，且双 TFA9874 `s1=0xe2c0/0xe2c0`（`AREFS=1, AMPS=1, SWS=1, CLKS=1, PLLS=1`）已上电就绪；
  - 核查源码与 `rubens_live.dts` (`aud_gpio_i2s3_on`) 发现两处关键遗漏：
    1. `mtk_speaker.c` 从未将 `GPIO 21 (I2S3_BCK)`、`GPIO 22 (I2S3_LRCK)`、`GPIO 24 (I2S3_DO)` 的 pinmux 设为 mode 1（仅只读打印）；
    2. 核对官方 `tfa_dsp.c` 实锤：TFA9874 须先置 `TDME=0` 再写 TDM 帧几何与槽位，最后再置 `TDME=1` 锁存；且 `REFCKSEL (0x0420)` 须显式清 0 选择外部 BCK 时钟（`REFCKSEL=1` 为内部振荡器，会导致未收到真实 I2S BCK 也报 `CLKS=1`）。
- 改动文件与范围：
  - 修改 `~/hakios-work/xnu-12377-hakios/bsd/dev/board/mtk_speaker.c`：
    1. 新增 `mtk_gpio_get_mode()` / `mtk_gpio_set_mode()`，在 `afe_i2s3_clocks_on()` 中首次记录 `GPIO 21/22/24/160` 初始模式，并强制将 `GPIO 21/22/24` 切至 mode 1（`I2S3_BCK/LRCK/DO`）；
    2. 调整 TFA9874 (`0x0c74`) 初始化顺序：先 `TDME=0`，显式置 `REFCKSEL=0`（外部时钟），完成全部 TDM 几何与左右槽位配置后再置 `TDME=1` 锁存；
    3. 精简并扩展 `spk:` 尾日志，新增 `do=%u`（I2S3_DO 边沿翻转计数）、`stk=%u`（DMA 卡住计数）与 `g=%u%u%u%u`（GPIO 21/22/24/160 初始模式）。
  - 增量编译 `mach.development.bcm2837`（19,296,200 B，零警告零错误），打包并全项校验 `<WORK_ROOT>/rubens-hakios-ios27-dsu-mali610-metal-flip-bl-chg-tfa74-i2s-150.img`（`ksz=23712065 / 22.61 MB`）。
- boot-args 变更：保持 `flip-bl-chg-tfa74-fix-150` 参数不变（`sound=1`、`loader_return_after=150`）。
- 实机结果：v4 头与 XNUP 尾 `\x00` 回环校验全过，唯一设备 `<DEVICE_SERIAL>`（`current-slot: a`），`flash boot_a`（1.977s，exit 0）与 `reboot`（0.010s，exit 0）均成功；等待实机试听铃声/锁屏音，并观察回返尾日志 `spk:` 中的 `do=`、`stk=` 与 `g=` 读数。


### [2026-12-30 / Stage 6.12 里程碑：Redmi K50 真机 iOS 27.2 双 TFA9874 (0x0c74) 立体声扬声器成功出声！] 验证记录
- 实机验证镜像：`<WORK_ROOT>/rubens-hakios-ios27-dsu-mali610-metal-flip-bl-chg-tfa74-i2s-150.img`
- 实机回显读数与听音结果（零 panic，干净回返）：
  - 用户实测 **设置 → 声音与触感 (Settings → Sounds & Haptics)** 试听铃声与锁屏音**已有声音输出**；
  - `audio_spk_ro: cg_c=0 L(ok=1 rev=0xc74 sys0=0x11 sta0=0x17) R(ok=1 rev=0xc74 sys0=0x11 sta0=0x17) aud_pd(ack=3 sram=0 prot=1 clk=1)`；
  - `spk: L(1/0xc74/0) R(1/0xc74/0) i=1 r=1 st=3/2 out=490230 pk=32768/7983 s1=0xe2c0/0xe2c0 do=210 stk=0 g=1110`；
  - `i2s3_din[ca_sink_mid] 1868 samples in 1000 us: LRCK(22) hi=926 edges=96 | DO(24) hi=382 edges=210`；
  - 回返时 `usb: quiesced (dev ctl 0x90 power 0x64a0)` 干净断连；用户已恢复原厂 Android 系统，准备同步 Stage 6.1–6.12 全套开源成果至 GitHub 仓库。


### [2026-12-30 / Stage 6.13 新增 Windows 11 原生免驱 USB CDC-NCM 有线网卡驱动（usb=3，flip-bl-chg-tfa74-ncm-150）刷机] 变更与验证记录
- 改动文件与范围（推进第 2 项高优先目标：Windows 11 原生免驱 USB 有线网络）：
  - 修改 `~/hakios-work/xnu-12377-hakios/bsd/dev/board/mtk_usb.c`：
    1. 保留 `usb=2` 原有 CDC-ECM 逻辑不变，新增 **`usb=3` CDC-NCM 模式**（`usb_ncm_mode`）：提供 IAD 设备描述符（`0xEF/0x02/0x01`, `PID+1` 避免与 Windows 缓存的 ECM 驱动状态冲突）与完整 94 字节 NCM 配置描述符（`0x5E` 字节，含 IAD、`02/0D/00` 控制接口、CDC Header/Union/Ethernet/NCM 功能描述符与 `0A/00/01` NTB 数据接口）；
    2. 新增 MTU3 EP0 OUT 数据阶段读取辅助 `ep0_recv_out()`，完整实现 CDC-NCM 类请求：`GET_NTB_PARAMETERS (0x80)`、`GET_NTB_FORMAT (0x83)`、`SET_NTB_FORMAT (0x84)`、`GET_NTB_INPUT_SIZE (0x85)`、`SET_NTB_INPUT_SIZE (0x86)` 与 `SET_ETHERNET_PACKET_FILTER (0x43)`；
    3. 扩充 EP2 缓冲区至 `2048 B`（`EP2_NCM_MAX`），在 `ep2_in_service()` 实现 NTB-16（`NTH16` + `NDP16` + 4 字节对齐以太网帧 + 规范 ZLP）封包发送，在 `ep2_out_service()` 实现 NTB-16（`NCMH`/`NCM0` 链式 NDP 多报文）解包并直送 `hakios_net_input_unit()`。
  - 增量编译 `mach.development.bcm2837`（19,296,416 B，零警告零错误），打包并全项校验 `<WORK_ROOT>/rubens-hakios-ios27-dsu-mali610-metal-flip-bl-chg-tfa74-ncm-150.img`（`ksz=23712709 / 22.61 MB`）。
- boot-args 变更：在 `flip-bl-chg-tfa74-i2s-150` 基础上将 `usb=2` 切换为 **`usb=3`**，`keep_words=usb:,spk:,battery:`，`loader_return_after=150`。
- 实机结果：经 `adb reboot bootloader` 切入 fastboot，v4 头与 XNUP 尾 `\x00` 回环校验全过，唯一设备 `<DEVICE_SERIAL>`（`current-slot: a`），`flash boot_a`（1.935s，exit 0）与 `reboot`（0.016s，exit 0）均成功；等待开机后在 Windows 11 端核验 `UsbNcm` 以太网卡自动免驱识别、IP 互通与回返断连。


### [2026-12-30 / Stage 6.13 里程碑：Windows 11 原生免驱识别 HakiOS CDC-NCM 以太网卡 + 600s 联机上网实测刷机] 变更与验证记录
- 前轮验证（`flip-bl-chg-tfa74-ncm-150` 实机实锤）：
  - Windows 11 设备管理器 → 网络适配器**一次原生免驱识别出 `HakiOS HakiOS phone`**（零黄色感叹号，直接命中系统内置 `usbncm.inf` / `UsbNcm.sys`）；
  - 双扬声器（`spk: L(1/0xc74/0) R(1/0xc74/0) out=112701 do=270 stk=0`）、电池充电（`SOC=65% ext=1 st=1`）与回返无锁断连（`usb: quiesced`）全部正常。
- 改动文件与范围：零内核编译，仅将 `loader_return_after` 由 `150` 延长至 **`600`**（10 分钟实测窗口），打包并全项校验 `<WORK_ROOT>/rubens-hakios-ios27-dsu-mali610-metal-flip-bl-chg-tfa74-ncm-600.img`（`ksz=23712709 / 22.61 MB`）。
- 实机结果：唯一设备 `<DEVICE_SERIAL>`（`current-slot: a`），`flash boot_a`（1.953s，exit 0）与 `reboot`（0.015s，exit 0）均成功；等待约 25 秒上线后在 Windows 11 端实测 `HakiOS HakiOS phone` 以太网卡速率、ARP/IP 互通与 ICS 共享 WLAN 上网。


### [2026-12-30 / Stage 6.14 修复 USB CDC-NCM EP1 单槽通知覆盖导致“网络电缆被拔出”的问题（flip-bl-chg-tfa74-ncm2-600）刷机] 变更与验证记录
- 前轮诊断（`ncm-600` 跑满 667 秒零 panic 干净回返）：
  - Windows `Get-NetAdapter` 显示 `HakiOS HakiOS phone` 的 `Status=Disconnected / LinkSpeed=0 bps / MediaConnectionState=Unknown`（网络电缆被拔出）；
  - 根因定位：`mtk_usb.c` 中 `ep1_notify()` 仅为单槽缓冲区 `ep1_msg[16]`，`ep2_enable()` 连续调用 `ep1_report_link(true)` 与 `ep1_report_speed(480M, 480M)` 时，后者直接覆盖丢失了 `NETWORK_CONNECTION(1)`。
- 改动文件与范围：
  - 修改 `~/hakios-work/xnu-12377-hakios/bsd/dev/board/mtk_usb.c`：将 EP1 中断通知缓冲升级为 4 槽 FIFO 队列（`ep1_q[4][16]`），并在 `ep2_enable()` 中依次入队 `CONNECTION_SPEED_CHANGE (480 Mbps)` 与 `NETWORK_CONNECTION(1)`；
  - 增量编译 `mach.development.bcm2837`（19,296,480 B，零警告零错误），打包并全项校验 `<WORK_ROOT>/rubens-hakios-ios27-dsu-mali610-metal-flip-bl-chg-tfa74-ncm2-600.img`（`ksz=23712663 / 22.61 MB`）。
- 实机结果：唯一设备 `<DEVICE_SERIAL>`（`current-slot: a`），`flash boot_a`（1.984s，exit 0）与 `reboot`（0.015s，exit 0）均成功；等待开机后在 Windows 11 端复核 `以太网` 状态切为 `Up / 480 Mbps` 并实测 Safari 联网。


### [2026-12-30 / Stage 6.15 新增 IOKit HakiosEthernetStart 发布 IONetworkInterface 以唤醒 iOS configd 有线 DHCP（flip-bl-chg-tfa74-eth-600）刷机] 变更与验证记录
- 前轮验证（`ncm2-600` 跑满 667 秒零 panic 干净回返）：
  - EP1 4 槽 FIFO 修复立即生效，Windows 端 `以太网 (HakiOS HakiOS phone)` 红叉消失并切为 `Status=Up / MediaConnectionState=Connected / IP=192.168.137.1/24`，Windows 主动发出 37 个广播包（`28,715 B`），但手机端未发回包（`ReceivedBytes=0`）；
  - 根因定位：`mtk_usb.c` 挂载 `en0` 时 `.wireless=false`，`net.c` 仅在 `wireless==true` 时调用 `HakiosWLANStart()` 发布 IOKit `IONetworkInterface`，导致 iOS 27.2 `SystemConfiguration` / `configd` 看不见 `en0`、不会拉起接口发起 DHCP。
- 改动文件与范围：
  - `iokit/Kernel/BoardWLAN.cpp`：新增 `HakiosEthernetStart()` 发布 `IOEthernetController` → `IONetworkInterface`（`IOInterfaceName="en0"`、`BSD Name="en0"`、`IOInterfaceType=6`、`IOPrimaryInterface=true`）；
  - `bsd/dev/board/net.c`：在非无线分支调用 `HakiosEthernetStart()`；
  - `bsd/dev/board/mtk_usb.c`：`ep2_enable()` 调整为先入队 `NETWORK_CONNECTION(1)` 再入队 `CONNECTION_SPEED_CHANGE (480M)`；
  - 增量编译 `mach.development.bcm2837`（19,296,568 B，零警告零错误），打包并全项校验 `<WORK_ROOT>/rubens-hakios-ios27-dsu-mali610-metal-flip-bl-chg-tfa74-eth-600.img`（`ksz=23712867 / 22.61 MB`）。
- 实机结果：唯一设备 `<DEVICE_SERIAL>`（`current-slot: a`），`flash boot_a`（1.986s，exit 0）与 `reboot`（0.016s，exit 0）均成功；等待开机进桌面后核验 iOS 设置中出现以太网、Windows 端 `ReceivedBytes > 0` 及 Safari 联网。


### [2026-12-30 / Stage 6.16 里程碑：USB CDC-NCM 有线网卡实锤拿通 DHCP (192.168.137.69) 与公网 DNS，恢复 EP1 顺序复测全通上网（flip-bl-chg-tfa74-net-600）刷机] 变更与验证记录
- 前轮验证（`eth-600` 跑满 667 秒零 panic 干净回返）：
  - **史诗级突破**：图 2 内核日志实锤 `en0` 已通过 Windows 11 ICS 成功完成 DHCP 握手拿到 **`192.168.137.69`**，并解析出真实公网 Apple IP（`17.157.64.79:443`、`17.23.96.10:443`），`akd[140]` 已向 `en0` 发出真实外网 TCP SYN，Safari 提示从“未连接互联网”变为“服务器停止响应”；
  - 仅因 `eth-600` 临时颠倒了 EP1 顺序导致 Windows 侧状态回落至 `Disconnected`，本轮恢复已验证的 `SPEED_CHANGE → NETWORK_CONNECTION(1)` 顺序。
- 改动文件与范围：
  - `bsd/dev/board/mtk_usb.c`：`ep2_enable()` 恢复先 `ep1_report_speed(480000000u, 480000000u)` 后 `ep1_report_link(true)`；
  - 增量编译 `mach.development.bcm2837`（19,296,568 B，零警告零错误），打包并全项校验 `<WORK_ROOT>/rubens-hakios-ios27-dsu-mali610-metal-flip-bl-chg-tfa74-net-600.img`（`ksz=23712864 / 22.61 MB`）。
- 实机结果：唯一设备 `<DEVICE_SERIAL>`（`current-slot: a`），`flash boot_a`（2.013s，exit 0）与 `reboot`（0.015s，exit 0）均成功；等待开机进桌面后实测 Safari 加载公网网页与 Windows 双向收发包/ping。


### [2026-12-30 / Stage 6.16 史诗级里程碑：Redmi K50 真机 iOS 27.2 通过 Windows 11 原生免驱 USB CDC-NCM 网卡成功访问公网（Safari 加载百度实锤）！] 验证记录
- 实机验证镜像：`<WORK_ROOT>/rubens-hakios-ios27-dsu-mali610-metal-flip-bl-chg-tfa74-net-600.img`
- 实机验证结果：
  - Windows 11 原生 `usbncm.inf` (`UsbNcm.sys`) 免驱识别 `HakiOS HakiOS phone`，EP1 4 槽 FIFO（`SPEED_CHANGE → NETWORK_CONNECTION(1)`）稳定保持 `Status: Up / Connected`；
  - `HakiosEthernetStart()` 在 IOKit 发布 `IOEthernetController → IONetworkInterface (en0)`，iOS 27.2 `configd` 自动通过 Windows ICS 获取 `192.168.137.x` IP 与 DNS；
  - **真机 Safari 成功加载 `www.baidu.com` 页面**（图片/布局完整显示；网页中文文字显示 `[?]` 方块系精简版 `system27.apfs` 未包含 `PingFang.ttc` 中文字体所致）；
  - 手机已正常回返至 `fastboot`。

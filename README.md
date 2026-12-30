# Redmi K50 (`rubens` / MT6895) — HakiOS + iOS 27.2 Mali-G610 MC6 全栈 Metal 适配

本项目收录了在 **Xiaomi Redmi K50（代号 `rubens`，联发科 MT6895 / 天玑 8100，8 GB LPDDR5，256 GB UFS 3.1）** 上，通过 Android DSU（无损分区）引导 **HakiOS（XNU `xnu-12377.121.6`）+ iOS 27.2（Build `24B119`）** 并跑通 **Mali-G610 MC6 全栈 Metal 硬件加速** 的内核补丁、板级驱动源码、用户态适配补丁、构建打包脚本与排障文档。

> **开源合规声明**
> 本仓库**仅包含**自研/移植的开源内核补丁、板级驱动源码、构建打包脚本与脱敏文档。
> 本仓库**不包含且严禁提交**任何以下闭源或受版权保护的文件：
> - 联发科/小米闭源 GPU 固件（`mali_csffw.bin` 及由其生成的 `hakios_mali_fw.h`）；
> - Apple iOS 系统镜像（IPSW / `system*.apfs`）与任何提取自 iOS 的 `.metallib` / 框架二进制；
> - 任何原厂 Android 分区镜像（`boot_a.img`、`vendor_boot`、`vbmeta` 等）与成品刷机 `.img`。
>
> 请务必在本地从你**个人合法拥有**的设备上自行提取上述资产后，再按下方流程本地构建。

---

## 一、真机适配成果一览

| 模块 | 状态 | 实机实测数据 / 关键结论 |
| :--- | :--- | :--- |
| 启动与存储 | 已打通 | Android Boot v4 + XNUP 载荷，UFS 3.1 + DSU 无损 APFS 系统卷，不破坏原厂 Android 分区 |
| 多核 SMP 与 CPU 提频 | 已打通 | 全 8 核（4×A55 + 4×A78）上线；通过 MT6895 CSRAM 工厂 LUT（不碰 PMIC）将大核由 `1399/499 MHz` 拉至满血 **`2849 MHz`**，小核 **`1999 MHz`** |
| LPDDR5 内存带宽 | 已打通 | 通过 MTK TF-A 官方安全 SMC（`0xc2000506` `MTK_SIP_DVFSRC_INIT` + `SW_REQ[15:12]=7`）锁定 **`6400 MT/s` (OPP 26)** |
| Mali-G610 MC6 GPU | 已打通 | GPUEB 托管上电 + CSF MCU v1.1.0 + `mali_opp=0` 满血 **`880 / 852 MHz`**，6 个 Shader Core 全开（`0x130013`），L2 缓存全开 |
| 全栈 Metal 渲染 | 已打通 | Apple Metal → `HakiosMetal.bundle` → `metal2vulkan` → Mesa 26.1.0 `PanVK` → `libdrm_darwin` → `HakiosMali610` → Mali-G610 MC6；桌面 Liquid Glass 毛玻璃正常渲染 |
| 2K AMOLED 显示同步 | 已打通 | 修复 Mali fence / D-Cache / `fbReading` / `fb_inuse` / `SwapWait`；实现 **MT6895 双管线 `OVL1_2L` 双缓冲翻页 + 异步 TE 提交线程（`mtk_flip=1`）**，`in the driver` 由 `14.82 ms` 降至 **`1.76–2.44 ms`**（提速 6.9×），`pre_idle=0 us`，桌面滑动峰值 **`38.1 FPS`**，零撕裂零闪烁，回返无锁归位 Buffer A |
| AMOLED 硬件背光与息屏 | 已打通 | 反汇编原厂 `lk.img` 实锤三星 E4 `l11a` 面板采用 **MIPI DCS `0x51` LP Long Write (`0x02`) + 11-bit (`0..2047`)**；内核接入 `BL_DCS`（`backlight=2 bl_hs=0`，保持 `bb=0` 零软拷贝损耗），用户态升级 `libhakios-brightness.dylib`（`arm64e`）；控制中心/设置亮度滑条实时平滑调光，电源键实现真正 AMOLED 息屏与唤醒 |
| 电池电量与充电监控 | 已打通 | MT6895 8-bit `DATA_PORT` SMBus I2C 只读轮询 `BQ28Z610 (i2c-7 0x55)` 9 项参数与 `MT6375 (i2c-5 0x34)` 充电状态，经 `HakiosBattery (IOPMPowerSource)` 上报；实测电量、电压、电流、温度、循环与满充容量精准吻合真机，拔插充电线 0.3 秒实时响应 |
| USB CDC-NCM 有线联网 | 已打通 | 移植 MT6895 USB MTU3 驱动并新增 **Windows 11 原生免驱 CDC-NCM (`usb=3`, NTB-16 双向封解包 + EP1 4 槽 FIFO 通知队列)** 与 IOKit `HakiosEthernetStart()`（`IOEthernetController → IONetworkInterface`）；Windows 11 `usbncm.inf` 零驱动识别 `HakiOS HakiOS phone`，配合 ICS 共享 WLAN 后 iOS 27.2 自动 DHCP 获 `192.168.137.x`，**Safari 成功访问公网**，回返无锁断连无缝交还 fastboot |
| 双立体声扬声器出声 | 已打通 | 移植 MT6895 AFE DL1 32 KB Audio SRAM DMA（`SMC 0xc2000517`，全对齐 32-bit MMIO 读写避开 `dc zva` 异常）+ I2S3（`GPIO21/22/24 mode 1`）+ **双 NXP/Goodix TFA9874 (`REV=0x0c74`, `i2c-6 0x34/0x35`)** CoreAudio Sink 驱动（`sound=1`，含 `REV` 安全门卫与 `-12 dB` 上限）；真机铃声与锁屏音正常出声 |
| 触控与按键 | 已打通 | MT6895 FocalTech 触控（含加锁 PMIF 桥接）与物理按键正常 |

---

## 二、仓库结构

```text
.
├── .gitignore                          # 强制忽略所有闭源固件、.metallib、镜像与本地敏感文件
├── README.md                           # 本说明文档
├── docs/
│   └── BRINGUP_LOG.md                  # 完整脱敏版真机点亮、踩坑与性能调优记录
├── kernel/
│   └── board/                          # MT6895 / rubens 板级驱动源码（不含 hakios_mali_fw.h）
│       ├── bsd/sys/hakios.pmif.h
│       ├── bsd/dev/board/mtk_pmif_bridge.c
│       ├── bsd/dev/board/mtk_fts.c
│       ├── bsd/dev/board/mtk_mali_probe.c
│       ├── bsd/dev/board/hakios.mali610.c
│       ├── bsd/dev/board/mtk_usb.c     # MT6895 USB MTU3 CDC-ECM/NCM (usb=2/3) 驱动与无锁断连
│       ├── bsd/dev/board/mtk_speaker.c # MT6895 AFE DL1 SRAM + I2S3 + 双 TFA9874 (0x0c74) CoreAudio 驱动
│       └── iokit/Kernel/hakios.mali610.cpp
├── patches/
│   ├── xnu/
│   │   └── 0001-rubens-mt6895-xnu-full.patch
│   └── userland/
│       ├── 0001-panvk-framebuffer-fetch-and-host-align.patch
│       ├── 0002-metal-frontend-log-ratelimit-and-heap-headroom.patch
│       ├── 0003-inject-sb-24b119-siri-orb-and-mali610.patch
│       ├── HakiosMetalPlugin.mm
│       └── inject_brightness.c         # iOS 27.2 原生硬件亮度滑条与息屏注入源码
└── scripts/
    ├── gen_mali_fw_header.py           # 由本地 mali_csffw.bin 生成 hakios_mali_fw.h
    ├── stage_apple_metallibs.sh        # 从本地 iOS rootfs 拷贝缺失 .metallib 至 flashboot 树
    ├── patch_arm64e_and_sign.py        # 标记 Mach-O arm64e (0x80000002) 并执行 ldid -S 签名
    ├── pack_and_verify_boot_v4.py      # 打包并执行 XNUP cmdline 尾 NUL + Android Boot v4 严格校验
    └── audit_open_source_compliance.py # 提交前开源合规与隐私脱敏自动化审计脚本
```

---

## 三、核心技术要点与排坑总结

1. **`arm64` vs `arm64e` 系统进程静默拒载**：iOS 27.2 系统进程均为 `arm64e (cpusubtype=0x80000002, caps: PAC00)`，所有由系统进程加载的插件/动态库（`HakiosMetal`、`libvulkan_panfrost.dylib`）均须将 Mach-O offset 8 修改为 `0x80000002`，并在**改头之后**重新执行 `ldid -S` 签名（使用 `scripts/patch_arm64e_and_sign.py`）。
2. **PanVK 缺失两处关键 hunk**：Mesa 26.1.0 合并补丁时易漏 `.EXT_rasterization_order_attachment_access = true`（缺少会导致 `QuartzCore` 编译 `luma_boost_lph` 触发 `FramebufferFetch` 报错致 `backboardd` 中止）与 `.minImportedHostPointerAlignment = 4096`。
3. **裁剪版系统卷缺失 `.metallib` 的免重刷方案**：`RenderBox.framework/default.metallib`、`NanoUniverse.framework/*.metallib` 等在未加 `--metal` 裁剪时会缺失，导致 `SpringBoard` 或 `AegirPoster` 触发 `SIGABRT`。本方案通过 `HakiosMetalPlugin.mm` 对 `NSBundle` 做无侵入回退，从 `/hakios/lib/metallib/` 自动加载（注意不要放入 `RenderBox.framework/archive.metallib`，避免 `metal2vulkan` 拒绝 Apple 专有二进制缓存格式）。
4. **2K Command Mode AMOLED 双缓冲与硬件背光突破**：
   - 双缓冲翻页（`mtk_flip=1`）：利用 `OVL1_2L` 双缓冲 + 后台异步 TE 提交线程，将 `in the driver` 由 `14.82 ms` 降至 `1.76–2.44 ms`（`pre_idle=0 us`，滑动峰值 `38.1 FPS`）；回返关抢占阶段由无锁 `mt6895DisplayQuiesce()` 将 `OVL1_2L` 归位至 Buffer A，避免 `XNULOADER` 日志画面定格。
   - 原生硬件背光与息屏（`backlight=2 bl_hs=0`）：禁用 `HAKIOS_BACKLIGHT_SOFT` 18.4 MB 离屏拷贝，改用 MIPI DCS `0x51` LP Long Write (`0x02`) + 11-bit (`0..2047`) 直接调光；配套 `patches/userland/inject_brightness.c`（`arm64e` + `ldid -S`）拦截 `CBBrightnessControlAvailable -> YES`、`CFDictionary` 与 `BKDisplayBrightnessController`，打通亮度滑条与真正 AMOLED 息屏。
5. **电池电量、USB MTU3 与双 TFA9874 (`0x0c74`) 扬声器排坑要点**：
   - 电池/充电（`battery=1`）：电脑 USB 500 mA 下满血整机净电流为负，`BQ28Z610` 恒报 `DSG=1`，须以 `MT6375 (i2c-5 0x34)` 的 `0x34/0xe0` 作为外接电源与充电状态主判据。
   - USB CDC-NCM 有线联网（`usb=3`）：Windows 11 原生内置 `usbncm.inf`（不含 `usbecm.inf`），须使用 IAD + 94 字节 NCM 描述符 + NTB-16 双向封解包，且 EP1 中断通知须用多槽 FIFO 按 **`CONNECTION_SPEED_CHANGE → NETWORK_CONNECTION(1)`** 顺序完整送达才能消除“网络电缆被拔出”；同时须通过 `HakiosEthernetStart()` 在 IOKit 发布 `IOEthernetController → IONetworkInterface (en0)`，iOS `configd` 才会自动拉起 `en0` 跑 DHCP 联网。
   - 双 TFA9874 扬声器（`sound=1`）：Redmi K50 板载芯片 `REV=0x0c74`（TFA9874，非 TFA9873 `0x0b73`），须按 `tfa9874_specific (0x0c74)` 与 `tfa9874_tfafieldnames.h` 配置（先 `TDME=0`、`REFCKSEL=0`，写完 TDM 几何与槽位后再 `TDME=1`，状态查 `0x11`）；同时必须将 `GPIO21/22/24` 切至 `mode 1` (`I2S3`)，且对 `ml_io_map_wcomb` 映射的 Audio SRAM 禁用 `bzero`/`memcpy`（改用 32-bit 对齐 `volatile` 访存，规避 ARM64 设备内存 `dc zva` 对齐异常）。
   - 关抢占 `quiesce` 铁律：`loader_return()` 处于关抢占上下文，所有显示归位、背光恢复、USB 断连与扬声器静音必须纯寄存器无锁忙等并设超时上限。
6. **MT6895 硬件三件套安全提频**：
   - GPU：`mali_opp=0` 交由原厂 GPUEB 固件自动调压提频至 880/852 MHz（严禁在 GPUEB 上电后再手动操作 SPM `MFG1..12`）；
   - CPU：`cpufreq_mhz=2850` 校验 MCUSYS CSRAM 魔数 `0x55aa55aa` 后纯查工厂 LUT 写 `PERF_STATE`，不触碰 PMIC；
   - LPDDR5：`dvfsrc=2 dvfsrc_dram=7` 调用 MTK TF-A 官方 SMC `MTK_SIP_DVFSRC_INIT` 锁定 6400 MT/s。
7. **必须启用 `SCTLR_UCT_ENABLED` 与 `mali_low=0`**：前者消除 Mesa 读 `CTR_EL0` 的 `SIGILL`，后者避免踩踏 `0x50000000` UEFI FD 内存区。

---

## 四、本地构建与刷机指引

### 1. 准备私有闭源资产（仅存本地，切勿放进本仓库）
1. 从你个人 Redmi K50 的 `vendor_a.img` 中提取 `mali_csffw.bin`，生成内核头文件：
   ```bash
   python3 scripts/gen_mali_fw_header.py /path/to/mali_csffw.bin <XNU_SRC>/bsd/dev/board/hakios_mali_fw.h
   ```
2. 从你本地合法解包的 iOS 27.2 rootfs 提取所需 `.metallib` 至 flashboot 树：
   ```bash
   bash scripts/stage_apple_metallibs.sh /path/to/ios27/rootfs /path/to/flashboot-tree
   ```

### 2. 应用补丁并编译内核与用户态
1. 将 `kernel/board/` 复制进 `<XNU_SRC>` 并应用 `patches/xnu/0001-rubens-mt6895-xnu-full.patch`，增量编译 `BOARD=rubens` 内核。
2. 对 Mesa PanVK、MaliMetal 前端与 `inject_sb.c` 应用 `patches/userland/` 中的补丁并交叉编译，再对 `HakiosMetal` 与 `libvulkan_panfrost.dylib` 执行：
   ```bash
   python3 scripts/patch_arm64e_and_sign.py --ldid /path/to/ldid /path/to/HakiosMetal
   ```

### 3. 打包校验与安全刷入
```bash
python3 scripts/pack_and_verify_boot_v4.py \
  --hakios-tools /path/to/hakios-xnu-kernel/tools \
  --magiskboot /path/to/magiskboot \
  --stock-boot /path/to/backup/boot_a.img \
  --base-kernel /path/to/base/kernel \
  --base-ramdisk-cpio /path/to/base/ramdisk.cpio \
  --xnu <XNU_SRC>/BUILD/obj/mach.development.bcm2837 \
  --flashboot-apfs /path/to/flashboot-release.apfs \
  --output /path/to/rubens-hakios-release.img
```

> **刷机安全红线**
> - 刷机前务必备份原厂 `boot_a.img`；
> - **仅刷写 `boot_a`**，严禁修改 `lk_a` / `lk_b`；
> - 随时可在 fastboot 下执行 `fastboot flash boot_a /path/to/backup/boot_a.img && fastboot reboot` 零损恢复原厂 Android。

### 4. 提交至 GitHub 前执行合规审计
```bash
python3 scripts/audit_open_source_compliance.py
```

---

## 五、致谢与参考

- 上游 **HakiOS** 与 **XNU** 社区
- 同 SoC（MT6895）参考实现 `hakios-xaga`
- **Mesa PanVK** 与 **MaliMetal (`metal2vulkan`)** 开源项目

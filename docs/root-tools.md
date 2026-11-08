# 紧凑自动 Root

入口为 **秋白工作室 → Root 工具**，复用 296 × 452 控制中心。粘贴当前系统完整 ROM ZIP 或 `payload.bin` 的 HTTP(S) 直链，选择管理器后开始。APatch 无需设置或输入密钥。

## 自动步骤

已配置签名公钥和同步服务时，列表会增加每类管理器的「自动（最新兼容）」以及可手选的已发布版本。客户端通过签名清单选择配套 APK、Windows 工具和对应 KMI 的模块；自动项在读取设备后确定版本，一次任务固定使用该资源快照。包括官方开发测试版，不能把「最新兼容」理解为所有新构建均已适配。部署方法见 [Root 资源自动同步](root-resource-sync.md)。当前仓库的公钥列表默认留空，尚未配置时页面明确提示并继续使用原来的类型文件夹。

1. 锁定设备选择器中的序列号，独占设备通道，等待后台查询退出。
2. 在 ADB 中读取 `uname -r`、ABI、产品代号、系统指纹和可读的 boot/init_boot 分区名称；槽位信息仅用于备份记录，不参与刷写目标选择或拦截。仅支持 arm64。Fastboot 无法读取内核，必须先在此页识别同一序列号的 ADB 设备；记录仅保存在本次程序会话中。
3. 按设备实际内核版本确定唯一修补目标：内核大于等于 5.15 时选 init_boot，小于等于 5.10 时选 boot；APatch 始终选 boot。5.11–5.14 或无法识别的内核不自动选择分区（APatch 除外）。交叉检查设备分区表后，通过 HTTP Range 只提取目标镜像，不再同时提取 boot 和 init_boot。支持完整 Payload、存储方式嵌入 Payload 的 ZIP，以及根目录/`images/` 下直接包含镜像的 ZIP。安装包缺少目标、目标为空或重复、目标包含增量操作、不支持 Range、校验失败时停止，不回退为另一分区，也不自动下载整包。
4. ZIP 中有 OTA 元数据时核对产品代号及当前系统指纹。所有目标都检查 Android boot header、尺寸、Payload 哈希或 ZIP CRC；非 APatch 还要求原始 ramdisk。修补 boot 时继续核对镜像中的完整内核版本字符串，跳过 `Linux version %s (%s)` 等格式模板，只识别真实的数字版本及构建横幅；无法读取、出现多个不同版本或与设备不同时停止，并显示设备和镜像的完整版本。init_boot 不包含内核，不会为读取内核额外提取 boot；保留可用 ROM 元数据、镜像布局及完整性检查，ROM 没有版本元数据时明确记录日志，此时无法核对完整内核版本或系统指纹。
5. 从 OpenList 访客 API `/A秋白工作室/Root管理器/root管理器` 读取类型文件夹及其 APK，按实际子目录路径获取下载地址。工具和 APK 下载有长度限制、超时、取消和有限重试。不会执行 APK 内脚本。Windows 本机修补使用显式命令参数；APatch 不传密钥参数，使用 kptools 默认的空 root-key 模式。
6. ADB 自动重启 Bootloader；Fastboot 直接检查；fastbootd 先切回 Bootloader。验证序列号、产品代号与 `is-userspace`，写入前复核修补镜像哈希。直接执行 `fastboot -s <序列号> flash init_boot <修补镜像>`（修补 boot 时使用 `flash boot`），不追加 `_a/_b`，不查询 `has-slot` 或 `current-slot`，由 Fastboot 处理目标槽位。目标分区大小可读取时核对镜像尺寸；明确返回变量不存在/不支持或成功返回空值时继续交由刷入命令判定，USB、超时和权限等查询失败仍停止。不修改活动槽、不关闭 AVB、不自动解锁。自动 Root 不读取或判断 Android 的 `ro.boot.flash.locked` 和 Fastboot 的 `unlocked`，直接尝试刷入；是否允许写入由设备处理，拒绝时显示 Fastboot 原始错误，停止后续重启与 APK 安装，不自动重试。
7. 刷写成功后重启，等待同一序列号的 Android 完成启动并安装选定 APK。完成提示表示镜像刷入和 APK 安装完成；Root 授权状态仍应在管理器中检查。

取消在主机准备、模式等待和普通命令阶段生效；刷写阶段禁用取消，避免主动中断写入。刷写失败不自动重试。任务期间继续遵循全局设备互斥和应用退出保护。

## 云端自动更新与类型文件夹

APK 按类型上传到 `/A秋白工作室/Root管理器/root管理器` 的一级子文件夹，文件夹名不区分大小写。使用现有 `Alpha`、`Apatch`、`KernelSu`、`Sukisu`；需要 Magisk 时可新增 `Magisk`。程序按文件夹决定管理器类型，APK 可保留原始文件名，无需统一重命名。例如：

```text
root管理器/
  Alpha/alpha_30700.apk
  Apatch/APatch_11282_e8e4651_HEAD-release-signed.apk
  KernelSu/KernelSU_v3.3.1-24-g528bafc5_32704-release.apk
  Sukisu/SukiSU_v4.3.0-r2_41150-release.apk
  Magisk/Magisk-v28.1.apk
```

只读取这些类型文件夹直接包含的 APK，忽略未知文件夹、根目录直放 APK 和更深子目录，不再扫描旧的上级目录。一个类型可保留多个 APK；不同文件夹里的同名 APK 独立显示与下载，刷新按完整云端路径保留选择。Root 页面每次显示立即读取列表，空闲且可见时每 15 秒静默检查一次；隐藏或正在 Root 时暂停。展开下拉框时延后应用更新；任一目录读取失败保留上次完整列表，成功空目录则清空列表。支持逐目录分页，全轮最多 1000 个目录条目。

每轮首先尝试 OpenList 强制刷新；服务端明确返回 `403 / Refresh without permission` 时回退普通读取，并在刷新按钮提示缓存限制。自动检查不等于服务端即时推送：要在上传后约 15 秒显示，云端目录缓存须已更新，或允许该目录刷新；程序不包含管理员凭据，也不修改云端权限。

无需给游客开放“写入内容”权限。OpenList v4.2.9 可在管理后台的“存储 → 编辑对应存储 → 缓存过期（分钟）”设为 `0` 并保存，让 OpenList 目录缓存立即过期，保存时也会清除该存储已有目录缓存。此设置作用于整个存储，上游网盘自身的缓存仍可能造成延迟；若要只调整 Root 管理器目录，应按存储内部路径配置自定义缓存策略。

此前的 `类型_v版本号_版本代码-渠道.apk` 规范仍可用于补充显示版本、版本代码与渠道，但不是上传要求。若使用规范名，版本号和版本代码按 APK 的实际信息填写，渠道例如 `release`、`beta`、`debug`，版本后缀可保留 `-rc1`、`-beta1`、`-r2` 等。

| 类型 | 命名格式示例（不表示最新版本） |
| --- | --- |
| Magisk | `Magisk_v28.1_28100-release.apk` |
| alpha | `alpha_v28.1_28101-release.apk` |
| KernelSU | `KernelSU_v3.3.1_32680-release.apk` |
| SukiSU | `SukiSU_v4.3.0-r2_41150-release.apk` |
| APatch | `APatch_v0.11.2_11282-release.apk` |

KernelSU 管理器不再按 APK 版本号或版本代码拦截，`32704` 可直接选择；上传后列表刷新即可使用，也可在 `KernelSu` 文件夹保留原名或重命名。下载时检查 APK ZIP 结构与 `AndroidManifest.xml`，不再要求与官方 `32680` APK 的 SHA-256 一致。明显属于其他类型或未适配分支的文件仍会显示未适配。SukiSU 继续只接受下表中的官方版本，重命名后仍会在下载时比较官方 APK 的 SHA-256。云端完整路径决定下载身份，避免同名文件串用。

手动云端条目保持兼容：KernelSU 管理器 APK 来自所选云端文件，模块和 ksuinit 固定使用 KernelSU `v3.3.1` 发布，并按设备 KMI 下载模块。只上传 APK 不会自动更新这类条目的 LKM、ksuinit 或 Windows 修补工具。签名清单中的自动发布条目则使用清单指定的完整配套版本；KSU、SukiSU 的 APK、模块与初始化文件按发布或构建绑定，Windows 引擎记录独立来源。每次开始会重新生成修补镜像，已保存的旧镜像不会改变。

## 已适配的管理器

| 管理器 | 适配条件 |
| --- | --- |
| Magisk / alpha | arm64 APK 内含当前 `magisk`、`magiskinit`、`init-ld` 与所需资源；只接受标准 boot/init_boot、有原始 ramdisk 的布局。保留原 kernel/DTB 和加密/verity 设置，不支持需要厂商专用 kernel 修改的安装方案。 |
| KernelSU | 管理器 APK 不限制版本代码，支持选择 `32704` 等版本；保留解析出的实际版本信息。修补独立使用固定 `v3.3.1` 的模块和 ksuinit，需要可识别且该发布提供模块的 KMI。 |
| SukiSU | 对应官方 `SukiSU_v4.3.0-r2_41150-release.apk`，不依赖云端文件名，与该发布 APK 对照；使用该 tag 的模块和 ksuinit，经 Windows ksud 的显式 `-m` / `-i` 参数打包。 |
| APatch | 始终修补 boot，无需设置或输入密钥，使用工具默认的空 root-key 模式。APK 自带 kpimg 必须与固定 Windows kptools 的 `d09` 版本一致，内核须启用 `CONFIG_KALLSYMS=y` 和 `CONFIG_KALLSYMS_ALL=y`。 |
| KernelSU Next / vivo-iQOO 分支及未知 APK | 仍展示云端文件和未适配说明，禁止开始，避免混用其他分支的模块。 |

新增 LKM 版本须先适配和验证对应 release，不能只修改 APK 文件名正则。SukiSU 云端内容与固定官方 APK 不一致时会拒绝；下载不到匹配 KMI 的模块时也会停止。此功能不保证所有厂商 Bootloader 的 `getvar` 实现均兼容。

## 工具来源和许可

原始工具下载物按 SHA-256 缓存于 `下载根/Root/tools-cache/`，命中也重新校验，复制到本次任务暂存目录后执行；暂存副本结束后清除，缓存保留。自动发布条目优先使用国内网盘直链；公开官方备用源必须取得相同大小和哈希的文件。旧手动条目的 Windows 工具仍使用下表固定来源，首次下载后也会缓存。源码仓库和主程序没有新增这些第三方二进制，未直接复制 VioletToolBox 的 GPL 实现。

| 工具 | 下载来源 | 下载文件 SHA-256 |
| --- | --- | --- |
| magiskboot Windows x64 端口 | [PinNaCode/magiskboot_build，last-ci，e159716 Windows UCRT x64](https://github.com/PinNaCode/magiskboot_build/releases/tag/last-ci)；[对应源代码归档](https://github.com/PinNaCode/magiskboot_build/releases/download/last-ci/magiskboot_b22b6a4_27002-src.tar.xz)，[Magisk 上游 GPL-3.0](https://github.com/topjohnwu/Magisk) | `c46497e35823cf1336a0b3b3b224fd7e08b084476544ba8a8c2515b9de664808` |
| ksud Windows GNU x64 | [KernelSU v3.3.1](https://github.com/tiann/KernelSU/releases/tag/v3.3.1)，[GPL 源代码](https://github.com/tiann/KernelSU/tree/v3.3.1/userspace/ksud) | `c259b0111a4fc6ab21f0f1a6d56b66cf87b377e3f87325340c8221fff904b88f` |
| kptools Windows/MSYS2 | [KernelPatch 0.13.9](https://github.com/bmax121/KernelPatch/releases/tag/0.13.9)，[GPL 源代码和许可](https://github.com/bmax121/KernelPatch/tree/0.13.9)；归档包含匹配 MSYS DLL | `a65fbd0acb34a2e1e775184a50275437496669ce48cd1541b954d9336a194bd6` |

上表和 SukiSU [v4.3.0-r2](https://github.com/SukiSU-Ultra/SukiSU-Ultra/releases/tag/v4.3.0-r2) 是旧手动条目的固定资源。自动发布条目的实际版本、来源和哈希记录在签名清单与备份 `manifest.json` 中，不受旧 SukiSU 文件名白名单限制。自动同步只发布通过验证的完整资源，接口或格式变化时保留旧版；APatch 在运行时仍检查 kpimg、Windows 工具和清单声明的 KernelPatch 版本一致。

## 保存和验证

每次操作生成独立的 `下载根/Root/yyyyMMdd-HHmmss-随机值/`，通过页面「备份」按钮打开。`original/` 只保存本次目标分区的原始镜像，以及安装包中可用的 OTA 元数据；同时保留修补镜像、所选 APK 和 `manifest.json`（设备、版本、分区、槽位、管理器云端路径及 SHA-256）。LKM 修补另记录 `lkm` 对象中的实际资源 tag、`moduleSha256` 与 `initSha256`，便于区分管理器 APK 和镜像中的修补资源；不记录下载直链或访问签名。失败时也保留已完成的原始镜像。

`tests/roottests.pro` 使用本测试程序的 ADB/Fastboot 替身，覆盖识别、ADB/Fastboot/fastbootd 路径、隐藏或无法查询 BL 状态时继续刷写、设备实际拒写时的错误返回、设备身份、无后缀分区刷写、镜像大小/哈希、刷写/安装失败、取消/互斥和紧凑界面；本地 HTTP 替身验证类型文件夹、同名 APK、目录刷新权限回退、分页和异常响应，以及 ZIP/Payload 只提取目标镜像、缺目标停止和元数据不匹配拒绝。界面测试验证自动刷新、完整路径选择保留、KernelSU `32704` 可选和 APatch 直接开始。资源计划测试验证新旧及重命名的 KernelSU APK 使用相同的固定 LKM 发布，并保留 SukiSU 版本及分支/类型检查。测试执行前把 TEMP、TMP、工作目录指向项目独立 TEMP 子目录。

可选本机修补集成测试通过 `ORANGE_ROOT_HOST_TOOLS` 指定任务隔离目录，放入已校验工具及 APK 资源，使用合成 init_boot 执行真实 Magisk、KernelSU 和 SukiSU 修补，验证生成镜像及重复修补拒绝。未提供这些输入时明确跳过相应测试；模拟设备测试不代表真机 Root 兼容性认证。

APatch 无密钥修补集成测试另用 `ORANGE_ROOT_APATCH_FIXTURE` 指定任务隔离目录，包含只读来源的 `boot.img` 副本、`assets/kpimg`、`kp/win/kptools.exe` 及配套 DLL。测试调用无密钥修补流程，检查镜像 header/OS 版本保留、SHA-256 改变，并重新解包验证 KernelPatch 的 `patched=true`；未提供夹具时明确跳过，不操作设备。

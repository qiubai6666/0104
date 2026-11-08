# Root 资源自动更新：单服务器版

现有 Debian 只运行一个 Python 同步程序和一个 systemd timer。它检查官方 Release，将完整资源上传到现有 OpenList 挂载的蓝奏云，再发布一个很小的签名索引。客户端通过 OpenList 解析网盘临时 HTTPS 直链，大文件不由 Debian 转发。

这份代码和安装向导已经提供，但云端尚未配置、未启用定时任务，也没有完成真实蓝奏云上传和国内下载测速。首次启用必须在你的服务器上完成一次 `check`，成功后才能运行 `enable`。

## 第一版范围

| 类型 | 自动更新内容 | 条件 |
| --- | --- | --- |
| Magisk | 官方 Release APK，以及 APK 内修补内容 | 包含预发布；排除 Debug、PR、混淆变体；APK 必须包含当前修补器需要的文件 |
| KernelSU | 同一 Release 的 APK、ARM64 初始化程序、各 KMI 模块 | ELF 架构及模块 vermagic 必须匹配；不按固定版本号拦截未来版本 |
| SukiSU | 同一 Release 的 APK、ARM64 初始化程序、各 KMI 模块 | 与 KSU 相同；缺少配套资源时保留上一套 |
| APatch | APK 与其中的 kpimg | 当前只接受与已验证 Windows kptools 配套的 KernelPatch 0.13.9 |
| Alpha | 原有手动上传目录 | 客户端继续刷新原目录列表，不由脚本自动抓取 |

不抓取 Actions 构建、PR、Debug、混淆变体，也不创建独立 GitHub 仓库。每种类型在最近 60 条 Release 中分别尝试最多 5 个正式版和预发布版候选，初次遇到第一个完整可用资源集即停止该渠道搜索。最新候选不完整时可回退较早的兼容 Release；仍不可用则继续使用之前已发布的资源，不把残缺资源设为默认。“最新兼容”在已经镜像的资源集中按设备 KMI 选择；第一版不会为初次部署穷举下载历史 Release 来补齐所有旧 KMI，之后会保留已经镜像的历史 KMI 资源。

Windows 的 magiskboot、ksud、kptools 固定为应用已验证的三个 SHA-256。升级管理器与 APK 内修补内容、LKM 模块、初始化程序，并不要求同时更换 Windows 引擎。脚本在 Debian 上做结构和配套验证，不执行 Windows 程序，也不宣称完成了 Windows 运行验证；客户端仍检查实际修补结果。未来 APatch kpimg 要求新引擎时会记录原因并保留前版，须先验证新引擎才能支持它。

镜像选择、APatch 无密钥修补、直接刷入目标分区沿用现有流程。脚本不接触用户原始镜像，也不连接或操作手机。

## 服务器首次配置

需要 Debian、systemd、Python 3.11+ 和 OpenSSL。使用现有 OpenList，不创建第二个实例。匿名 GitHub API 额度不足时再配置只读上游 token。

将本机 `scripts/root-resource-sync/` 整个目录上传到服务器 `/root/root-resource-sync/`。下面按 root 用户编写；普通用户在管理命令前加 `sudo`。先安装依赖并确认 Python 版本大于等于 3.11；不需要 pip 或虚拟环境：

```sh
apt update
apt install -y python3 openssl ca-certificates
python3 --version
cd /root/root-resource-sync
```

然后执行：

```sh
sh install.sh install
sh install.sh configure
```

安装过程保留已有配置、私钥和数据，不启动同步任务。`configure` 提示公网地址、本机 API 地址、清单地址及受限账号基础路径；密码或 token 通过隐藏输入保存到服务器本地。它自动完成首次密钥初始化；再次配置保留原有密钥与可选 GitHub token。默认目录：

若现有公网地址仍为 `http://62.234.117.45:5244`，首次配置可保留示例中的地址和基础路径，只填写新建的受限上传账号及密码。OpenList 的基础路径须按下一节设置；清单地址能否匿名读取由 `check` 验证。

| 路径 | 用途 |
| --- | --- |
| `/opt/orange-root-sync/` | 同步程序 |
| `/etc/orange-root-sync/config.json` | 本地和公网地址、目录配置 |
| `/etc/orange-root-sync/credentials.env` | OpenList 受限上传凭据、可选 GitHub token，仅服务器本地保存 |
| `/var/lib/orange-root-sync/` | 私钥、缓存、单进程锁、状态 |
| `/srv/orange-root-resources/` | 公开的小索引、公钥与客户端配置 |

安装器和 systemd 使用这些默认目录。更换目录时必须同时调整 service 的工作目录和 `ReadWritePaths`，不能只修改 JSON。

以后修改配置仍使用 `sh install.sh configure`。安装器会先暂停 timer；如果当前同步尚未结束，会提示等待后重试，不中断同步。修改完成后重新执行 `check` 和 `enable`，通过新配置的链路检查后恢复定时同步。

### OpenList 的两处设置

1. 在现有蓝奏云挂载内创建 `/A秋白工作室/Root管理器/auto-resources`。创建一个仅限这个目录的上传账号，允许浏览、下载、上传、新建目录和强制刷新，不需要管理员权限。它的 `base_path` 必须与 `openlistUserBasePath` 一致。访客需要能够解析这些资源的下载地址。
2. 增加一个本地文件存储挂载：OpenList 路径 `/root-resources`，本地路径 `/srv/orange-root-resources`。仅开放读取。OpenList 进程需要能读这个目录；若 OpenList 在容器中，须将该目录只读挂入容器，并在 OpenList 中填写容器内对应路径。

私有状态目录绝不能挂为公开目录；它包含签名私钥和缓存。脚本拒绝私有状态目录与公开目录相互包含。

`config.json` 中：

- `openlistLocalUrl` 是同机 API，默认 `http://127.0.0.1:5244`，登录和上传仅允许回环地址。
- `openlistUrl` 是国内客户端实际访问的 OpenList 公网根地址，例如 `http://62.234.117.45:5244`；不带子路径。
- `catalogUrl` 是公开小索引地址，示例为 `http://62.234.117.45:5244/d/root-resources/catalog-v1.json`。
- `openlistUserBasePath` 是受限账号的 OpenList 基础路径。脚本会将完整资源路径转换为该账号下的相对路径；索引内仍保存访客可用的完整路径。
- `cloudRoot` 固定为 `/A秋白工作室/Root管理器/auto-resources`。

`catalogUrl` 必须是长期可匿名读取的小 JSON 文件地址，不能粘贴带会过期的 `sign`、`token` 或其他查询参数的下载链接。示例 `/d/root-resources/...` 是否可读取决于现有 OpenList 权限和签名设置，安装器不会假定它已可用，`check` 会实际读取验证。若现有 OpenList 策略强制下载签名、无法提供这种固定地址，可用服务器已有的 Nginx/Caddy 等 Web 服务给 `/srv/orange-root-resources` 增加只读路径，并在 `configure` 中填写固定公开地址；不需要新起一个发布服务。`trust.json` 和 `catalog-v1.json` 必须能在该地址的同一目录下读取。

若使用现有 token 的账号，其基础路径是 `/`，应将 `openlistUserBasePath` 设为 `/`；更建议创建专用受限账号。

也可在服务器上用编辑器手动修改 `config.json`、`credentials.env`。凭据二选一填写 token 或账号密码：

```ini
ROOT_SYNC_OPENLIST_TOKEN=
ROOT_SYNC_OPENLIST_USER='受限账号'
ROOT_SYNC_OPENLIST_PASSWORD='在服务器本地填写'
ROOT_SYNC_GITHUB_TOKEN=
```

该文件由 root 读取，权限 `0600`。不要将真实密码写入源码、Git、终端参数或聊天；安装器不会回显它。公网配置文件不包含任何上传凭据。

### 初始化、验证、启用

```sh
sh install.sh check
sh install.sh enable
```

前面的 `configure` 已自动调用首次 `init`，生成 RSA-3072 私钥、公钥以及 `root-resource-config.json`。如果选择手动编辑配置，则先执行 `sh install.sh init`；`init` 不访问网盘，已有密钥时拒绝覆盖。

`check` 通过 systemd 加载服务器本地凭据，向网盘上传一个 32 KiB 的随机测试文件，再通过公网 OpenList 的游客接口获取临时直链，完整下载并校验真实字节数及 SHA-256。它同时验证访客的完整路径和下载权限，拒绝 HTTP 大文件地址、服务器代理地址，以及最终重定向回服务器的地址；也确认公网本地挂载能读取生成的公钥/索引。测试小文件留在网盘的 `auto-resources/magisk/check-...` 下，便于核查。

`enable` 要求本配置已有成功的链路检查，先执行一次完整同步；成功后才启用每小时第 17 分附近运行的 timer。初次同步较慢时命令会等待，可用下面的日志命令查看。单进程锁防止手动运行与定时任务重叠，systemd 限制单次运行最长 6 小时。

```sh
systemctl status root-resource-sync.timer
journalctl -u root-resource-sync.service -n 50 --no-pager
cat /var/lib/orange-root-sync/status.json
```

日志只输出统计或经过处理的失败原因，不记录密码、token、网盘临时直链和 HTTP 响应正文。`status.json` 记录哪些类型/渠道未能更新及原因。上传或兼容检查失败会保留旧套资源；若首次运行没有任何可用资源，则不发布索引。

## 客户端一次配置

从服务器本机取回 `/srv/orange-root-resources/root-resource-config.json`，一次复制到 `OrangeToolsApp/`，然后重启程序。该文件包含公开索引地址、OpenList 地址和可信公钥，不包含私钥或上传凭据。

首次配置应通过你已有的可信文件传输方式取回。客户端不会自动信任 HTTP 地址上的陌生公钥。以后即便小索引使用 HTTP，客户端也只接受配置中公钥签名的内容；建议有条件时将公开服务启用 HTTPS。

客户端读取最新完整兼容资源集，下载后核实长度与 SHA-256，按 SHA-256 缓存。任务开始后固定资源集，后台发布新版本不会改变正在进行的修补。网盘故障时可使用同哈希的已验证缓存或清单内的官方 HTTPS 备用文件。

未复制客户端配置时，程序继续使用原有云端列表和已验证工具。配置文件不随应用提交或打包为真实服务器密钥，也不会把尚未配置的云端显示为已启用。

## 3M 带宽与资源一致性

服务器每个新版本需要从上游下载并上传一次，3M 带宽会增加同步耗时。已知官方 SHA-256 命中本地缓存后会重新核验；未提供摘要的资源采用 HTTP 条件请求，不能只看 tag 判断未更新。同一个 tag 下文件内容变化会产生新资源集。

大文件路径按类型、资源集与哈希保存，不覆盖旧文件。整套文件上传后，经网盘直链逐个下载回验，全部通过才原子替换签名索引。索引保留近期版本和各 KMI 的兼容资源；第一版不会自动删除网盘旧文件。

HTTP 链路验证能确认下载未经过配置中的服务器域名/地址，不能替代实际国内测速。若蓝奏云驱动因接口变化无法上传、无法返回 HTTPS 直链，或者网盘直链要求服务器代理，检查会失败，应保留旧资源并修复挂载，不切换成经过 3M 服务器的大文件代理。

每次成功同步都会延长索引有效期，即使本轮上游不可达但存在之前已签名验证的资源，也可重新签发旧套资源。timer 长期停机直至索引过期时，客户端拒绝将过期索引当作新资源。私钥丢失需要重新生成并重新分发可信公钥，不能依靠 HTTP 自动替换公钥。

## 离线回归

测试使用模拟 API、合成 APK/ELF 和临时 RSA 密钥；不访问真实网盘，不上传用户镜像，不操作真机。Windows PowerShell 7 示例：

```powershell
$env:ROOT_SYNC_TEST_TEMP = 'D:\Users\Administrator\Desktop\orangetools\TEMP\<本任务目录>'
$env:PYTHONDONTWRITEBYTECODE = '1'
python -B tests/test-root-resource-sync.py -v
```

覆盖签名篡改、同 tag 内容变更、条件请求、模块缺失/架构/vermagic 错误、固定引擎摘要、缓存损坏、下载限长与重试、受限账号路径、网盘回验失败、并发锁、旧索引续签及任务资源固定。测试输出必须位于本任务的项目 TEMP 子目录。

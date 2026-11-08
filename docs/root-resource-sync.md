# Root 资源自动同步部署

本目录提供独立同步仓库所需的完整脚本。它每小时第 17 分钟检查官方 stable 和开发构建，也可手动运行。Magisk 使用官方 release/canary release；KernelSU、SukiSU 和 APatch 的开发版只取官方成功的非 PR push 构建。Alpha 继续使用现有手动上传列表。

这次交付没有创建 GitHub 仓库、生成生产签名私钥、设置 Secrets、修改 Debian 或执行云端上传。以下准备由部署者在自己的账户中完成。

## 数据与流量

```text
官方 GitHub → Linux Actions 发现/下载 → Windows Actions 校验
                                     ↓ 完整集通过后
Linux publish → 本机临时 OpenList 4.2.9 → ILanZou/Qiniu 网盘
              → Debian OpenList 刷新元数据 → HTTPS 网盘直链回读 SHA-256
              → SCP 仅上传小清单 → Debian 原子替换 catalog-v1.json
```

APK、EXE、KO、init 和工具 ZIP/7z 上传确定的原始文件字节。Actions ZIP 只是下载包装，先取出内层文件；KO.gz 先有界解压为程序实际使用的 ARM64 ELF。网盘目录为：

```text
/A秋白工作室/Root管理器/auto-resources/<family>/<set-id>/<sha256>/<name>
```

同路径已有文件必须回读匹配后复用，不覆盖。资源 URL 每次由 OpenList `fs/get` 解析；短效 `raw_url` 不进入清单、状态或日志。大文件 PUT 只允许 `127.0.0.1` 上的临时 OpenList；回读必须是不同于远端 OpenList 主机的 HTTPS 直链。Debian 的 3 Mbps 带宽只承担目录请求和小清单。

每个资源集包括管理器、Windows magiskboot，LKM 管理器另外包括 Windows ksud、同构建 init 和按 KMI 分类的模块；APatch 另外包括与 APK 内 kpimg 匹配的 KernelPatch Windows 工具。SukiSU 当前没有官方 Windows ksud，配置固定使用已经适配的 KernelSU v3.3.1 引擎，并执行 Windows CLI 校验。它不能保证未来任意 SukiSU 更改都兼容；接口或资源结构改变会拒绝该候选并保留旧资源集。

## 1. 建立独立公开仓库

在自己的 GitHub 账户创建空白公开仓库，例如 `root-resource-mirror`。不要把同步工作流安装到 OrangeTools 应用仓库。将下列文件复制到新仓库，保留路径：

```text
scripts/root-resource-sync/sync.py
.github/workflows/sync-resources.yml     ← sync-resources.workflow.yml
.github/workflows/keepalive.yml          ← keepalive.workflow.yml
config.json                            ← config.example.json
trust.json                             ← 下面生成的公钥
```

脚本使用 Python 3.11+ 标准库，Linux 要有 `openssl`、`ssh`、`scp`；Windows 要有 OpenSSL、Java、Android SDK 的 `apksigner.jar` 和 7-Zip。模板使用 GitHub 托管的 Ubuntu 24.04 与 Windows 2022 runner，所需工具由托管镜像提供。若改成自建 runner，需先安装这些工具。

仓库 Variables 设置：

| Variable | 值 |
| --- | --- |
| `SYNC_REPOSITORY` | 独立仓库完整 `owner/repository` |
| `SYNC_ENABLED` | 准备完成后填 `true`；配置期间保持 `false` |

公开仓库长时间没有提交时，GitHub 可能关闭 schedule。独立仓库的月度 keepalive workflow 只提交 `state/scheduler-month.txt`，不含资源数据库、令牌或下载地址。该工作流需要该独立仓库 `contents: write`；主同步工作流始终只有 `contents: read`。如果仓库规则不允许机器人提交，应手动保持活跃并检查 schedule 状态。

## 2. 生成并集成 RSA-3072 公钥

在自己的受控电脑上运行；输出目录必须不存在，且应在本机私密位置，不在公开仓库内：

```powershell
python scripts/root-resource-sync/sync.py keygen --work 'D:/private/root-resource-signing' --key-id root-resources-2026
```

生成的 `catalog-private.pem` 仅导入 publish environment 的 `CATALOG_SIGNING_KEY` Secret，完整保留 PEM 的换行。保管离线备份，不上传为 Actions artifact，不提交。生成的 `trust.json` 可以公开：复制到独立仓库，同时将其 `keys` 原样合并进应用的 `assets/root-resource-trust.json`，重新编译 Release 并部署应用。当前空 `keys` 表示自动追更未启用；程序不会信任自行生成的未知公钥。

`keyId` 必须与配置和公钥 `id` 一致。轮换时先发布同时信任新旧公钥的应用，再用新私钥签名；不要先删除旧公钥造成既有客户端无法验证。

清单 envelope 严格使用：

```json
{"algorithm":"RS256","keyId":"root-resources-2026","payload":"base64url原始UTF8JSON","signature":"base64url签名"}
```

签名是 RSA PKCS#1 v1.5 / SHA-256，签署 `payload` 解码后的原始字节。payload 是 schema 1，包含递增且小于 2^53 的 `sequence`、UTC `publishedAt/expiresAt` 和完整 `sets`。没有新增资源也会续签有效期。清单每次发布前都验证前版签名、序号与历史内容；不会在并发变化时覆盖别人刚发布的版本。

## 3. 准备 Debian 清单目录

以下是部署者首次准备服务器的示例，不由同步脚本自动修改账号或 OpenList 配置：

```sh
sudo adduser --disabled-password --gecos '' root-resource-sync
sudo install -d -o root-resource-sync -g root-resource-sync -m 0755 /srv/root-resources
sudo install -d -o root-resource-sync -g root-resource-sync -m 0700 /home/root-resource-sync/.ssh
```

为该账号配置专用部署公钥。`authorized_keys` 建议加 `restrict`，并将文件权限设为 0600。该账号需要 SCP/SFTP 与执行 Python 3 原子替换清单的权限；不需要 sudo，也不需要修改已有网盘配置。

在已有 OpenList 4.2.9 管理页面新增 **本机存储 Local**：本地路径 `/srv/root-resources`，挂载路径 `/root-resources`。给访客该路径的读取权限。清单公开地址将是：

```text
http://62.234.117.45:5244/d/root-resources/catalog-v1.json
```

应用验证清单签名与文件 SHA-256；使用 HTTPS 为 OpenList 配置域名与证书后应更新 `catalogUrl/openlistUrl`。客户端默认地址同时位于 `src/services/rootcatalogclient.h` 的 `m_api/m_remotePath` 与 `src/services/rootworker.h` 的 `PrepareOptions.cloudApi`；更改域名或挂载路径须同步修改这些默认值，并随信任公钥重新编译 Release。当前交付保持现有服务默认地址。这不会让大文件经过服务器代理。

从可信服务器控制台读取 SSH 主机公钥与指纹，核对后写入 `DEPLOY_KNOWN_HOSTS`。默认 22 端口格式：`62.234.117.45 ssh-ed25519 AAAA...`；非默认端口使用 `[62.234.117.45]:端口 ssh-ed25519 AAAA...`。脚本启用严格主机校验，不使用 `StrictHostKeyChecking=no`，也不会自动信任 `ssh-keyscan` 的未核实结果。

发布时 SCP 只传输不超过 2 MiB 的签名清单到同目录临时名称，然后 SSH 在 `flock` 互斥区内核对磁盘前版清单与发现阶段一致（首次必须不存在），验证新文件 SHA-256、真实目录无链接越界、fsync，再以 `os.replace` 原子替换。上传资源或校验失败时不会执行清单替换。HTTP 缓存的旧清单不能覆盖已在磁盘更新的版本。若服务器替换后公开回读失败，工作流明确报错，应先排查缓存与挂载；不要宣称已完全成功。

## 4. 配置 OpenList 与 ILanZou

远端 OpenList 只用于刷新目录和取得直链。`REMOTE_OPENLIST_TOKEN` 应具备目标目录读取和强制刷新权限；访客通常无强制刷新权限。令牌无效、过期或权限不足会停止发布。

publish job 会下载固定 **v4.2.9** 的 `openlist-linux-amd64.tar.gz`。执行前必须验证 `config.json` 的 `openlistSha256`，或 GitHub 官方 release asset 元数据提供的 `sha256:` digest。官方 API 未提供 digest 且配置为空时明确失败。可以在可信电脑从官方 Release 下载，独立核实版本和 SHA-256 后将摘要填入配置；脚本绝不将首次随意下载的哈希自动当作信任根。更换版本需重新审查脚本/API。

临时实例只监听 runner 的 `127.0.0.1`，随机端口和管理员密码，数据目录私有且任务结束删除。使用管理 API 添加 `ILanZou` 存储，Addition 字段是 `root_folder_id`、`username`、`password`、`Token`、`UUID`、`ip`；Token/UUID 的大小写与驱动一致。ILanZou 的 `NoOverwriteUpload=true`，所以采用不可变路径。

`ILANZOU_ROOT_FOLDER_ID` 必须是现有云盘 **Root管理器文件夹对应的 ID**，临时挂载点为 `/A秋白工作室/Root管理器`。它应与远端原挂载中这一路径指向同一文件夹；不能随意填 `0`，只有该云盘根目录本来就对应此文件夹时才用 `0`。用户名、密码从已有可用配置读取。Token 和 UUID 可以留空交给驱动初始化；已有会话可填写以复用。不要写进 config.json。网盘登录策略或会话失效时，更新 environment Secrets 并手动重跑。

## 5. GitHub Secrets

先创建名为 `root-resource-publish` 的 GitHub Environment，可限制仅默认受保护分支部署；所有发布凭据必须放在该 environment 下。Windows 校验 job 不引用该环境或这些 Secrets。

仓库级 Secret 仅放：

| Secret | 用途 |
| --- | --- |
| `UPSTREAM_READ_TOKEN` | 专用上游只读 GitHub 凭据，用于读取官方 public Actions runs/artifacts 和 Releases。自己仓库的 `GITHUB_TOKEN` 不能替代跨仓库 artifact 读取凭据。使用能读取这些公开仓库 Actions 的专用 token，不授予本同步仓库写权限。 |

publish environment Secrets：

| Secret | 用途 |
| --- | --- |
| `PUBLISH_UPSTREAM_READ_TOKEN` | 仅用于读取固定 OpenList release 元数据；可使用另一个只读 token |
| `ILANZOU_USERNAME` / `ILANZOU_PASSWORD` | 网盘账号 |
| `ILANZOU_TOKEN` / `ILANZOU_UUID` | 可选的已验证 ILanZou 会话；为空时驱动初始化 |
| `ILANZOU_ROOT_FOLDER_ID` | 与现有远端 Root管理器目录相同的云盘文件夹 ID |
| `ILANZOU_IP` | 可选，仅在现有配置需要时填写 |
| `REMOTE_OPENLIST_TOKEN` | 远端 OpenList 目录读取/强制刷新凭据 |
| `CATALOG_SIGNING_KEY` | 完整 RSA-3072 私钥 PEM |
| `DEPLOY_SSH_KEY` | 专用部署账号私钥 |
| `DEPLOY_KNOWN_HOSTS` | 人工核实的 SSH known_hosts 行 |

脚本不打印 API 响应体、密码、Token、签名 CDN 地址或私钥。工作流不使用公共 cache 保存数据库；Actions artifact 只包含公开候选文件、校验报告与既有公开签名清单，保留一天。发布 job 不上传 artifact，运行完清理私有 OpenList 数据与凭据。修改脚本和 workflow 的权限应限制在你信任的维护者。

## 6. 首次运行与维护

1. 修改独立仓库 `config.json` 的 SSH 信息与 URL，放入真实公钥 `trust.json`。
2. 确认目标 `/catalog-v1.json` 初始返回 404。首次配置临时增加 `"allowBootstrap": true`；只有明确不存在前版清单时允许首次创建，网络错误不会当成空状态。
3. 完成 Secrets 和应用公钥集成后，将 `SYNC_ENABLED` 设为 `true`，手动运行主同步工作流。
4. 检查三个 job：Linux 候选发现 → 无发布 Secrets 的 Windows 校验 → 独立环境 publish。Windows 检查 APK 签名，实际生成 v4 init_boot 并验证 magiskboot 回解包；LKM 对每个 KMI 实际修补后回解包，逐字节比较模块与 init；Magisk 实际修补后确认 ramdisk 标记；APatch 检查 kpimg 与工具版本一致性。
5. 首次成功后删除 `allowBootstrap` 或改为 `false`，提交独立仓库配置，随后每小时自动执行。
6. 应用中刷新自动资源列表，确认版本与构建号。初次实际修补仍需使用匹配系统完整包；该同步器不操作设备，也不替你测试所有设备内核。

单个官方候选缺少文件、工件过期、版本无法解析或 Windows 接口改变，会明确记录跳过原因，继续发布其它完整集并保留旧集。所有初始候选失败则不发布空清单。现存旧集不会被自动覆盖、删除或拼接成新版本。工具同 tag 更换 assetId、更新时间或文件哈希都会生成新的资源集 ID。

清单按客户端相同顺序（versionCode、资源集发布时间、ID）确定保留每个 family/channel 最近 3 个完整版本，并保留每个 LKM family/KMI 至少一个最新兼容集；最多 256 集，网盘原始文件不删除。超过上限时优先保留每组最新与 KMI 覆盖；仅强制保留集就超过 256 时明确停止并要求审阅协议策略。历史手选范围就是保留下来的完整版本。无新增时跳过 Windows job，仍按配置 `expireDays`（默认 7 天）续签，避免长时间上游无发布造成清单过期。

调试失败只需看 workflow 的 `Skipped/Rejected` 错误，不要把 OpenList 数据库、完整网盘响应或 Secrets 贴到公开 issue。定时执行不是推送 webhook，正常检测延迟约一小时，GitHub 的队列延迟会增加等待时间。

## 本地离线回归

在 OrangeTools 工作区从 PowerShell 7 运行，输出与缓存指向本任务 TEMP 目录：

```powershell
$env:PYTHONDONTWRITEBYTECODE = '1'
$env:ROOT_SYNC_TEST_TEMP = 'D:/Users/Administrator/Desktop/orangetools/TEMP/<本任务目录>/sync-tests'
python -B tests/test-root-resource-sync.py -v
```

回归使用本机 mock HTTP、临时测试签名密钥与 CLI stub，不访问网盘、Debian 或真实 GitHub API，不刷设备。生产配置与 Secrets 不在测试中创建。

上游协议参考：OpenList v4.2.9 `drivers/ilanzou/meta.go`、`driver.go`；KernelSU/SukiSU `build-manager.yml`、`release.yml`；APatch `build.yml`；KernelPatch `kernel/include/preset.h`、`tools/patch.c`。这些结构改变时应审阅后适配，不能按相似文件名自动兜底。

# Orange Tools · Android 设备工具箱

基于 **Qt 6 Widgets** 的 Windows 桌面程序，使用 ADB、Fastboot、scrcpy 和 Payload 工具操作 Android 设备。程序入口是 `src/app/main.cpp`，项目入口是 `OrangeTools.pro`。应用显示名和生成的可执行文件名分别是 **Orange Tools** 和 **`Orange Tools.exe`**；文件名包含空格，命令行中请将完整路径放在引号里。

> 本文按当前源码说明功能和流程，不把未实现的功能或未经测量的性能提升当成承诺。刷写分区、Root 修复和安装模块有风险，请先备份并确认设备、镜像和工具来源。

## 1. 先看懂项目结构

```text
.
├── OrangeTools.pro             # qmake 工程：模块、编译选项、源码和资源清单
├── README.md                   # 使用、源码导航和开发说明（本文）
├── AGENTS.md                   # 目录放置规则与 agent 工作约定
├── .workbuddy/                 # WorkBuddy 代理记忆（仅本地保留，不提交）
├── deploy.ps1                  # 部署 Release、精简可选依赖，默认 UPX
├── compress-release.ps1        # 只压缩未签名主程序/MinGW 运行库，并解压校验
├── package-release.ps1         # 保留的 7z 下载包入口
├── release.ps1                 # TEMP 完整构建、回归、四候选、部署；默认单 EXE
├── package-single-exe.ps1      # 已验证的干净部署目录 → 安装型 SFX 单 EXE
├── build-protected-release.ps1 # 普通/保护 Release 构建与验证
├── scripts/
│   ├── SingleExe.Common.ps1    # 清单、许可、签名/依赖验证和 SFX 公共函数
│   ├── release-regressions.ps1 # 普通/保护发布共用的测试登记、阶段和排除理由
│   └── check-workspace.ps1     # 只读目录自检：白名单、资源引用、未跟踪文件
├── resources.qrc               # 需要编进 exe 的工具资源清单
├── resources.pri               # 主程序/测试共用资源配置；默认 raw + 双遍 RCC，可选 zlib
├── app.rc / app.manifest        # Windows 图标、权限和兼容性配置
├── LICENSE                     # 本项目的 MIT 许可证
├── src/
│   ├── app/                    # 启动流程和全局配置
│   │   ├── main.cpp
│   │   └── version.h
│   ├── ui/                     # 窗口、交互和公共界面辅助函数
│   │   ├── menuwidget.cpp/.h
│   │   ├── passworddialog.cpp/.h
│   │   ├── deviceinfowindow.cpp/.h
│   │   ├── devicecheckwindow.cpp/.h
│   │   ├── wirelesscastwindow.cpp/.h
│   │   ├── repairwindow.cpp/.h
│   │   ├── payloadwindow.cpp/.h
│   │   ├── configwindow.cpp/.h
│   │   └── uihelper.cpp/.h
│   └── services/               # 与具体窗口无关的设备、进程和资源服务
│       ├── devicemanager.cpp/.h
│       ├── processmanager.cpp/.h
│       ├── resourceextractor.cpp/.h
│       └── integritychecker.cpp/.h
├── assets/                     # 运行时图标、动图等资源
├── qiubai/                     # 外部工具、工具 DLL、脚本及图片
├── tests/                      # 不操作真实设备的 Qt Test 回归测试与 fixtures
├── third_party/                # zstd、7zip-sfx 等第三方构建输入
├── docs/
│   ├── protected-release.md    # 离线保护 Release 的构建与审计说明
│   └── assets/icon-reference.jpg # 单 EXE 图标来源图，不参与构建
├── build/                      # 构建输出：build/<task-id>/，只保留最近一次验证构建
├── OrangeToolsApp/             # 部署后的完整程序目录，Git 忽略
├── dist/                       # 单 EXE / 7z 下载包及校验文件，Git 忽略
└── TEMP/                       # 任务临时目录；只保留最近 1 个任务，Git 忽略
```

根目录只允许上面这些工程入口、文档/许可和约定目录，不得新增其他文件。新文件应放入 `src/`、`assets/`、`tests/`、`scripts/`、`docs/`、`third_party/`、`qiubai/` 或生成目录；完整规则见 `AGENTS.md`。任务收尾运行 `pwsh -NoProfile -File scripts/check-workspace.ps1`。

### 每个源码文件负责什么？

下表中的 `.cpp/.h` 表示：头文件声明接口和状态，源文件实现界面与行为。

| 文件 | 职责 | 阅读重点 |
| --- | --- | --- |
| `src/app/main.cpp` | 创建应用、检查资源、解包工具、验证密码、显示主菜单 | `main()`：理解整个启动顺序 |
| `src/app/version.h` | 应用名称、版本、默认密码、资源目录名和监控间隔等常量 | 修改配置前先看使用位置；并非每个常量都已被使用 |
| `src/ui/menuwidget.cpp/.h` | 屏幕右侧主菜单；开关各功能窗口；提取 IMG；退出清理 | `setupUI()`、`onButtonClicked()`、`extractImg()`、`cleanupAndExit()` |
| `src/ui/passworddialog.cpp/.h` | 启动密码框、错误提示、三次错误后的延迟退出 | `onOkClicked()`；界面构建在 `setupUI()` |
| `src/services/screencastcontroller.cpp/.h` | 主菜单投屏按钮的等待、启动、停止和异常恢复；USB 自动投屏与无线串号投屏共用同一个 scrcpy 会话 | `toggle()`、`tryStart()`、`startWireless()`、`stop()`；不再打开旧设备信息投屏窗口 |
| `src/ui/wirelesscastwindow.cpp/.h` | 无线投屏页：mDNS 自动发现、IP:端口直连、首次配对、错误与自动恢复；连接成功后复用 `ScreenCastController` 启动 scrcpy | `startConnect()`、`startPair()`、`handleCastStateChanged()` |
| `src/ui/devicecheckwindow.cpp/.h` | 显示设备状态；处理文件选择、确认、通用重启和传输；展示刷写控制器进度 | `flashPartition()` → `waitForFastbootMode()` → `DeviceFlashController::start()` |
| `src/services/device-flash-controller.cpp/.h` | 独立 QObject 刷写控制器：预检、写入、双看门狗、快速/系统恢复、人工重试和诊断 | `start() / cancel() / confirm()`；通过信号报告进度、确认请求及完成结果 |
| `src/ui/repairwindow.cpp/.h` | 执行 USB 脚本、修复临时目录、批量安装 APK 和 Root 模块 | 各 `on…StepFinished()` 通过进程完成信号串联步骤；阶段由具名枚举表示 |
| `src/ui/payloadwindow.cpp/.h` | 接收 Payload 文件路径，调用 payload-dumper-go.exe 提取 | `onExtractClicked()`；顶部的局部复选框类负责绘制 |
| `src/ui/configwindow.cpp/.h` | 读取下载配置；按编号隔离下载/解压/启动工具；校验文件头、显示进度、处理重试 | `DownloadConfig` 表示一条配置；`downloadFile()`、`extractZipAndOpen()`、`openExecutable()` |
| `src/services/imagecompare.cpp/.h` | 逐字节比较两个镜像并计算双方 SHA-256；支持进度、取消与读取后大小复核 | `compare()`；大小不同也会完整读取双方 |
| `src/ui/mirrorcomparedialog.cpp/.h` | 配置页「镜像对比」对话框：选择或拖入两个镜像、后台对比、结果与哈希展示 | `startCompare()`、`showResult()`；`DropPathEdit` 只接受单个本地文件 |
| `src/services/externallauncher.cpp/.h` | 读取 PE 子系统并按 Windows Shell 启动外部程序；把常见 Win32 错误转换为中文提示 | `executableKind()`、`launch()`；不接管进程生命周期 |
| `src/ui/uihelper.cpp/.h` | 统一菜单按钮样式、创建按钮、显示居中消息框 | `createMenuButtons()` 只管界面，各窗口自行连接业务信号 |
| `src/services/devicemanager.cpp/.h` | 共享设备监控、设备模式和信息缓存 | 单例；全模式/连接状态/仅 ADB 的引用计数；轮询和暂停/恢复 |
| `src/services/processmanager.cpp/.h` | 持有本程序创建的 QProcess，异步启动和停止受管实例 | `createProcess()`、`startProcessAsync()`、`stopAllProcessesAsync()` |
| `src/services/resourceextractor.cpp/.h` | 从 Qt 嵌入资源提取工具，提供统一的工具和图片路径 | `extractResources()`、`getResourcePath()`、`getAdbPath()` |
| `src/services/integritychecker.cpp/.h` | 检查调试器和关键资源的存在性、可读性及非空性 | `verifyIntegrity()`；哈希函数存在，但启动时没有做可信哈希比对 |

### 建议的阅读顺序

1. **先看入口**：`main.cpp` → `MenuWidget::onButtonClicked()`，知道程序如何启动、按钮去哪里。
2. **再看公共服务**：`ResourceExtractor` → `DeviceManager` → `ProcessManager`，理解工具路径、设备状态和退出清理。
3. **最后选一个功能追踪**：从按钮处理函数跟到 `QProcess::start()`，再跟到 `finished` 信号对应的槽函数。
4. 看界面外观时找 `setupUI()` 和 `UIHelper`；看业务步骤时找动作函数和 `on…Finished()`，不必先读大段样式字符串。

## 2. 程序怎么运行？

### 启动与退出

```text
QApplication
  → applyLightAppearance()
      锁定浅色配色（Windows 深色主题下 Qt 会下发深色调色板，
      而全部窗口按浅色绘制，未显式设色的控件会白底白字）
  → 设置应用名称 / 组织 / 版本
  → 取得用户数据目录中的 orange-tools.instance.lock（锁保留到主进程结束）
      已有实例或无法取得锁：退出，避免重建/清理另一实例的资源
  → IntegrityChecker::verifyIntegrity()
      检测到调试器，或关键嵌入资源缺失/为空：报错退出
  → PasswordDialog
      取消 / 验证未通过：退出，不释放工具资源
      验证通过：原密码框保持显示，按钮变为“验证中…”，不另弹准备窗口
  → 在工作线程执行 ResourceExtractor::extractResources()
      尽力删除并重建用户数据目录中的 qiubai 文件夹；内容一致且被占用的文件直接复用
      仍有资源无法写入：列出文件名并退出（内容不同且被占用时需要先结束占用进程）
  → 注册退出事件拦截，异步清理受管进程
  → 准备成功后关闭密码框，直接显示 MenuWidget 悬浮球
  → QApplication 事件循环

点击主菜单“退出”
  → 停止设备轮询
  → 异步停止当前程序持有的 QProcess 实例，确认它们已经退出
  → 定时延迟 500 ms（界面事件循环继续运行）
  → 尝试删除运行时 qiubai 目录
  → QApplication::quit()
```

**正常退出事件会先被拦截，待受管进程异步停止后再继续退出**；设备操作期间仍阻止退出，OpenList 的既有退出例外保持不变。运行时目录删除仍属于主菜单“退出”按钮的流程。不再读取 `PID.txt`、按名称扫描进程或无条件停止共享 ADB Server。外部工具和 CMD 直接由本程序持有，不自动接管它们派生的进程；其他软件的同名实例不受影响。共享服务仍占用工具文件时，目录删除可能失败，程序不会为了删除目录而强杀共享服务。下次启动时，被该服务占用且内容与内嵌资源一致的文件会直接复用，不再因无法覆盖而拒绝启动；只有内容不同且无法写入的文件才会被列出并阻止启动。

工具资源只在密码验证通过后释放，准备期间沿用原密码框，界面仍能响应；重复提交、Escape 和关闭请求不会重复解包或中断准备，失败时仍明确提示并退出。设备查询、Fastboot 通道交接、外部工具启动和受管进程停止使用信号或定时回调串联；旧进程真正退出后才进入下一步，过期回调不会向替换后的设备继续发送命令。资源仍按原策略每次启动重建、点击“退出”时清理，不增加跨启动缓存。

### 各部分的调用关系

```text
app/main
  ├── IntegrityChecker / ResourceExtractor / ProcessManager
  └── PasswordDialog → MenuWidget
                         ├── ScreenCastController ─┐
                         ├── DeviceCheckWindow ├→ DeviceManager → 状态/信息信号 → 窗口
                         ├── RepairWindow      │
                         ├── PayloadWindow     └→ QProcess → adb/fastboot/scrcpy/payload
                         └── ConfigWindow → QNetworkAccessManager → 下载 → 解压/启动

界面共用 UIHelper；工具路径共用 ResourceExtractor。
```

界面保留原来 **1920×1080、125% 系统缩放** 时的显示大小，按所在显示器的实际分辨率计算
`1.25 × min(屏幕宽 / 1920, 屏幕高 / 1080)`，让窗口、文字、图标和间距一起等比缩放。
例如 1366×768 约为 0.889 倍，1920×1080 为 1.25 倍，2560×1440 约为 1.667 倍，3840×2160 为 2.5 倍；
同为 16:9 的屏幕保持相同占屏比例，其他宽高比取能够完整容纳原比例的倍率。
基准倍率固定为 1.25，Windows 当前的 125% / 150% / 200% 缩放不会再叠加放大。
运行中更改分辨率或跨屏移动也会更新倍率。
跨屏时同步恢复窗口的逻辑尺寸，即使两块屏幕的 Windows 缩放相同，也能保持占屏比例。
菜单 SVG 图标保留矢量数据，按当前尺寸和倍率绘制，并通过有界缓存复用渲染结果。
原页面布局保持一致，不增加整页滚动条。缩放由 `src/app/screen-scaling.cpp` 统一处理，
临时使用的 Qt 环境设置会在初始化后恢复，避免影响随后启动的外部工具。
主菜单在此基础上整体缩至 95%；欧加线刷、小米线刷、Openlist、可视刷写的共享工具窗口
连同标签栏整体缩至 90%。文字、图标、间距和点击位置随内容一起缩放，设计布局保持一致。

设备检测页的 boot/init_boot 刷写流水线由 `DeviceFlashController` 独立执行；窗口保留镜像选择、初始 ADB→Fastboot 等待、租约和界面交互。其他部分业务命令仍由功能窗口发起，尚未全部独立于 UI。

### 设备监控的关键规则

- 仅设备检测页面支持拖入本地文件，复制到手机 `/sdcard/`（同名覆盖）。传输成功自动恢复界面，不弹提示；失败或中断仍显示结果。切换页面不会中断已开始的传输。
- 设备检测页的“打开CMD”不要求已检测到设备；无设备或多设备时也可打开，方便手动执行 `adb devices`。只有唯一设备时才注入 `ANDROID_SERIAL`，其余情况移除该变量交给命令自行指定。
- `DeviceManager` 只有一个实例，以 `DEVICE_CHECK_INTERVAL`（默认 1000 ms）轮询设备。
- 连接检测仍每秒执行；完整设备信息查询完成后缓存 10 秒，避免空闲连接手机时每秒重复采集信息。设备/模式切换、暂停或停止监控、首次打开设备检测页会使刷新计时失效，显式信息刷新不受缓存限制。
- 主菜单持续检测 **ADB + Fastboot 连接状态**，不依赖打开设备检测页；插拔或模式切换会自动更新目标设备，连续三轮有效检测缺席后确认断开。主菜单不触发 Fastboot 属性查询，设备检测窗口可见或执行操作时才申请完整监控；关闭后保留连接检测和最后的信息缓存。投屏控制器复用主菜单监控，不额外打开设备信息窗口。
- 主菜单隐藏或收起时继续检测连接；设备检测和刷写窗口在隐藏且没有进行中的操作时释放完整监控。窗口销毁时释放其余对应引用，所有引用归零后停止轮询。
- 设备信息的取值参考 VioletToolBox 首页，保留原有显示字段。ADB 通过一次绑定序列号的 `adb shell` 采集属性、内核版本、SELinux、内核构建日期及 CPU 代号；ROM 版本按代号首字母选择，大写取 `ro.build.display.id`，其他取 `ro.build.version.incremental`。解锁优先读取 `ro.boot.unlocked`，无有效值时看 `ro.boot.flash.locked`。每段独立检查退出码，有效段落可单独使用。
- Fastboot 仍串行查询，不改变监控与刷机操作互斥；解锁状态优先采用 `oem device-info` 的有效结果，不支持时使用 `getvar unlocked`。传输失败或超时时不追加查询。
- 信息查询绑定当前设备序列号；同一设备的慢查询不会被 1000 ms 轮询打断，ADB 单次采集与 Fastboot 每个属性默认最多等待 5 秒。设备断开、切换或监控暂停后，旧回调失效，完整快照才会更新界面。
- ADB 枚举失败、启动失败或超时保留最后的设备列表、目标及信息；有效枚举连续三轮找不到目标才确认断开，明确报告离线或未授权时立即更新。全模式仍可通过 Fastboot 确认同一目标已切换模式。检测页页脚提示 ADB 版本冲突或服务连接异常，恢复成功后自动清除。
- 槽位只在设备明确报告 A 或 B 时显示对应值，否则显示“未知”。投屏入口不再查询型号/Android 版本或展示旧信息卡片。
- `tests/deviceinformationtests.pro` 使用临时目录中的假 ADB/Fastboot，覆盖慢查询、失败、超时、设备替换和信息显示（含旧窗口回归夹具）；不连接真实设备。
- `tests/screencasttests.pro` 使用假 ADB/Fastboot/scrcpy 验证主菜单目标设备的插拔与模式切换、关闭检测页后继续更新，以及等待授权、转圈动画、取消等待、投屏启停、启动失败/超时、进程退出、设备替换及设备操作互斥；无线用例同时覆盖 mDNS 预填、直连与停止、配对失败/成功、连接失败重试和画面窗口关闭后的自动恢复；不连接真实设备。
- `tests/wirelessdiscoverytests.pro` 离线验证无线发现的 DNS 分包、压缩名、附加记录、过期记录和异常包解析；投屏回归另验证隐藏页面和手动编辑时停止发现，两者均不访问局域网。
- 刷写分区时暂停监控，完成/失败后恢复，避免 Fastboot 操作冲突。
- 点击执行重启后，设备检测页立即显示“未连接／未检测到设备”的空状态，成功后等待新的设备信息再恢复展示；未发出命令或确认重启失败时恢复原信息。手动暂停检测时保留恢复检测入口。
- 设备检测页的重启命令退出后，按 Violet 主页重启的方式尝试结束电脑上所有同名 `adb.exe`、`fastboot.exe`，等待退出后再继续流程或恢复检测；其他工具启动的同名进程也会受到影响。boot/init_boot 刷写前进入 Fastboot、刷写后的系统重启和故障恢复中的重启共用这项清理，写入及查询命令本身不触发。命令报错时仍会清理，随后保留原有设备状态复核与错误提示；启动程序本身不触发这项全局清理。
- `isDeviceConnected()` 返回**缓存的设备模式**，不主动运行新的检测。主菜单本身持续监控，不需要先打开其他窗口才能使用修复或提取 IMG。

### 投屏按钮交互

- 等待 ADB 设备和启动进程时，按钮只显示旋转圆圈，保持可以点击取消。
- scrcpy 启动后恢复“投屏”文字，悬浮提示说明再次点击停止投屏。
- 关闭手机画面窗口、设备恢复后自动重启投屏；设备操作锁（例如 OpenList 安装）期间等待，释放后立即重试，并保留低频兜底重试以防释放信号遗漏；不会抢占另一台设备。再次点击按钮可取消自动重连。
- 仅停止该按钮拥有的 scrcpy 进程，不终止其他工具或共享 ADB Server。旧信息卡片不再作为主程序入口编译；手机画面窗口保留。

### 无线调试投屏

- 投屏卡右侧的「无线」按钮进入无线投屏页；整卡点击仍保持原来的一键 USB 投屏。USB 投屏进行中时该入口只提示先停止，不打开第二个会话。
- 默认通过 `ADB_MDNS=0` 关闭本程序新启动的 ADB 服务的常驻无线发现，USB 检测和投屏无需为此请求局域网权限；已有共享 ADB 服务保持原状，不强制重启。
- 仅打开无线页时短暂查询 IPv4 mDNS 无线调试服务，优先带入当前地址；离开页面、编辑地址或开始配对/连接时停止发现。未发现时使用上次成功连接的 IP/端口。已授权设备只需确认端口后 `adb connect` 并启动 scrcpy。首次无线发现时，Windows 可能按防火墙策略提示网络权限；拒绝发现权限仍可尝试手动输入地址连接。
- 首次连接或重新授权时使用「配对新设备」：输入手机显示的配对地址和 6 位配对码，执行 `adb pair`；配对只做一次，配对成功后返回直连页。
- 无线会话同样复用 `ScreenCastController` 和投屏导航条。关闭画面窗口后会尝试自动恢复；「停止投屏」保留无线 ADB 连接，「断开无线连接」额外执行 `adb disconnect`。
- 主菜单投屏卡在无线会话中显示“投屏中”；再次点击整卡会停止无线会话，无线页同步回到直连状态。

### 投屏导航条

- USB 和无线投屏每次手动开启时默认置顶，导航条同步画面的实际置顶状态；图钉按钮的选择在本次会话内保持，窗口重建及自动恢复不会重新打开已取消的置顶，手动停止后下次新开仍默认置顶。
- scrcpy 画面窗口出现后，右侧显示「返回 / 主页 / 多任务 / 亮屏·息屏 / 置顶」竖条；电源按钮发送电源键，屏幕亮时息屏、熄屏时亮屏。窗口移动、缩放、最大化时持续跟随，最小化、关闭或切到其他虚拟桌面时隐藏。
- 导航条固定在投屏窗口正上方，点击不抢焦点；画面盖住按钮所在的兜底位置时按钮仍可点击，不会出现只显示画面或只显示按钮、互相遮盖的情况。
- 未保存布局时，画面窗口在所在显示器工作区水平、垂直居中，按工作区宽度的 40% 以内等比适配；竖屏高度上限为 85%，横屏为 70%，并为导航条保留空间，横屏平板也不会铺满屏幕。视频仍按 1024 长边、4M 码率采集。
- 手动调整后的正常窗口大小和位置仅在本次应用运行期间按会话设备标识、横竖屏分别记忆，重连或重新打开投屏时恢复；退出应用后不再保留，下次启动按默认大小和位置打开。最大化、最小化和全屏不会覆盖正常布局。换屏或分辨率变化时按工作区比例恢复并限制在可见范围内，同一会话不会反复强制调整尺寸。无线设备使用当前 ADB 地址作为标识，调试地址变化时使用默认布局。
- 只认 scrcpy 的画面窗口，不会跟随它的控制台、隐藏辅助窗口或最小化窗口；窗口被重建后按进程重新查找。

### 多步骤操作为什么有多个槽函数？

`QProcess::start()` 启动外部命令后，界面继续处理事件。命令结束触发 `finished`，槽函数读取结果，再启动下一步，例如：

```text
提取 IMG：ls 按时间排序 → 取最新 .img → adb pull → 打开桌面 IMG 目录
USB 修复：push usb.sh → su 执行脚本 → 删除手机上的脚本
APK 安装：Push → InstallWithSuC → 必要时 InstallWithSuS → DeleteTemporaryFile
模块安装：识别 Root 管理器 → Push → Install → DeleteTemporaryFile → 下一个模块
          全部模块安装成功后，自动重启设备
刷写分区：确认镜像 → 必要时切到 Fastboot → 控制器预检 → flash
          成功后自动重启并恢复监控；失败时恢复监控并提示
```

设备检测页刷写控制器独立持有命令进程、超时定时器和任务代际；窗口通过进度、确认请求和完成信号交互。取消会使旧确认和旧回调失效，并等待本次命令及设备复核进程实际退出后再由窗口释放租约。隐藏窗口仍继续操作；销毁窗口则先停止控制器。回归测试使用假 ADB/Fastboot 直接验证控制器，不需要创建设备检测窗口或连接真实设备。

修复窗口一次复用一个 `repairProcess`，因此操作期间禁用菜单按钮。APK/模块的枚举状态在 `repairwindow.h` 中，避免只看“0/1/2/3”猜当前步骤。

修复与 IMG 提取命令连续 120 秒无输出时，停止本地 ADB 命令，待其退出后释放设备操作锁并恢复按钮；不继续后续步骤，设备端结果需人工核对。IMG 的检索和拉取都使用同一序列号 `-s`，每步前复核目标连接，检索失败不会进入拉取。APK 安装必须正常退出、退出码为 0 且有独立的 `Success` 行；模块安装必须正常退出且退出码为 0，明确的失败输出也会判为失败，失败批次不自动重启。

## 3. 功能与使用方法

| 菜单 | 实际行为 | 使用前提 |
| --- | --- | --- |
| 投屏 | 点击后按钮显示圆圈旋转，等待已授权的 ADB 设备后启动 scrcpy；启动后恢复“投屏”，再次点击停止。等待期间再次点击可取消。右侧「无线」按钮进入无线投屏页：自动发现或带入 192.168 网段的上次 IP，确认端口后直连；未授权设备用配对码配对一次 | USB 调试已开启，设备已授权；无线模式还需手机开启无线调试并与电脑处于同一局域网 |
| 秋白工作室 | 打开修复菜单：USB 修复、修复 TMP、安装 APK、安装模块（全部成功后自动重启）、欧加线刷、小米线刷、可视刷写 | 部分维护操作使用 `su` |
| PAYLOAD | 输入本地 payload.bin/OTA ZIP 路径，或支持 HTTP Range 的 HTTPS OTA 直链，提取到桌面 IMG | 本地路径用 payload-dumper-go.exe；远程直链按需读取、不落盘整包；魅族固件直链自动携带官方 Referer，欧加 OTA CDN 使用中性 UA；其他跳转/整包下载仍拒绝 |
| 提取IMG | 从手机 `/sdcard/Download/*.img` 中拉取按时间排序的最新一个到桌面 IMG | 已检测到连接设备且目录可读；不是直接读取手机分区 |
| 设备检测 | 查看模式/设备信息、选择重启方式、打开 CMD、刷写 boot/init_boot | 模式与命令必须匹配；刷写前确认镜像兼容性 |
| 配置 | 前六项按下载配置获取工具；普通 GUI 工具受管启动，需提权或控制台程序交由 Windows Shell 启动；另有 GeekFlashTool、网盘、NDM 与镜像对比入口 | 网络可用，只使用可信下载来源；镜像对比只读取本地文件 |
| 联系作者 | 使用系统默认程序打开 Neil.jpg；失败时尝试 file URL | 图片已成功提取 |
| 退出 / 收起 | 清理退出 / 最小化主窗口及可见子窗口 | 收起不会退出程序 |

欧加线刷、小米线刷、Openlist、可视刷写共用一个工具窗口。点击原菜单中的功能后，窗口顶部按需添加浅蓝色标签；再次打开同一功能会切换到原标签。各页保留原界面，切换或关闭标签后重新打开时保留配置、选择和日志。关闭最后一个标签会隐藏工具窗口；刷写或检测尚未结束时，相关标签及工具窗口不能关闭，包括任务所在标签当前不可见的情况。Openlist 延续后台下载、安装时可隐藏窗口的行为。工具内容区域沿用原尺寸，顶部另加标签栏；工具窗口在启动菜单所在屏幕居中，并共用一个任务栏入口。

首次运行需要密码：当前默认值是 **`123456...`（包括末尾三个英文句点）**，通过 `src/app/version.h` 的 `DEFAULT_PASSWORD` 使用，实际值统一列在 `src/app/sensitivestrings.h` 中。密码为本地硬编码检查，并不是强安全认证。

### 文件放在哪里？

| 位置 | 内容与生命周期 |
| --- | --- |
| 仓库 `qiubai/` | 编译输入：工具、依赖 DLL、脚本及图片；不要和运行时目录混淆 |
| `%LOCALAPPDATA%/qiubai` | 每次密码验证通过后在后台尽力删除并重建；被上一轮 ADB Server 占用且内容一致的文件直接复用。也存放 `download_config.txt` 及各配置项下载物：`config-tools/<编号>/` 保存下载文件，`config-tools/<编号>/app/` 保存解压结果；点击“退出”尝试删除 |
| `%LOCALAPPDATA%/Neil.jpg` | 单独提取的作者图片，与运行时 qiubai 目录同级；退出清理不删除它 |
| 系统桌面下的 `IMG/` | IMG 拉取和 Payload 提取输出；程序退出时保留 |
| `OrangeToolsApp/` | 发布包，包含主 exe、Qt DLL、运行库、插件和 `qt.conf` |

数据路径由 `QStandardPaths` 获取。工具资源**不是跨启动缓存**：当前实现每次启动都会尝试删除旧的运行时 qiubai 目录；被占用且内容一致的文件会保留复用，避免共享 ADB Server 导致启动失败。

### 欧加线刷

秋白工作室次级菜单「欧加线刷」使用 Qt 原生窗口复刻 SMT 原版两栏卡片、四列分区表、全量/售后选项、快捷提取方案和操作按钮，不增加独立设备读取、计划生成、工具配置或救砖按钮。「开始线刷」内部完成准备、设备读取和计划确认；售后「自动救砖模式」沿用原机型/版本选择。保留不自动解锁、不接受 FRP 镜像写入、不进入 EDL 等已约定边界，远程 Payload 使用 HTTP Range 按需提取（直接 Payload 或 Stored ZIP，不支持时明确失败，不回退下载整包），不宣称无差别 1:1。模拟回归不代表真机兼容性认证。

全量包和售后包任务只要有分区刷写失败，即使勾选「自动重启」，也不会在收尾时自动重启进系统。此保护不会更改下次任务的选项，也不会跳过原有清除数据步骤或阻止流程所需的 Fastboot / FastbootD 模式切换。

### 小米线刷

秋白工作室次级菜单的「欧加线刷」下方新增「小米线刷」。参考 VioletToolBox 的小米官方线刷流程，不引入其他功能。选择**已解压、包含脚本的 Fastboot 刷机包根目录**后，三种互斥模式分别执行原版 `flash_all.bat`（清除数据）、`flash_all_except_storage.bat`（保留数据）和 `flash_all_lock.bat`（清除数据并回锁 BL）；缺少所选脚本时拒绝开始，不自动替换模式。

脚本解析只用于进度估算：不要求 `%*`，变量路径、缺失镜像或无法解析的命令不再作为刷机准入条件，由原脚本检查并输出结果。开始前先异步执行只读的 `fastboot devices` 检测，必须恰好连接一台设备，再对该设备执行 `getvar product` 确认响应；每步最多等待 5 秒，检测期间可点击“取消检测”。无设备、多设备、检测失败或超时时不执行 BAT、不启动刷机进度，并恢复开始按钮。保持脚本内容不变，不向 BAT 追加 `-s` 或覆盖 `ANDROID_SERIAL`（`-s` 仅用于只读响应检测）。工作目录为内置 Fastboot 的提取目录，PATH 前置该工具目录，以适配本项目的资源部署方式；请只连接目标设备，检测完成后不要插拔设备，原脚本仍会处理设备选择。程序不会自动解锁、绕过授权或移除原脚本的机型/防回滚检查。开始前确认脚本可信、已备份数据和机型匹配；回锁模式有额外确认，执行前再次核对脚本摘要（不承诺锁定镜像内容）。

有可靠镜像计划时，按总字节数显示传输/稀疏分块/写入进度、速度与耗时；无法建立计划时使用不确定进度及日志百分比回退。100% 只在脚本正常退出、退出码为 0 且未检测到 `FAILED` / `error` / 中文“失败”“错误” / 型号不匹配等错误时显示。执行 BAT 前关闭命令回显；即使脚本自行开启回显，回显命令中的条件错误文案也不参与结果判定，真实错误输出仍会被识别，避免正常刷机被误判失败及进度停在 0%。不依赖 `Writing` 与 `OKAY` 同行；“脚本执行完成”不等于真机验证成功，仍需结合日志及设备状态确认。`Missmatching` 后 10 秒无新日志会出现提示，但不会杀死脚本或开放重复开始。刷写与其他设备操作互斥，期间防止关闭窗口或退出所属菜单；取消仅适用于刷机前的只读检测，实际刷写仍不提供强制停止。扩大窗口及可伸缩日志区域，模式选项横向排列以留出更多日志空间。模拟回归使用测试替身，不会接触真实设备。

### 可视刷写

秋白工作室次级菜单最末项「可视刷写」在共享工具窗口中打开对应标签，内容区域保留原来的 780 × 656 布局。窗口读取设备分区表并逐行展示「选择 / 分区名称 / 大小 / 类型 / 槽位 / 本地镜像 / 状态」，支持搜索、全选与双击绑定镜像；ADB（开机）模式用 `ls -l /dev/block/by-name`、`/proc/partitions` 与 `/proc/mounts` 联合得到分区、大小及挂载状态（普通权限读不到时改用 `su` 重试一次），Fastboot / FastbootD 模式解析 `fastboot getvar all`。

- **写入**：Fastboot 执行 `fastboot flash <分区> <镜像>`；ADB 先确认 `su -c id -u` 为 0，再用 `adb exec-in` 把镜像按 1 MiB 分块喂给 `dd`，全部数据送完才关闭 stdin。成功需同时满足退出码为 0、已喂字节数等于文件大小、发送缓冲清空，且 stderr 未出现权限、空间、只读、I/O（含 `Input/output error`）、管道、设备不存在等明确错误，避免 `dd` 提前 EOF 或退出码不可靠时把失败当成功；ADB 模式拒绝 Android sparse 镜像。该判定只说明命令与传输链没有报错，不做写后回读校验。
- **擦除**：Fastboot 执行 `fastboot erase`；ADB 优先 `blkdiscard -f`，不支持时退化为零填充 `dd`（需要已知分区大小，进度按字节推进）；stderr 中的明确错误同样判为失败。`frp` 允许擦除，但确认框会额外要求勾选 FRP 确认；`frp` 仍然禁止写入。
- **分区表口径**：与参考实现一致，解析时忽略名字含 `slot` 的条目与整盘节点 `sda`~`sdf`（被忽略的条目以提示形式写入日志）；逻辑分区（`dm-*`）保留，便于单独回读。`/proc/mounts` 标记为已挂载的分区在 ADB 模式下禁止写入/擦除（回读与备份不受影响），关闭「保护分区」不能绕过；`super` 在 ADB 模式下同样禁止写入/擦除，需改用 Fastboot/FastbootD。
- **备份字库**：ADB + Root 下把**除 userdata 外**的分区备份到 `OrangeTools_Backup_时间戳` 目录，可选 `.img` / `.bin`，逐分区显示进度与速率，完成后自动打开目录；`super` 等大分区耗时较长。
- **回读**：仅 ADB 模式，`adb exec-out` + `dd` 把裸块流式写入本地 `.img` / `.bin`，按分区大小显示进度与速率；`dd` 会按分区字节数限定块数，接收端再按同一长度截断，设备端 `dd` 打印到 stdout 的 `records in/out ... copied` 统计不会被写进镜像。Fastboot 没有读取分区的命令，按钮禁用并给出原因。
- **保护分区**：`gpt`、`prog_*`、`misc`、`super_empty`、`payload` 永久只读，只能回读；`frp` 禁止写入，但允许擦除，擦除前必须在确认框中额外勾选 FRP 确认；`userdata`、`metadata`、`persist`、`modemst1/2`、`fsg`、`fsc`、`oplusdycnvbk`、`oplusstanvbk` 等由「保护分区」开关控制，默认勾选，取消勾选需二次确认。`super` 不进入永久只读名单，只在 ADB 模式禁止写入/擦除。分区名与块路径同时做正则校验，外部输入不会直接拼进命令。
- **反馈与中止**：写入/擦除只在分区边界停止，回读可立即中止并删除半成品；运行中进度上限 99%，全部成功后才显示 100%，但 100% 只表示命令链路成功，不代表已做写后校验；日志按分区原地标记 `OK` / `Error`；任务进行中禁止关闭窗口，设备换机或模式变化立即中止并提示分区可能不完整。
- **目标与文件保护**：操作绑定读取分区表时的序列号和模式；选择文件、目录或确认过程中设备/分区表变化会取消旧计划。回读不覆盖已有同名备份，先写唯一暂存文件，完成时再次以不覆盖方式发布；失败时清理本次半成品。

边界：ADB 写入、擦除与回读需要设备已 Root；开机系统下写逻辑分区可能导致系统崩溃，建议改用 FastbootD；ADB 拒绝已挂载分区与 `super` 的写入/擦除；`frp` 只擦不写，擦除会清除 FRP 分区中的锁定数据且不可恢复，需要额外确认，上锁设备可能拒绝 Fastboot 擦除，程序不会自动解锁，也不承诺绕过锁屏或账号验证；不做写后回读或哈希校验，无法发现静默写入错误，也无法保证写入后能通过 AVB/vbmeta 校验或在 A/B 槽位切换后生效；挂载状态来自读表时的 `/proc/mounts` 快照，读表后新挂载的分区不会被重新探测。回读结果是裸块快照而不是文件系统备份，不生成 GPT 备份或 `rawprogram.xml`，也不做小米 BAT 脚本可视化（见「小米线刷」）；不自动解锁、不绕过 AVB、不进入 EDL。

### 镜像对比

配置页「外部工具」分组第 4 项「镜像对比」打开对比对话框：通过「选择」按钮或直接把文件拖到路径框（两个路径框都支持，一次只接受一个本地文件）选择两个镜像，再点击「开始对比」。

- **比较方式**：先比较大小，再按 1 MiB 分块逐字节比较；同时为两个文件计算 SHA-256。大小不同也会完整读取双方并给出哈希，首个差异偏移从 0 开始计数；长度不同且公共前缀相同时标注「较短文件在此结束」。只比较原始字节，不解析 sparse、分区或文件系统格式。
- **结果**：显示是否一致、双方精确字节数与 IEC 大小、双方 SHA-256（可选中复制）以及首个差异偏移；两个路径指向同一文件时只读取一次并附注说明。
- **运行**：对比在后台线程执行并显示百分比进度，「取消」在读取块边界停止；运行中关闭窗口会先请求取消再关闭，不同步等待慢速磁盘。QSettings 记忆上次两个路径（仅当文件仍存在时恢复）；只读取本地文件，不占用设备通道。

## 4. 构建与部署

### 编译准备

- Windows；Qt 6 的桌面开发组件；与该 Qt kit 匹配的编译器。
- 本机验证环境：**Qt 6.11.2 / MinGW 13.1 64-bit**。
- 整体缩放适配器使用该 kit 的 `gui-private` 开发头文件，运行包须携带匹配的 Qt DLL；升级 Qt 后需重新编译并运行 `tests/screen-scaling-tests.pro` 回归。
- 先确认 `resources.qrc` 中每个文件都存在。
- `qiubai/` 中的工具 exe/DLL 是编译输入，通过 `.gitignore` 的目录白名单纳入 Git；提交并推送完整项目后，正常克隆会带齐现有工具。`build/`、`OrangeToolsApp/`、`dist/` 中的构建产物和发布包仍然忽略。替换工具包时应使用可信、配套的文件，并保留和遵守各工具随附的许可证。

当前资源清单匹配本地工具包中的 `SDL3.dll`、`avcodec-62.dll`、`avformat-62.dll`、`avutil-60.dll`、`swresample-6.dll`。不要混用其他版本的 DLL；替换工具包时同时更新资源清单和完整性检查中的关键文件名。

### 工具资源与 Git 推送

`resources.qrc` 当前列出 40 项资源；发布测试从清单动态核对数量、大小及 SHA-256。仅提交资源清单不会上传其中引用的文件；工具 exe/DLL 也必须纳入提交。之前全局 `*.exe`、`*.dll` 规则误将这些输入文件排除，已针对 `/qiubai/*.exe` 和 `/qiubai/*.dll` 添加例外，不放开其他目录。

修改或更换工具文件后，将对应的 `qiubai/` 文件与资源清单变更一起提交，再推送。可用以下只读命令核对：

```powershell
git ls-files -- qiubai
git status --short --untracked-files=all -- qiubai
```

正常情况下，现有工具 exe/DLL 都应出现在已跟踪文件清单中，而不是被忽略；新增文件仍需 `git add` 后提交。Git 推送的是提交记录，不会自动上传未提交文件。不要用全项目强制添加来绕过忽略规则，也不要把构建目录或下载发布包混进源码提交。

### 默认构建与更新：raw 资源 + UPX

日常重新编译、更新统一采用 **Qt 内嵌资源不压缩（raw）+ 双遍 RCC（`resources_big`）+ 部署时 UPX**，兼顾程序目录和后续 RAR 分发大小。主程序和测试共用资源配置，提取后的工具内容不变；`deploy.ps1` 默认启用 UPX，只处理未签名主程序和 3 个 MinGW 运行库。需要显式传入 `-UpxPath`，或让 PATH 能找到 UPX；工具不存在时停止，不退回未压缩部署。日常流程更新 `OrangeToolsApp` 后由用户自行用 RAR 制作自解压，不自动生成分发 EXE。

`CONFIG+=uncompressed_resources` 显式选择默认 raw 配置；需要旧的 zlib 级别 9 / 阈值 0 方案时，主程序和测试均使用 **`CONFIG+=compressed_resources`**。两个选项同时指定仍会报错。需要未加壳版本时，部署显式传入 **`-UseUpx:$false`**；保护发布及四候选验证也显式关闭自动 UPX，保留其独立验证和候选压缩流程。主动调用 `release.ps1` 才会完整构建并比较 raw/zlib 与 UPX 四种下载候选，不属于日常更新步骤。

已有发布目录和下载包不会自动重制。配置切换请使用全新的独立构建目录，并重新运行 qmake；`resources.pri` 自身的修改也会触发 RCC 数据重新生成，避免沿用旧资源缓存。程序文件夹大小与压缩下载包大小是不同目标，下方历史对比保留了两种方案的取舍；这些数据不代表当前版本的大小或运行内存占用。

2026-11-13 的早期 zlib 方案曾让主程序从 **54.02 MiB 降至 26.07 MiB**，目录从 **90.25 MiB 降至 62.30 MiB**；这是未使用 UPX 的历史测量。随后采用当前 raw + UPX 方案，主程序进一步降至 **17.51 MiB**，目录降至 **52.41 MiB**；同文件 RAR 对比见下方“自行用 RAR 制作自解压”。40 项内嵌资源的长度、SHA-256 和提取结果均通过校验，启动与资源测试共 23 项通过，Qt 签名、依赖及隔离部署检查通过。以上目录数据不含自解压分发文件，也不代表运行内存占用。

### 用 Qt Creator

打开根目录 `OrangeTools.pro`，选择匹配的 Qt kit，使用独立构建目录进行 Release 构建。

### 用 PowerShell（从项目根目录执行）

下面的路径是本机示例，换机器后请改为实际安装路径：

```powershell
$project = (Resolve-Path '.').Path
$qtBin = 'D:\QT\6.11.2\mingw_64\bin'
$compilerBin = 'D:\QT\Tools\mingw1310_64\bin'
$upx = 'C:\Users\Administrator\.codex\tools\upx-5.2.1\upx-5.2.1-win64\upx.exe'
$env:PATH = "$qtBin;$compilerBin;$env:PATH"

New-Item -ItemType Directory -Path '.\build\release-check' -Force | Out-Null
Push-Location '.\build\release-check'
try {
    & "$qtBin\qmake.exe" (Join-Path $project 'OrangeTools.pro') 'CONFIG+=release' 'CONFIG-=debug'
    if ($LASTEXITCODE -ne 0) { throw 'qmake failed' }
    & "$compilerBin\mingw32-make.exe" -j2
    if ($LASTEXITCODE -ne 0) { throw 'Build failed' }
} finally {
    Pop-Location
}
```

产物为 `build/release-check/release/Orange Tools.exe`。**编译成功不等于已经部署：直接双击编译输出仍可能缺少 Qt DLL。默认请先执行下面的部署命令，再运行 `OrangeToolsApp/Orange Tools.exe`。**仓库根目录里旧的 `Makefile*`、`.qmake.stash` 是本地生成文件，不是源码入口；目录调整后请重新运行 qmake，不要沿用旧 Makefile。

### 打包给其他电脑运行

```powershell
# 使用本次 Release 产物和同一 Qt kit，默认执行 UPX
.\deploy.ps1 -ExecutablePath (Join-Path $project 'build\release-check\release\Orange Tools.exe') `
    -QtBinPath $qtBin -OutputDirectory (Join-Path $project 'OrangeToolsApp') `
    -CodecBinPath ((Split-Path $compilerBin -Parent) + '\opt\bin') `
    -UpxPath $upx -PreserveExistingFiles
```

脚本调用 `windeployqt`，复制匹配 Qt kit 的依赖并检查关键部署文件，再对允许的未签名文件执行 UPX 和解壳内容校验。上例使用 `-PreserveExistingFiles` 更新已有目录，保留配置、数据及其他既有文件；独立新部署不指定该开关时，脚本只按明确清单精简可选依赖。运行/分发时保持 **整个运行目录**完整，不能只发送主程序 exe；RAR 自解压文件由用户另行制作，UPX 工具不放入运行目录。

### 发布包体积、依赖精简与 UPX

以下为之前 zlib / UPX 发布方案的历史测量值，不代表现在版本的大小（**MiB = 1,048,576 字节**，不含构建中间文件；不是运行时内存占用）。普通构建现默认优先缩小程序文件夹，下方另保留了优先下载体积的历史对比：

| 阶段 | 完整发布目录 |
| --- | ---: |
| 原始部署包 | 99.57 MiB |
| zlib 压缩资源、不部署软件 OpenGL | 63.36 MiB |
| 再精简当前代码未使用的 9 项依赖 | 57.74 MiB |
| 再用 UPX 压缩未签名主程序/MinGW 运行库 | **56.36 MiB（13 个文件）** |

本轮减少 **7.01 MiB（11.06%）**，其中依赖精简节省 5.62 MiB，UPX 节省 1.38 MiB。与原始包相比总共减少 **43.22 MiB（43.40%）**。UPX 后主程序为 23.09 MiB；由于嵌入资源已经用 zlib 压缩，主 exe 的 UPX 收益只有 54 KiB，主要收益来自 MinGW 运行库。

#### 哪些依赖不再默认部署？

| 文件 | 当前可以不部署的依据 |
| --- | --- |
| `opengl32sw.dll` | 可选软件 OpenGL；当前没有 OpenGL/Qt Quick 界面，已在上一轮精简 |
| `D3Dcompiler_47.dll` | 可选着色器编译器；普通 Widgets 绘制未使用，精简后的绘制检查通过 |
| `Qt6Svg.dll`、`iconengines/qsvgicon.dll`、`imageformats/qsvg.dll` | 源码没有 SVG 加载；当前自绘图标不使用 SVG |
| `imageformats/qgif.dll`、`qico.dll`、`qjpeg.dll` | 源码没有 Qt GIF/ICO/JPEG 解码；PNG 解码仍可用，Neil.jpg 通过系统程序打开，Windows 程序图标由 RC 资源提供 |
| `generic/qtuiotouchplugin.dll` | 当前没有 TUIO 输入功能 |
| `tls/qcertonlybackend.dll` | 当前实际加载 Schannel 后端；移除后 TLS 能力检查通过 |

**仍保留** Qt Core/Gui/Widgets/Network、3 个 MinGW 运行库、Windows 平台插件、Windows 样式、网络信息插件、Schannel TLS 插件和 `qt.conf`。ADB、Fastboot、scrcpy、Payload 等 23 项嵌入资源全部保留；没有改动外部工具的 DLL 或许可证。

默认精简配置对应当前源码，不适用于任意 Qt 项目。以后增加 GIF/JPEG/ICO/SVG 图片、TUIO 或 OpenGL/Qt Quick 功能时，需要重新评估部署配置。恢复本轮可选依赖，或连同软件 OpenGL 一并恢复：

```powershell
.\deploy.ps1 -ExecutablePath (Join-Path $project 'build\release-check\release\Orange Tools.exe') `
    -QtBinPath $qtBin -OutputDirectory (Join-Path $project 'OrangeToolsApp') `
    -IncludeOptionalDependencies -UpxPath $upx -PreserveExistingFiles
.\deploy.ps1 -ExecutablePath (Join-Path $project 'build\release-check\release\Orange Tools.exe') `
    -QtBinPath $qtBin -OutputDirectory (Join-Path $project 'OrangeToolsApp') `
    -IncludeOptionalDependencies -IncludeSoftwareOpenGL -UpxPath $upx -PreserveExistingFiles
```

`resources.pri` 默认让主程序和测试使用 raw 资源和双遍 RCC，部署再用 UPX 压缩允许的未签名文件；启动提取流程和工具内容不变。可用 `CONFIG+=compressed_resources` 选择历史 zlib 配置。未测量启动耗时或 UPX 的运行时内存影响。

#### 使用 UPX，以及恢复未加壳版本

本机使用官方 UPX 5.2.1 发布包，下载 ZIP 的 SHA-256 已与官方发布资产提供的摘要核对。UPX 是构建工具，不放进发布目录；下例路径只适用于本机，其他电脑请改为实际安装路径：

```powershell
$upx = 'C:\Users\Administrator\.codex\tools\upx-5.2.1\upx-5.2.1-win64\upx.exe'
.\deploy.ps1 -ExecutablePath (Join-Path $project 'build\release-check\release\Orange Tools.exe') `
    -QtBinPath $qtBin -OutputDirectory (Join-Path $project 'OrangeToolsApp') `
    -UpxPath $upx -PreserveExistingFiles

# 恢复未加壳的精简发布包，保留在 build 中的原版不会被 UPX 修改
.\deploy.ps1 -ExecutablePath (Join-Path $project 'build\release-check\release\Orange Tools.exe') `
    -QtBinPath $qtBin -OutputDirectory (Join-Path $project 'OrangeToolsApp') `
    -UseUpx:$false -PreserveExistingFiles
```

`compress-release.ps1` 只处理未签名的主程序和 3 个 MinGW 运行库，保留重定位、导出、图标及 Windows 资源；先 `upx -t`，再解压比较代码、数据、资源等 PE 段的 SHA-256，通过后才替换发布文件。UPX 会重建 PE 头及导入表，因此解压后的整个文件不保证与原版逐字节相同；不要把该校验描述为“整个文件哈希不变”。

本机 Qt DLL/插件的数字签名均验证有效，**没有强制压缩这些签名文件**。原版 `build/release-check/release/Orange Tools.exe` 及其运行库保留未加壳状态。若安全软件拦截 UPX 版，优先重新部署未加壳版本；不要为加壳包关闭安全防护。没有启动主程序、连接手机或访问网络验证下载功能。

#### 自行用 RAR 制作自解压

当前日常默认已采用 **不压缩 Qt 资源 + UPX** 的 Release，再由用户使用 RAR 创建自解压。本轮主程序为 **17.51 MiB**、完整目录为 **52.41 MiB**；对相同 104 个文件使用 RAR 7.23、普通压缩、32 MiB 字典、非固实设置，RAR 数据从历史 zlib 版的 **35.44 MiB 降至 29.18 MiB**，减少 **6.26 MiB / 17.66%**。这些是未加自解压外壳的压缩数据大小，最终 EXE 还需加上 RAR 外壳，实际结果随选项变化。

沿用上文的 `$qtBin`、`$compilerBin` 和 `$upx`，从项目根目录运行。以下显式写出与默认相同的资源选项，使用独立任务目录重建；`resources_big` 使用双遍 RCC，UPX 仅处理主程序和 3 个 MinGW 运行库，并校验完整性及解壳后的 PE 内容段，Qt 签名文件保持原样：

```powershell
$project = (Resolve-Path '.').Path
. (Join-Path $project 'scripts\SingleExe.Common.ps1')
$task = New-ReleaseTemp (Join-Path $project ('TEMP\rar-runtime-' + (Get-Date -Format 'yyyyMMdd') + '-' + [guid]::NewGuid().ToString('N')))
$build = Join-Path $task 'app'
[IO.Directory]::CreateDirectory($build) | Out-Null
$oldPath, $oldTemp, $oldTmp = $env:PATH, $env:TEMP, $env:TMP
try {
    $env:PATH = "$compilerBin;$qtBin;$(Split-Path $compilerBin -Parent)\opt\bin;$oldPath"
    $env:TEMP = $task
    $env:TMP = $task
    Push-Location -LiteralPath $build
    try {
        Invoke-ReleaseTool "$qtBin\qmake.exe" @((Join-Path $project 'OrangeTools.pro'), 'CONFIG+=release', 'CONFIG-=debug', 'CONFIG+=uncompressed_resources', 'CONFIG+=resources_big', ('OUGA_CODEC_ROOT=' + (Split-Path $compilerBin -Parent) + '\opt')) (Join-Path $build 'qmake.log')
        Invoke-ReleaseTool "$compilerBin\mingw32-make.exe" @('-f', 'Makefile.Release', '-j2') (Join-Path $build 'make.log')
    } finally { Pop-Location }
    & (Join-Path $project 'deploy.ps1') -ExecutablePath (Join-Path $build 'release\Orange Tools.exe') `
        -QtBinPath $qtBin -OutputDirectory (Join-Path $project 'OrangeToolsApp') `
        -CodecBinPath ((Split-Path $compilerBin -Parent) + '\opt\bin') -PreserveExistingFiles `
        -UseUpx -UpxPath $upx
} finally { $env:PATH, $env:TEMP, $env:TMP = $oldPath, $oldTemp, $oldTmp }
```

UPX 临时文件自动放入当前项目内的 `$env:TEMP` 子目录；直接运行 `compress-release.ps1` 时也可用 `-ScratchDirectory` 指定全新的项目 TEMP 子目录。验证资源提取和部署依赖后，自行在 RAR 中打包程序目录内容；自解压输出放入 `dist/`，避免放回输入目录后被下次重复打包。配置、下载物、缓存等用户数据按用途自行选择，不混入无关分发文件。失败时保留本次 `$task` 的日志；成功后仅清理本次任务产物，不清空其他任务目录或整个 `TEMP`。

### 更小的下载包（7z）

若目标是缩小下载大小，而不是解压后的运行目录，使用 `package-release.ps1`。它把整个 `OrangeToolsApp/` 打成高压缩率的固实 7z 包，不改动程序或 DLL，也不删除运行依赖；不打包源码、工具输入目录、Git 或 build 中间文件。

本机验证结果：

| 内容 | 大小 |
| --- | ---: |
| 解压后的完整发布目录 | 56.36 MiB（13 个文件） |
| `dist/OrangeTools-Portable.7z` 下载包 | **32.22 MiB** |
| 下载体积减少 | **24.14 MiB / 42.83%** |

需先安装 7-Zip；脚本优先从 PATH、安装注册表和常规安装目录查找，不会联网下载或安装任何工具。在项目根目录执行：

```powershell
.\package-release.ps1

# 若未自动找到，可显式指定本机的 7-Zip 路径（不要重复执行已有输出的命令）
# .\package-release.ps1 -SevenZipPath 'D:\Program Files\7-Zip\7z.exe'

# 下次发布另存一个新文件；脚本拒绝覆盖/增量更新旧包，避免混入旧文件
# .\package-release.ps1 -ArchivePath '.\dist\OrangeTools-Portable-v2.7z'
```

脚本使用 7z 最高压缩级别、固实压缩、64 MiB 字典和 2 个压缩线程。本机产物实际使用 LZMA2 / LZMA / BCJ2。压缩后执行完整性检查，再直接读取每个文件解压后的字节流，与源文件的 SHA-256 比对；不生成解压测试副本，不启动主程序，也不操作设备。最后生成同名 `.7z.sha256` 校验文件。

现有 `dist/OrangeTools-Portable.7z` 及其校验文件继续保留；**优先下载体积时，推荐下方实测选出的 DownloadOptimized 包**。接收者应使用支持 7z 的软件完整解压，再打开 `OrangeToolsApp/Orange Tools.exe`；不要在压缩包内部直接运行，不要只解压一个 exe。原包解压后的占用仍是 56.36 MiB，功能和原发布目录一致。源码或工具包有更新时，先重新编译、部署，再打包；打包不会自动编译。

#### 完整离线包的进一步优化（2026-10-01 实测）

本轮只改变构建和压缩方式：不删除功能、工具或必需依赖，不改为联网下载。现有 `OrangeToolsApp/`、`dist/OrangeTools-Portable.7z` 及其校验文件保持原样。三种候选分别在独立构建和部署目录生成，包内顶层目录统一为 `OrangeToolsApp`。

| 方案 | 下载：字节 / MiB | 解压后文件总大小：字节 / MiB |
| --- | ---: | ---: |
| 原包基准：zlib 资源 + UPX | 33,781,514 / 32.22 MiB | 59,093,802 / 56.36 MiB |
| A：zlib 资源，不使用 UPX | 33,499,058 / 31.95 MiB | 60,545,322 / 57.74 MiB |
| **B：不压资源，不使用 UPX（选用）** | 29,443,815 / 28.08 MiB | 77,874,986 / 74.27 MiB |
| C：不压资源，主程序及未签名运行库使用 UPX | 30,434,051 / 29.02 MiB | 55,744,810 / 53.16 MiB |

这次历史实验最终选择 **B**，当时设为默认：RCC 使用 `--no-compress`，主程序和运行库均不使用 UPX，由外层 7z 统一压缩。当前日常流程已改为 raw + UPX；复现此历史下载方案需在部署时显式指定 `-UseUpx:$false`。当时下载比原包减少 **4,337,699 字节 / 4.14 MiB / 12.84%**。这是本机历史实测结果，不承诺未来版本得到同样大小；候选 C 虽然解压更小，但下载比 B 大 990,236 字节，因此当时不选用。该实验大小相同时优先无 UPX；只有严格小于原包才生成新的优化交付包。

**代价：**解压后文件总大小从 56.36 MiB 增至 **74.27 MiB**（不含文件系统分配开销）；其中未加壳主 exe 为 41,594,368 字节 / 39.67 MiB。没有测量启动时间和运行内存，不宣称运行性能提升。

**推荐下载交付物：**

- `dist/OrangeTools-Portable-DownloadOptimized.7z`
- `dist/OrangeTools-Portable-DownloadOptimized.7z.sha256`

优化包 SHA-256：`03E3A5DC2C98A87D3148B2C45B56C83FF06EC2F66F692C342DC5C8AA3BF25D66`。完整解压后运行 `OrangeToolsApp/Orange Tools.exe`；原发布目录和原包没有被替换。所有候选都使用原有参数 `-t7z -mx=9 -ms=on -md=64m -mfb=273 -mmt=2 -mtc=off -mta=off -spd -bsp0 -sccUTF-8`，本机 7-Zip 26.02 实际使用 LZMA2 / LZMA / BCJ2。

**验证范围：**

- A/B/C 均在隔离 Qt 开发环境的各自发布目录运行回归测试，均为 **11 passed / 0 failed**；23 项内嵌资源的大小和 SHA-256 与原始工具一致。主程序与测试生成的 RCC 资源源码在各自配置下逐字节相同。
- 每个候选均通过 Windows 平台插件、隐藏 Widgets 绘制、PNG 解码、Schannel TLS 1.2 能力检查；12 个 PE、121 项静态 DLL 导入未发现缺失。C 的加壳模块检查对应未加壳原版，不把 UPX 壳导入表当成完整依赖表。
- 每个候选的 8 个 Qt DLL/插件签名均为 Valid，且 SHA-256 与原发布文件一致；没有强压签名 DLL，也没有改动原始工具文件。C 的 4 个未签名加壳文件另经 UPX 测试、解压及 PE 代码/数据/资源段哈希验证。
- 三个候选包均通过完整性及逐文件解压字节流 SHA-256 检查。最终交付包再次执行完整性检查、实际解压并比对全部 **13 个文件**的 SHA-256，解压目录加载检查也通过；没有混入测试程序、Qt6Test.dll、源码或构建中间文件。
- 未启动主程序，未连接手机，未执行刷写或真实网络功能；TLS 检查没有进行 HTTPS 握手。原发布目录、原下载包及校验文件、原始工具的哈希均未改变。

**复现历史下载方案：**本机使用 Qt 6.11.2 / MinGW 13.1 64-bit；其他机器请替换工具路径。主程序和测试均显式加入 `CONFIG+=uncompressed_resources`，与当前默认 raw 一致；部署显式关闭 UPX，复现当时仅由外层压缩的方案。zlib 仍可通过 `CONFIG+=compressed_resources` 显式选择。以下命令创建全新的独立目录，不覆盖旧包，不启动主程序：

```powershell
$ErrorActionPreference = 'Stop'
$project = (Get-Location).Path  # 在项目根目录执行
$qtBin = 'D:\QT\6.11.2\mingw_64\bin'
$compilerBin = 'D:\QT\Tools\mingw1310_64\bin'
$sevenZip = 'D:\Program Files\7-Zip\7z.exe'
$work = Join-Path $project ('build\download-optimized-' + [guid]::NewGuid().ToString('N'))
# 本机已经交付优化包；复现另存新名称，仍然拒绝覆盖已有输出
$archive = Join-Path $project 'dist\OrangeTools-Portable-DownloadOptimized-Rebuilt.7z'
$oldPath = $env:PATH
try {
    $env:PATH = "$qtBin;$compilerBin;$oldPath"
    $projects = @(
        @{ Name='app'; File='OrangeTools.pro' },
        @{ Name='tests'; File='tests\readabilitytests.pro' },
        @{ Name='smoke'; File='tests\deploymentsmoke.pro' }
    )
    foreach ($item in $projects) {
        $build = Join-Path $work $item.Name
        New-Item -ItemType Directory -Path $build | Out-Null
        Push-Location -LiteralPath $build
        try {
            & "$qtBin\qmake.exe" (Join-Path $project $item.File) 'CONFIG+=release' 'CONFIG-=debug' 'CONFIG+=uncompressed_resources'
            if ($LASTEXITCODE -ne 0) { throw 'qmake failed' }
            & "$compilerBin\mingw32-make.exe" -j2
            if ($LASTEXITCODE -ne 0) { throw 'Build failed' }
        } finally { Pop-Location }
    }
    $release = Join-Path $work 'deploy\OrangeToolsApp'
    # 显式关闭默认 UPX；不改动已有 OrangeToolsApp 或原下载包
    & (Join-Path $project 'deploy.ps1') -ExecutablePath (Join-Path $work 'app\release\Orange Tools.exe') -QtBinPath $qtBin -OutputDirectory $release -UseUpx:$false
    # 开发环境资源回归；显式写日志，避免 Windows 控制台不显示 Qt Test 输出
    $testLog = Join-Path $work 'regression.txt'
    & (Join-Path $work 'tests\release\ReadabilityTests.exe') -platform offscreen -o "$testLog,txt"
    if ($LASTEXITCODE -ne 0) { throw 'Tests failed' }
    Get-Content -LiteralPath $testLog
    # 此检查隔离开发环境，从新发布目录加载插件；不启动主程序
    & (Join-Path $project 'tests\check-deployment.ps1') -OutputDirectory $release -SmokeExecutable (Join-Path $work 'smoke\release\DeploymentSmoke.exe')
    & (Join-Path $project 'package-release.ps1') -ReleaseDirectory $release -ArchivePath $archive -SevenZipPath $sevenZip
} finally { $env:PATH = $oldPath }
```

对比其他候选时，A 的主程序/测试 qmake 命令均将 `CONFIG+=uncompressed_resources` 替换为 `CONFIG+=compressed_resources`，部署保留 `-UseUpx:$false`；C 保留 raw 资源配置，将部署参数改为 `-UseUpx -UpxPath $upx`。每个候选使用不同的工作目录和压缩包名称，包内均保持 `OrangeToolsApp`，打包参数不变。复现命令中的回归使用开发环境；当时验收还把对应测试程序和 Qt6Test.dll 临时放到每个候选目录，在隔离环境下测试，打包前已移除。

早期下载优化实验目录（`build/download-opt-20261001-92ffa206/`、`build/default-download-20261001-b47a124b/`）已在 2026-10-22 目录整理中清理；实验结论保留，构建材料可按第 4、5 节重新生成。

### 双击提示缺少 Qt6Gui.dll 等运行库

先确认没有只复制一个 exe，或直接运行尚未部署的编译输出。不要从不明网站下载单个 DLL；使用本项目的 `deploy.ps1`，由编译时同一个 Qt kit 的 `windeployqt` 部署运行库和插件。

默认部署后运行 `OrangeToolsApp/Orange Tools.exe`，分发整个 `OrangeToolsApp/`。如果仅为本地调试，需要在原 Release 输出目录直接双击运行，也可以在项目根目录执行：

```powershell
.\deploy.ps1 -ExecutablePath '.\build\release-check\release\Orange Tools.exe' -QtBinPath 'D:\QT\6.11.2\mingw_64\bin' -OutputDirectory '.\build\release-check\release' -UseUpx:$false
```

这会将运行库和插件部署到该 Release 目录，显式关闭 UPX 以保留原始构建产物，不启动主程序。构建目录还包含 `.o`、MOC/RCC 生成源码等中间文件，因此对外分发仍应使用独立的 `OrangeToolsApp/`。

## 5. 回归测试

`release.ps1` 与 `build-protected-release.ps1` 共用 `scripts/release-regressions.ps1`：登记全部 `tests/*.pro`，按普通回归、启动链和部署探针分阶段执行。新增工程漏登记、登记目标与 `.pro` 不符、重复或失效条目会在构建前报错。Ouga、OpenList、投屏与可视刷写使用 Windows 平台，平台环境同时传递给测试子进程，其余按清单参数运行；预览文件和隔离用户目录写入各自构建目录。`tests/test-release-regressions.ps1` 验证登记完整性、函数选择和成功/失败后的环境恢复。

发布回归维持零失败、零意外跳过。OpenList 的真实云端 `liveGuestListing` 与依赖符号链接权限的 `linkedDirectoryRejected` 明确排除并记录理由，其余函数从编译后的测试程序枚举执行；内置 7-Zip 集成测试仍执行，不启用真实云端访问。权限相关用例可在具备条件的环境单独运行。

`tests/configdownloadtests.cpp` 验证有界下载、原子替换、取消与无效内容保留原文件，以及后台任务去重、界面线程响应、订阅者销毁和退出等待；配置页的异步查找、解压及重复点击由设备操作测试中的假工具验证。

`tests/readabilitytests.cpp` 验证 Orange Tools 应用名、公共菜单按钮的顺序/布局/样式、密码框外观、默认密码、空密码、错误后重试及三次错误退出，以及授权后沿用原密码框的后台准备、成功/失败收尾、重复提交与关闭拦截；另逐项读取资源清单，将内嵌资源的长度和 SHA-256 与原始文件比对，确认不同资源配置下内容保持一致。主程序和测试使用同一份 `resources.pri`，默认均为 raw 资源和双遍 RCC；测试构建本身不自动加 UPX。测试仅在内存中读取/解压资源，或释放到显式隔离的项目 TEMP，不提取到运行目录、不启动主程序、不调用设备工具、不访问网络。

`tests/imagecomparetests.cpp` 覆盖镜像对比的纯逻辑：完全一致、同大小不同内容、1 MiB 块边界上的差异偏移、大小不同但前缀相同、空文件、同一路径、缺失文件/目录与取消，并核对哈希与 `QCryptographicHash` 的独立计算结果一致。`tests/screencasttests.cpp` 另验证配置页 2×2 入口布局、对话框的对比结果与错误提示，以及拖拽只接受单个本地文件。

在第 4 节设置好 `$qtBin`、`$compilerBin` 和 PATH 后执行：

```powershell
New-Item -ItemType Directory -Path '.\build\readability-tests' -Force | Out-Null
Push-Location '.\build\readability-tests'
try {
    & "$qtBin\qmake.exe" '..\..\tests\readabilitytests.pro' 'CONFIG+=release' 'CONFIG-=debug'
    if ($LASTEXITCODE -ne 0) { throw 'Test qmake failed' }
    & "$compilerBin\mingw32-make.exe" -j2
    if ($LASTEXITCODE -ne 0) { throw 'Test build failed' }
    & '.\release\ReadabilityTests.exe' -platform offscreen
    if ($LASTEXITCODE -ne 0) { throw 'Tests failed' }
} finally {
    Pop-Location
}
```

### 退出进程隔离测试

`tests/processmanagertests.cpp` 只启动测试程序自己的副本（模拟 `adb.exe`、`fastboot.exe`、`cmd.exe` 和外部工具），不运行实际设备工具、不连接设备、不访问网络。验证受管进程退出、外部同名实例存活、空清理与重复清理、对象销毁、正常结束自动释放、进程复用、启动失败、退出时不继续多步骤命令、CMD 控制台创建参数、`aboutToQuit` 清理，以及共享派生服务保留。CMD 参数测试不实际弹出窗口；可见控制台的交互仍需手动验收。

显式按名称清理的回归使用带本次测试 PID 和随机标识的独立 helper 名称，验证同名多实例结束、大小写匹配、相近名称保留、实际退出后回调及上下文销毁取消；不会按真实 `adb.exe` / `fastboot.exe` 名称执行全局清理。设备操作和投屏回归注入隔离的清理回调，覆盖重启后的操作锁、监控恢复与失败复核。

使用独立的新构建目录（示例目录已存在时另选名称），并沿用上面的 Qt/编译器 PATH：

```powershell
$processTestBuild = '.\build\process-manager-tests'
if (Test-Path -LiteralPath $processTestBuild) { throw '请选择新的独立测试构建目录' }
New-Item -ItemType Directory -Path $processTestBuild | Out-Null
Push-Location $processTestBuild
try {
    & "$qtBin\qmake.exe" '..\..\tests\processmanagertests.pro' 'CONFIG+=release' 'CONFIG-=debug'
    if ($LASTEXITCODE -ne 0) { throw 'Process test qmake failed' }
    & "$compilerBin\mingw32-make.exe" -j2
    if ($LASTEXITCODE -ne 0) { throw 'Process test build failed' }
    & '.\release\ProcessManagerTests.exe' -o 'results.txt,txt'
    $testExitCode = $LASTEXITCODE
    Get-Content -LiteralPath 'results.txt'
    if ($testExitCode -ne 0) { throw 'Process tests failed' }
} finally { Pop-Location }
```

测试副本与日志仅存在该构建目录，不属于发布文件。相同构建可重复运行；测试程序重新编译后请另用新目录，避免使用旧的 helper 副本。

### 资源提取占用测试

`tests/resourceextractortests.cpp` 只解包到测试自己的临时目录，不触碰 `%LOCALAPPDATA%`，不启动主程序、不连接设备。测试用拒绝写入/删除共享的只读句柄模拟运行中的 `adb.exe`，验证：内容一致且被占用的文件会被复用、缺失或不同的文件会被重写、半删除目录可以自愈、内容不同且被占用的文件会进入失败列表（`source.properties`、`Neil.jpg`）。运行前把 `TEMP`/`TMP` 指向项目 `TEMP/<task-id>`，否则 `initTestCase` 会拒绝执行。

```powershell
$resourceTestBuild = '.\build\resource-extractor-tests'
if (Test-Path -LiteralPath $resourceTestBuild) { throw '请选择新的独立测试构建目录' }
New-Item -ItemType Directory -Path $resourceTestBuild | Out-Null
Push-Location $resourceTestBuild
try {
    & "$qtBin\qmake.exe" '..\..\tests\resourceextractortests.pro' 'CONFIG+=release' 'CONFIG-=debug'
    if ($LASTEXITCODE -ne 0) { throw 'Resource test qmake failed' }
    & "$compilerBin\mingw32-make.exe" -j2
    if ($LASTEXITCODE -ne 0) { throw 'Resource test build failed' }
    & '.\release\ResourceExtractorTests.exe' -o 'results.txt,txt'
    $testExitCode = $LASTEXITCODE
    Get-Content -LiteralPath 'results.txt'
    if ($testExitCode -ne 0) { throw 'Resource extraction tests failed' }
} finally { Pop-Location }
```

### 发布目录加载检查

`tests/deploymentsmoke.cpp` 创建隐藏的 Widgets 界面并抓取绘制结果，读取 PNG，检查 Windows 平台插件及 Schannel TLS 1.2 能力。不启动主程序、不解包资源、不显示窗口、不联网、不操作设备。

```powershell
New-Item -ItemType Directory -Path '.\build\deployment-smoke' -Force | Out-Null
Push-Location '.\build\deployment-smoke'
try {
    & "$qtBin\qmake.exe" '..\..\tests\deploymentsmoke.pro' 'CONFIG+=release' 'CONFIG-=debug'
    if ($LASTEXITCODE -ne 0) { throw 'Smoke qmake failed' }
    & "$compilerBin\mingw32-make.exe" -j2
    if ($LASTEXITCODE -ne 0) { throw 'Smoke build failed' }
} finally {
    Pop-Location
}
.\tests\check-deployment.ps1
```

检查脚本临时把测试程序复制到发布目录，隔离 Qt 开发环境的 PATH/插件设置，测试结束后删除临时 exe 并恢复环境变量。它不会执行 `Orange Tools.exe`，也不会向 Windows 系统目录复制 DLL。

最终静态导入检查覆盖发布包的 12 个 PE 模块，共 121 项 DLL 导入，未发现缺失。对已加壳的 4 个模块检查对应的加壳前原版，其余 Qt 模块直接检查发布文件；这是静态依赖检查，不能代替动态插件和外部工具的功能联调。检查报告保存在 `build/dependency-check-results.txt`。

本轮精简包和 UPX 包的加载检查均通过；使用 UPX 发布运行库和精简插件运行回归测试，结果为 **11 passed / 0 failed**，23 项嵌入资源的大小/SHA-256 一致。TLS 检查仅验证本地后端和协议能力，没有进行真实 HTTPS 握手。真实投屏、刷写、Root 修复、网络下载和 Payload 解包仍需要人工联调；测试通过不代表已验证所有外部工具或手机型号。


## 6. 常见修改应该改哪里？

| 想改什么 | 位置与注意事项 |
| --- | --- |
| 应用名称 / exe 文件名 | `src/app/version.h` 的 `APP_NAME` 和 `OrangeTools.pro` 的 `TARGET`；同时调整 `deploy.ps1` 的默认路径 |
| 默认密码 / 版本 / 监控间隔 | `src/app/version.h`；密码错误次数在 `passworddialog.cpp` 的 `MaxPasswordAttempts` |
| 主菜单标题或顺序 | `MenuWidget::setupUI()` 中的按钮文本；同步调整头文件 `MenuAction` 的顺序和动作分支 |
| 菜单按钮高度、颜色、消息框 | `UIHelper`；三个纵向菜单共用 `createMenuButtons()` |
| 设备连接检测和公共设备信息 | `DeviceManager`；保持监控引用成对申请/释放 |
| 投屏参数 / 文件拖拽 | `DeviceInfoWindow::startScrcpy()` / `transferNextFile()` |
| 新修复或安装步骤 | `RepairWindow`；给阶段命名，处理成功/失败，并恢复禁用按钮 |
| 下载地址 / 下载文件类型 | `ConfigWindow` 管理编号和界面状态；`ConfigIoService` 在工作线程执行下载、写盘、缓存查找与目录准备；目录按编号隔离 |
| 外部程序启动方式 | `ExternalLauncher`；普通 GUI 先走 `ProcessManager`，控制台/UAC 程序用 Shell 启动，失败原因由 Win32 错误映射 |
| 加一个功能窗口 | 在 `src/ui/` 添加 .cpp/.h，在 `OrangeTools.pro` 注册，然后在主菜单接入；不要忘记关闭和最小化流程 |
| 更新内嵌工具 | 更新 `qiubai/`、`resources.qrc`；关键工具名变化时同步更新 `IntegrityChecker::getCriticalFiles()`；重新编译 |
| 调整发布包体积 | `resources.pri` 控制资源压缩；`deploy.ps1` 控制可选依赖；`compress-release.ps1` 只对指定未签名文件做 UPX；修改后运行发布加载检查 |

### 下载配置的格式

运行时配置文件为 `%LOCALAPPDATA%/qiubai/download_config.txt`，不存在时从 `ConfigWindow::downloadConfig()` 中配置的地址下载。程序跳过第一行标题，后续每行是：

```text
编号|类型|文件名|下载URL
1|exe|ExampleTool.exe|https://example.invalid/ExampleTool.exe
2|zip|AnotherTool.exe|https://example.invalid/AnotherTool.zip
```

示例地址仅展示格式，不是实际下载源。编号 1–6 对应六个动态按钮，配置在每次启动时重新拉取；**同一次运行内修改远程配置不会立即生效，重启 Orange Tools 后才会重新下载配置并按新内容执行**。

处理流程：

1. 每个编号独立保存到 `%LOCALAPPDATA%/qiubai/config-tools/<编号>/`，不使用共享目录，也不会覆盖根目录的内置 `adb.exe`、`fastboot.exe` 等工具。
2. 按文件头校验下载内容：`exe` 必须为 `MZ`，`zip` 接受 ZIP（`PK`）或 7z 魔数；缓存无效时重新下载，只有新文件完整下载且校验通过后才原子替换。失败或取消保留旧文件，但不会启动无效缓存。
3. `exe` 校验通过后直接启动；`zip` 由随包分发的内置 `7z.exe`/`7z.dll` 解压到 `config-tools/<编号>/app/`（不再使用 PowerShell），再按配置的文件名在该目录内查找并启动。
4. 启动方式按目标程序类型自动选择：普通 GUI 程序走受管进程（退出 Orange Tools 时结束）；需要管理员权限（UAC）或控制台子系统的程序由 Windows Shell 启动，效果等同资源管理器双击。UAC 取消、权限被拒、文件损坏或缺少运行库等情况会显示具体原因，而不是笼统的“无法启动”。

网络对象、64 KiB 分块写盘、提交文件、递归查找和解压目录准备均在后台任务中执行，界面只更新进度与结果。启动预热与配置窗口对同一配置文件共用一次下载；同一编号从查找到解压完成持续禁用，避免重复任务。销毁订阅窗口会取消无人使用的任务；退出先拒绝新任务、取消并等待所有后台线程结束，再停止受管进程并继续既有目录清理流程，避免清理后后台重新写入。

查找已解压的程序时，先直接检查解压根目录；首次递归查找会跳过不可能得到更短目标路径的目录，并在本次运行中缓存成功找到的嵌套路径。再次打开时检查缓存文件及其父目录，文件移动、删除或重新解压后重新查找；不沿符号链接或目录联接访问其他目录。下载按钮分别显示“查找程序”“连接下载”“检查文件”，文件类型检查只读取文件头，不计算整包 MD5/SHA-256。

配置约束与边界：

- 固定 6 个配置项，编号 1–6；仅接受 HTTPS 地址。
- 类型只支持 `exe` / `zip`；`exe` 的文件名必须以 `.exe` 结尾。
- `zip` 的“文件名”字段表示**压缩包内要启动的目标文件名**，不是压缩包文件名；压缩包内同名文件建议唯一。
- 不支持给下载的程序附加命令行参数；是否弹出 UAC 由目标程序自己的清单决定，Orange Tools 不会主动提权。
- 由 Shell 启动的控制台/UAC 程序不纳入受管进程：运行期间不占用设备通道，退出 Orange Tools 后也可能继续运行；运行目录清理可能因文件占用失败。
- 文件头校验只用于拦截 HTML 错误页、损坏或伪装缓存，不是数字签名或来源安全验证。**下载后会执行文件，必须确认配置和下载来源可信。**

## 7. 当前实现的边界

- 密码是源码中的普通字符串，反调试和“资源非空”检查都不能当作完整的安全防护。
- `main()` 当前只检查调试器和嵌入资源的存在、可读与非空；不执行可信哈希比对。
- 主启动流程没有独立的 ADB Server 预启动步骤。资源准备在工作线程完成，界面中的进程启动、通道交接和进程停止不再调用同步等待；ROM 版本和下载链接改为异步请求续接，机型/版本选择仍使用会处理界面事件的模态对话框，因此不能称为“所有操作都完全非阻塞”。同步启动辅助只存在于测试夹具，不进入生产接口。
- 当前命令没有统一用 `-s` 选择设备，建议一次只连接一台设备。
- 连接判断依赖共享缓存；部分流程只监听 `finished`，外部工具启动失败时的 `errorOccurred` 处理并不完整。
- 资源提取只有在每个内嵌文件都已存在且内容一致、或写入成功时才返回成功；被占用的工具需要内容一致才能复用，工具版本更新时仍可能要求先结束旧 ADB Server。
- 调试器会被启动检查拒绝。此次整理保留该行为；如果要进行调试，请先明确如何调整检查策略。

## 8. 本次可读性整理

- 源码按 `app / ui / services` 分组，qmake 路径同步调整。
- 密码窗口实现从头文件拆到 .cpp，默认密码统一使用配置，保留原有实际密码。
- 菜单按钮创建和消息框居中共用辅助代码；主菜单重复的窗口开关逻辑合并。
- 主菜单/修复菜单使用具名动作；APK、模块和 Root 管理器使用具名枚举状态。
- 下载配置由“反复拼接/拆分字符串”改为结构体；移除主菜单中空的兼容函数与无用状态。
- 校正资源清单中与本地工具包不一致的旧 DLL 名及不存在的资源项，并增加独立回归测试。

## 9. 目录维护与可清理文件

整理后的放置规则：

- 根目录只允许 `AGENTS.md` 白名单中的工程入口、文档/许可和约定目录；新文件不得直接放在根目录。
- 构建输出只进 `build/<task-id>/`，部署只写 `OrangeToolsApp/`，发布包只写 `dist/`，临时/一次性文件只进 `TEMP/<task-id>/`。
- 可随时删除的只有可再生产物：`build/<task-id>/`、`TEMP/<task-id>/`、`dist/` 中旧交付、`OrangeToolsApp/_deployment_smoke.exe`。保留最近一次验证构建和当前运行包。
- 不删除 `src/`、工程/资源/许可输入、`.git/`、`qiubai/` 工具及 DLL、当前 `OrangeToolsApp/` 运行文件；不使用 `git clean -fdx`。

任务收尾自检：

```powershell
pwsh -NoProfile -File .\scripts\check-workspace.ps1
pwsh -NoProfile -File .\scripts\check-workspace.ps1 -Strict
```

普通模式把 TEMP/build 多目录等作为警告；`-Strict` 会把警告升级为失败。脚本只读，不会删除文件。清理仍按任务手动确认，不提供整目录一键清空命令。

`OrangeToolsApp/` 保留为当前可运行包，但不会随源码修改自动更新；如需最新版本，请先按第 4 节重新编译和部署。`dist/` 中现存的历史交付名为 `OrangeTools-Single-Icon.exe`；新 `release.ps1` 默认输出仍为 `OrangeTools-Single.exe`，不会自动覆盖。

本项目自身源码采用 MIT 许可证；Qt、ADB、scrcpy、Payload 及其他分发工具遵循各自许可证。

## 10. 全功能单 EXE 发布（新默认入口）

**新入口是 `release.ps1`**：默认从当前工作树快照完整构建，比较四种单 EXE 候选，全部验证通过后更新本工作树 `OrangeToolsApp`，交付 `dist/OrangeTools-Single.exe` 和可选的 `.sha256`。不提交运行包、不自动推送、不覆盖已有交付文件；桌面工作目录 `D:\Users\Administrator\Desktop\新版本\OrangeToolsApp` 不会自动更新。

接收者只需一个 EXE：包含现有离线工具、Qt 动态库、MinGW/bzip2 运行库及许可材料，不联网下载依赖，也不要求安装 PowerShell 或 7-Zip。**单文件指分发文件只有一个，不是零解压、零磁盘占用。**日常 qmake + 部署使用 raw 资源和 UPX，由用户自行制作 RAR；本节主动调用的单 EXE 发布仍显式比较 raw/zlib 候选，并在内部基础部署时传入 `-UseUpx:$false`，避免提前加壳干扰比较。旧 7z 入口和旧包不变，没有改成静态 Qt。

### 10.1 脚本职责与复现

- `release.ps1`：选定同一 Qt Release kit；源码快照、构建、回归、干净部署、四候选比较、依赖/签名验证、工作树部署和交付。实验和日志全部位于独立系统 TEMP（发布脚本内部例外；手工实验仍放项目 `TEMP/`），不以旧运行目录为打包输入。
- `package-single-exe.ps1`：低层打包器，**必须显式传入已验证的全新 `-ReleaseDirectory`**；严格检查文件清单、模块 pin 和许可证，复制到 TEMP 后可选 UPX，再创建 SFX、实际解压并逐文件比对。单独使用不能代替完整构建/回归流程。
- `scripts/SingleExe.Common.ps1`：安全路径、SHA-256 清单、许可证收集、Qt 文件签名、PE 依赖和部署烟雾验证。
- `tests/test-single-exe.ps1` / `tests/fixtures/sfxprobe.cpp`：以只写测试标记并短暂等待的无害程序验证 SFX 生命周期，**不启动真实主程序**。
- `tests/test-release-scripts.ps1`：验证禁止已有文件覆盖、模块篡改、TEMP 越界和测试残留串包等保护。

以下命令从项目根目录运行；UPX 路径替换为你保留的 UPX 可执行文件。Qt 许可证和匹配离线 Qt Docs 默认从 Qt 安装根目录查找，也可以传 `-QtLicensePath`、`-QtDocsPath`。未找到工具/许可材料时停止，不自动下载替代品。

```powershell
pwsh -NoProfile -File .\release.ps1 `
  -QtBinPath 'D:\Qt\6.11.2\mingw_64\bin' `
  -CompilerBinPath 'D:\Qt\Tools\mingw1310_64\bin' `
  -SevenZipPath 'D:\Program Files\7-Zip\7z.exe' `
  -UpxPath 'C:\Tools\upx\upx.exe' `
  -OutputPath .\dist\OrangeTools-Single.exe
```

可选参数：`-SfxPath`（字节必须匹配固定模块）、`-Jobs`（默认 4）。已有输出需自行保留并另选 `-OutputPath`，脚本拒绝覆盖 EXE 和校验文件。显式选择旧格式时，在同一命令中改用：

```powershell
-Format 7z -OutputPath .\dist\OrangeTools-Portable-New.7z
```

### 10.2 固定模块、压缩与启动行为

安装型模块是 **官方 7-Zip Extra 9.20（2010）的 `7zS.sfx`**，不是普通只解压的 `7z.sfx`，也不是第三方改装壳。模块随源码保存在 `third_party/7zip-sfx/`，`module.json` 固定官方来源、版本、140,288 bytes 和 SHA-256：

```text
998F55C1B61BE2C7E0C5F11673B03C36BD7BB941273FCF956CAA1B746C08178F
```

来源与对应源码链接见该目录 README；原版许可和说明也嵌入发布包。**这是历史模块，不是最新版本；hash 固定不代表没有安全缺陷。**更新模块必须重新审查并重跑完整候选和探针；接收者应从可信发布渠道获取并核验校验值。

组成：`7zS.sfx + UTF-8 配置 + 固实 7z 数据`。四候选统一使用兼容模块的 LZMA、`-mx=9 -m0=LZMA -mf=off -ms=on -md=64m -mfb=273 -mmt=2`，关闭创建/访问/修改时间元数据。配置直接调用带引号的释放目录绝对路径 `Orange Tools.exe`，不通过批处理或 PowerShell。

双击后释放到独立系统 TEMP 子目录，启动主程序并等待退出，正常退出后由 SFX 清理自己的释放目录；并发启动使用不同目录。强制终止、崩溃、杀毒占用或子工具未退出可能留下残留；**不清理既有 AppData 工具、配置或用户数据**。EXE 未签名，系统或杀毒软件可能提示风险；不保证绕过 SmartScreen/杀毒检测。

### 10.3 当前源码的四候选实测

下表是 2026-10-05 本次相同源码和 kit 的完整离线单 EXE；不是以前 28.08 MiB 或 23 项资源版本的数据。按验证通过后的 EXE 字节数选择最小；相同时先选不用 UPX，再选 raw。不声称全局理论最小。

| 候选 | 资源配置 | UPX | 单 EXE 字节数 | 下载 MiB | 解压文件总字节数 | 解压 MiB |
|---|---|---|---:|---:|---:|---:|
| **A（最终选择）** | raw，不压缩 | 否 | **34,365,334** | **32.77** | 91,825,341 | 87.57 |
| B | zlib | 否 | 40,247,638 | 38.38 | 67,889,341 | 64.74 |
| C | raw，不压缩 | 是 | 34,876,049 | 33.26 | 60,091,069 | 57.31 |
| D | zlib | 是 | 40,660,323 | 38.78 | 65,801,405 | 62.75 |

MiB = 1,048,576 bytes；解压大小是包内 99 个文件的内容总和，不包含文件系统簇、后续 AppData 数据或子工具运行缓存。A 比 C 小 510,715 bytes：本次 UPX 减少了运行目录大小，但没有减少外层压缩后的下载大小，因此不采用。

交付：`dist/OrangeTools-Single.exe`（仅此文件即可运行），`dist/OrangeTools-Single.exe.sha256` 为可选校验文件。最终 EXE 的 SHA-256：

```text
2B9DA0F1300E4EAE2276AB0FCC5679C253F55F19539AD8D977BCA5EE2AA69F7E
```

本次工具：Qt 6.11.2 MinGW 64-bit Release、GCC 13.1.0、7-Zip 26.02 x64、UPX 5.0.2。UPX 仅用于 C/D 比较；胜出 A 不含 UPX 加壳。默认入口以后仍会按当前源码重新比较，不硬编码永远选 A。

UPX 只在 TEMP 副本中处理未签名主程序和三项允许的 MinGW DLL；签名 Qt DLL、原始工具不加壳。每项执行 `upx -t` 和解壳代码/资源段内容验证。UPX 会重建 PE 头与导入表，因此记录整体 SHA-256，但不错误地要求解壳文件整体 hash 等于原始文件。

### 10.4 验收范围与限制

本次完整流水线验证通过（以下为 QtTest 报告的 passed 数，全部 **0 failed / 0 skipped**）：

| 回归套件 | 通过数 |
|---|---:|
| ReadabilityTests — raw | 11 |
| ReadabilityTests — zlib | 11 |
| ProcessManagerTests | 16 |
| DeviceOperationTests | 34 |
| OugaDependencyTests | 83 |
| OugaTests — Windows 原生平台 | 1,004 |
| OugaNetworkTests — 本机 loopback | 24 |

- raw/zlib 两套均按当前 `resources.qrc` **40 项**核对内嵌文件大小和 SHA-256；每种配置的主程序、ReadabilityTests 和 DeploymentSmoke 的生成 `qrc_resources.cpp` SHA-256 相同，匹配资源配置和 Release kit。
- A/B/C/D 每个候选均通过压缩数据完整性、实际解压的 **99 文件**清单/大小/SHA-256 检查、传递 PE 依赖检查、**10 个 Qt DLL/插件签名**及 kit 文件 hash 检查、许可材料检查，以及 Windows 绘制、PNG、Schannel TLS 能力、Concurrent 实际执行、SVG 渲染和 bzip2 压缩/解压往返烟雾验证。
- C/D 对四个允许的未签名 PE 文件执行 UPX 完整性和解壳内容段校验。原始部署输入与内嵌工具未被修改。
- 9 项发布脚本安全测试通过；无害 SFX 探针通过中文/空格路径、释放目录作为工作目录、等待退出、并发目录隔离、正常退出清理、损坏包拒绝启动。还用真实依赖/许可副本加 65 MiB 无害数据验证了完整多文件、64 MiB 字典解码（`LZMA:26`、固实单块）；所有探针均先用无害程序替换任务副本中的真实主 EXE，未混入正式包。
- 最终 EXE 在创建交付文件前再次通过 `7z t`、实际解压及逐文件 SHA-256；交付副本 SHA-256 等于候选 A。没有测试程序、日志、探针或构建产物入包。
- 按明确的本次 Release 产物、Qt 和工作树目标参数调用 `deploy.ps1`，仅更新本工作树 `OrangeToolsApp`；当前 99 个正式文件与获胜候选逐项一致，部署烟雾验证通过，已有配置/数据/未知文件保留。桌面发布目录未覆盖。

本次成功验收证据保留在 `C:\Users\Administrator\AppData\Local\Temp\orangetools-single-970ca530d87c4c449cc78f0ca7e93f58`（`result.json`、`candidates.json`、清单/签名/烟雾/回归日志及 SFX 探针结果）；短路径测试夹具在 `C:\Users\Administrator\AppData\Local\Temp\ot-tests-7547ca14`。这些是本机证据，不是运行依赖。

保留 Core/Gui/Widgets/Network/Concurrent/Svg、bzip2、三项 MinGW 运行库和 Windows/样式/网络信息/Schannel 必需插件；排除已确认可选的软件 OpenGL、D3D 编译器和未使用插件。Qt 签名和文件 hash 均匹配本次 kit，许可证随解压目录保留。

验收不连接手机，不刷写，不执行真实外网下载；回归网络测试只使用本机 loopback，工具版本/归档/镜像测试只处理无害本地夹具。最终 EXE 没有被执行，只由 7-Zip 解压做清单与 hash 比对。没有把这些检查说成真实手机联调或所有设备兼容性验证。

脚本失败时保留证据，不交付未经验证的新包；运行包更新失败时可能不完整，不继续分发。TEMP 任务目录按 `AGENTS.md` 的规则管理：全项目最多保留最近 1 个，确认排错结束且无进程占用后再清理旧目录。

### 单 EXE 的自解压图标

单 EXE 打包默认使用 `assets/sfx.ico`（来自用户提供的 `docs/assets/icon-reference.jpg`，含 16、24、32、48、64、128、256 像素的 32 位图标）。原 JPG 不作为构建输入；图标仅改变交付的自解压 EXE 外壳，不改变解压后的主程序图标或离线功能。

仍按原命令运行 `release.ps1` 即可，无需额外参数。直接使用 `package-single-exe.ps1` 时，可通过 `-IconPath 'C:\path\custom.ico'` 指定另一个 ICO。已有 EXE 不会自动修改或覆盖，重新打包时请使用新的输出文件名。

实现位于 `scripts/SfxIcon.ps1` 和 `scripts/SfxIcon.cs`：验证固定官方 SFX 模块后，仅在本次 TEMP 副本中通过 Windows 资源 API 替换图标，再拼接启动配置和 7z 数据；不修改官方原件，不对拼接后的 EXE 进行资源更新（避免丢失压缩数据）。打包时逐字节验证所有图标组及其图像资源，并继续执行压缩完整性、解压文件哈希检查。`tests/test-single-exe.ps1` 使用相同的图标副本和无害探针验证解压、等待退出、并发隔离、退出清理及损坏包拒绝启动。替换外壳图标会增加少量体积，最终大小以重新打包的结果为准。

### 运行工具目录文档精简

资源清单不再内嵌或释放 `bin/README.md`、`bin/lpmake/LICENSE-AOSP.txt`、`bin/7zip/License.txt`。源码中的原文件保留；发布入口将两份许可证复制到运行包的 `licenses/lpmake` 和 `licenses/7zip` 目录。此调整不移除工具或功能，需重新编译、打包才对新程序生效；不会直接删除现有 AppData 文件。`qiubai/bin/manifest.json` 仍记录源码工具套件的来源和原文件校验信息，不代表所有记录项都要释放到运行目录。

### 离线保护构建

使用根目录的 `build-protected-release.ps1` 构建并验证普通/保护 Release，成功后仅更新运行目录、不打包。现有 `release.ps1` 支持显式 `-ProtectedRelease`。配置、字符串清单、私有符号保存及保护边界见 `docs/protected-release.md`。所有发布实验仅放项目 `TEMP`。


### Openlist 云端下载与安装

「秋白工作室 → Openlist」（小米线刷下方）在共享工具窗口中打开对应标签，内容区域尺寸与欧加线刷一致（780 × 656），保留原有界面。软件和 Tools 分区显示文件夹，双击文件夹进入、点击返回上级；空目录显示暂无资源，搜索可递归匹配名称和相对目录，可刷新，双击单个文件直接下载并安装。安装支持 APK、Root 模块 ZIP 及 Root 执行 SH，Tools 展示全部文件类型；选中文件或文件夹可“传输到手机”，也可“传输到桌面”的 `Tools Folder`；没有登录、上传、拆分 APK 或断点续传。服务器地址固定在客户端内部，不在界面或日志中显示，并不承诺在二进制中保密。

- 单击文件或文件夹行单选；只有按住 Ctrl 点击（含复选框）才切换多选，Shift 不参与范围选择。“全选本页”用于一次性选择当前目录全部文件和文件夹。文件夹可以勾选传输，双击仍进入目录并保留进入前的选择。点击“安装选中”后，等整批下载结束，再按原勾选顺序将可用文件逐个安装到同一台已授权手机；下载失败的文件会跳过并计入失败，所选文件夹不递归安装或执行。双击文件仍执行单文件下载安装。队列运行期间禁止重复提交；每次安装重新核对原目标设备并持有设备操作锁。
- 批量安装、手机传输和桌面传输最多同时下载 8 个文件，完成一项后接着下载下一项。批量下载时每个文件使用单个连接，单文件任务仍可分段加速。取消会停止正在下载的文件，不再启动排队项或开始安装，已完成的文件保留。
- “传输到手机”和“传输到桌面”均支持文件与文件夹混选；勾选文件夹时递归传输其全部子目录、文件及空目录，保留所选文件夹本身和内部层级，例如 `Tools/子目录/a.txt` 传到 `桌面/Tools Folder/Tools/子目录/a.txt` 或手机 `/sdcard/Tools/子目录/a.txt`。单独选择的文件仍放到原目标根目录。父目录、子目录和子文件重复勾选只传输一次；多个独立所选目录同名时为后续目录添加序号，避免混在一起。目录列表尚在加载或读取不完整时禁止整目录传输，需等待完成或刷新重试；目录内存在不安全名称或仅大小写不同的冲突路径时拒绝该批次。
- 本地已有同名文件时直接复用，不再重新下载；安装或传输成功后也不删除电脑端文件，后续选择同一资源会直接使用本地副本。只有本次批量中发生同名冲突且文件分属不同云端路径时才生成序号副本。
- “传输到手机”使用下载后的原始文件名，不追加 UUID 或额外后缀；安装失败后的降级传输同样保留原名，目标端同名文件按推送覆盖。
- “传输到桌面”把选中的全部文件（不限扩展名）按勾选顺序直接下载到 `桌面/Tools Folder`，所选文件夹按内部层级保存，不需要连接手机；对应目标子目录已有同名文件时直接复用。失败或取消时已完成的文件和目录保留，未完成的本次 `.part` 清理。手机目录创建或推送失败时记录错误并继续后续条目，每项操作前核对同一台已授权设备。
- 点击主菜单“退出”时，在清理运行时资源目录后一并删除 `桌面/Tools Folder`；退出被设备操作阻止时不会删除。只删除该固定目录，不改动桌面上其他文件。
- 下载阶段取消整个批量任务，不开始手机安装；已完成下载保留，未完成的本次 `.part` 清理。单个下载或安装失败记录日志并继续其他文件，不切换目标手机；电脑端文件一律保留。安装阶段不支持强制停止，模块安装成功后仍需按需手动重启。
- 软件目录 `/APK`（只展示 APK）、Tools 沿用云端 `/模块`（不按扩展名过滤），递归分页读取。空目录显示“暂无资源”。
- 普通部署及源码运行时，安装/手机传输的下载仍保存到 `OrangeToolsApp/download/软件` 或 `OrangeToolsApp/download/模块`（“传输到桌面”除外，直接写入 `桌面/Tools Folder`）。单 EXE 自解压版（未识别到项目运行目录）使用固定的 `%LOCALAPPDATA%/QiuBai/Orange Tools/download`，不写入退出时会清理的临时解压目录。保留相对目录；已有同名文件时直接复用，不覆盖旧文件，新下载发生同名冲突时生成唯一后缀。目录不可写或含链接时直接报错，不另换保存位置。只接受 HTTPS，使用系统证书验证，不降级 HTTP。
- 下载先写独立 `.part`，核对大小；服务器提供可识别的 SHA-256 时再校验哈希。未提供发布方哈希时仅检查大小及安装包格式，不宣称已验证来源可信性。取消/下载失败仅清理本次 `.part`。
- 单设备自动绑定，多设备需选择；安装前重新确认同一台已授权手机。APK 使用 `adb install -r`，不卸载旧应用、不绕过签名检查。模块要求有效 ZIP、根目录 `module.prop` 和 Root 授权，支持 Magisk/Alpha、APatch、KernelSU；多个管理器需选择。
- **电脑端下载文件不自动删除**：安装、脚本执行或传输成功后保留并提示位置，失败、断连或结果不明时同样保留。后续选择同一资源时优先使用本地文件，不再下载。模块安装器成功不等于已生效，可能需要用户自行重启。
- 下载可取消；手机安装阶段不提供强制停止，允许关闭窗口和退出应用（不会阻止退出，也不代表安装或脚本已完成），并持有全局设备操作锁。不自动 Root、不自动重启。
- 目录读取优先显示上次成功快照：缓存位于 `QStandardPaths::CacheLocation/openlist-listing-v1.json`，只保存文件名、相对路径、大小和修改时间，不保存 URL、签名、Cookie 或凭据。主菜单启动后会在后台预加载列表；首次打开窗口直接复用加载中或刚完成的快照，最近 120 秒内完成的加载不再重复联网。有缓存时窗口先渲染缓存，再在后台刷新；网络失败时保留缓存行并提示“已显示缓存 · 更新失败”。无缓存时根目录响应一到就显示，不再等待整棵目录树。
- 后台目录请求最多 6 路并发，第一页返回后立即并行请求该目录的剩余页，仍保留深度 32、2048 次请求和 50000 条上限；任一分页失败、超限或中断都不会覆盖旧缓存。点击“刷新”会强制重新抓取并在成功后用新结果替换缓存。删除上述缓存文件可强制下一次从网络重新建立完整快照。

自动化测试位于 `tests/openlisttests.pro`，通过网络/ADB 替身验证目录并行分页、缓存与启动预加载、8 路下载及补位、校验、取消、本地文件复用、并发同名隔离、下载乱序时的安装顺序、设备与安装失败、Ctrl 多选、桌面传输、目录递归与空目录、重叠选择去重、目录创建与推送失败及界面布局，不执行真实手机安装。真实设备兼容性仍需用户明确授权后联调。

#### Tools 与 SH 脚本

右侧“模块”栏目改为 **Tools**，保留原云端 `/模块` 和本地 `download/模块` 目录，已有文件不迁移或删除。所有安全命名的文件及子目录都会展示。“安装选中”或双击按实际扩展名分流：APK 安装应用；ZIP 继续检查 `module.prop` 后安装 Root 模块；SH 上传至原目标手机的唯一路径，以已授权 Root 的 `/system/bin/sh` 执行。其他格式跳过并提示使用“传输到手机”或“传输到桌面”；选择文件夹安装只处理 APK / ZIP / SH，传输则处理全部文件。

SH 仅在 Root 检测通过后上传，执行前再次检查 UID 为 0。执行失败或结果不明不自动重试、不切换设备；执行结束（包括失败）均尝试删除本次手机临时脚本，上传失败也尝试清理不完整文件。电脑端脚本无论成功失败都保留并提示位置，供下次直接复用；清理手机临时文件失败单独提示，不改判已确认执行结果。没有 Root 则拒绝执行，不自动 Root 或重启。

**Root 脚本具有修改或破坏手机系统及数据的权限，请仅运行来源可信且已审阅的脚本。** 关闭程序可能中断手机端结果确认和清理，不等于撤销脚本已进行的操作。

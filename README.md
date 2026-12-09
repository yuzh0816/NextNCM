# NextNCM

面向网易云音乐 **3.1.23（MSIX，x64）** 的外部注入启动器、CEF 引导 DLL，以及重新构建的 NextNCM 原生 payload。当前仓库包含可审计的源码，不再把修改旧版二进制当作构建手段。

## 目录安排

默认数据目录是 **`%LOCALAPPDATA%\NextNCM`**，插件位于其中的 `plugins\` 目录。

- `NEXTNCM_PROFILE`：优先使用显式指定的 NextNCM 数据目录。
- 旧安装器留下的默认 `BETTERNCM_PROFILE=%LOCALAPPDATA%\BetterNCM`：视为旧默认路径，转到 `%LOCALAPPDATA%\NextNCM`。
- 用户自己设置的其它 `BETTERNCM_PROFILE` 路径：继续尊重，不强行搬家。
- 没有 `%LOCALAPPDATA%` 时，依次退回 `%USERPROFILE%\NextNCM`、`C:\NextNCM`。

MSIX 会自动重定向部分文件写入。因此同一逻辑目录有时也会出现在这里：

```text
%LOCALAPPDATA%\Packages\1F8B0F94.122165AE053F_j2p0p5q0044a6\LocalCache\Local\NextNCM
```

这也是检查插件时不能只看一个物理目录的原因。

## 源码与构建

`payload/` 包含 BetterNCM **1.3.4** 标签 `e89db61f1254554cf0e9dc5866bfd234c7814f15` 的源码，以及固定提交的 CEF 头文件、导入库和 JavaScript 框架。未混用 moving `v2` 分支。详见 `SOURCE_UPSTREAM.md`。

需要 Windows、Visual Studio 2022（x64 C++ 工具链及 Windows SDK）、Node.js/npm、PowerShell、curl。联网下载构建依赖时，会固定版本并核验归档；不会要求写入系统 PATH 或管理员权限。

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\build-payload.ps1
```

默认产物（Git 忽略）：

| 文件 | 用途 |
| --- | --- |
| `build\next-payload\BetterNCMII.dll` | 从本仓库源码重新编译的 x64 payload |
| `build\next-payload\BnBootstrap.dll` | 采用相同数据目录规则的 x64 CEF 引导 DLL |
| `build\next-payload\*.cmd` | 本机生成的构建/路径测试辅助脚本 |
| `build\payload-vcpkg-deps\` | 固定的原生依赖安装目录 |

重新构建已经安装过依赖的源码：

```powershell
.\tools\build-payload.ps1 -SkipDependencies
```

单独编译隔离的 bootstrap：

```powershell
.\tools\build-bootstrap.ps1 -OutputDirectory .\build\next-payload
```

路径测试编译并运行 11 个原生用例，覆盖默认路径、旧默认路径升级、大小写和尾反斜杠、自定义旧路径、`NEXTNCM_PROFILE` 优先、环境变量展开、相对旧默认路径、回退规则，以及新旧根目录的区分。PowerShell 工具使用同样的解析向量，可单独复核：

```powershell
.\tools\test-datapath.ps1
```

旧版 MSYS2 工具包已从镜像下架。构建脚本因此只更新 vcpkg 的构建工具，并把它固定到官方提交 `8f363bd…`；应用依赖仍使用原始 CI 快照 `69efe9c…` 的固定 port 配方，不升级 payload、CEF 或依赖版本。

旧配方自带的 Meson 0.62 仍 `import distutils`，而当前工具链的 Python 3.15 已移除该模块。脚本因此从同一个固定源码归档中复制当前四个 **构建辅助 port**（`vcpkg-tool-meson` 1.12.1、`vcpkg-cmake`、`vcpkg-cmake-config`、`vcpkg-cmake-get-vars`），安装时用 `--overlay-ports` 覆盖；`libiconv@1.17#1`、`fltk@1.3.8#5` 等应用依赖仍是旧注册表的精确版本。`PKG_CONFIG` 仍指定经 SHA-256 校验的原生 pkg-config 0.28，依赖构建子进程只额外保留这个变量。

## 启动和插件

```text
nextncm-launcher.exe                         # 激活 MSIX 客户端并注入浏览器进程
nextncm-launcherw.exe                        # 无控制台的窗口版
nextncm-launcher --status                    # 检查客户端进程中的 DLL
nextncm-launcher --attach                    # 对已有客户端补注入
nextncm-launcher --bootstrap <BnBootstrap路径>
nextncm-launcher --renderers                 # 注入渲染进程；需 BnCompat 保护
```

旧版普通桌面快捷方式仍用 `build\launcher-test\nextncm-launcherw.exe`，并通过 `--bootstrap` 指定 `build\test-payload\BnBootstrap.dll`。bootstrap 加载同一目录中的 `BetterNCMII.dll`。

新 DLL 应先在 `build\next-payload` 中构建、检查并单独做客户端测试。只有验证通过后才应替换当前加载目录中的对象。原始 payload 的回滚备份保留为 `build\test-payload\BetterNCMII.dll.orig`；本次替换前的一对 DLL 另外备份在 `build\rollback-active\`。

## 3.1.23 旁路验证记录

2026-12-09 在本机对候选 DLL 做了隔离启动验证：

- 浏览器进程和渲染进程均加载 `BnBootstrap.dll` 与 `BetterNCMII.dll`，没有启动崩溃；两个 stderr 捕获文件均为 0 字节。
- payload 实际使用 MSIX 重定向根目录 `...\LocalCache\Local\NextNCM`，解压出 BnCompat、PluginMarket、AMLL Lyrics、AMLL WS Connector 和 InfLink-rs，启动后没有遗留 `PLUGIN_EXTRACTING_LOCK.lock`。
- 管理器标题为 **NextNCM**，插件市场与已安装插件列表可交互；页面没有自动更新入口。兼容层报告 `autoUpdateBlocked=true`、`nativeHardened=true`。头部与欢迎页使用原创 NextNCM 标识：深色圆角底、珊瑚到紫青渐变的 N 字和右上角星芒，不再沿用网易云 / BetterNCM 的音符图形；标识作为本地 PNG 资源打进框架，不请求远程图片。标题栏 logo 左侧保留 8px 间距，与下方插件列表左缘视觉对齐，右侧工具与内容列右缘对齐。标题栏不再显示“重启并重载插件”状态点。侧栏把内置市场显示为“插件市场”，并隐藏内部兼容层 `BnCompat`，不再把 NextNCM 显示成普通插件。首次启动欢迎页使用透明底，不附加顶部导航；内容按屏幕宽度收缩并在可视区域内水平、垂直居中，窄屏自动切成单列。
- 候选哈希：`BetterNCMII.dll` `5D80C9BEFB4392D31E10C39F2C9D98A894F82A3227E89C39F5D2874B046FF209`，`BnBootstrap.dll` `29B775102F75D36D59D6B5CF9AAC17FE73FC41D51F679D3175A716B82DEC74AE`。
- 旧数据根在迁移前分别完整归档到 `build\data-backups\`；两边 BnCompat 包哈希为 `E8797E5FF50D24B87374106DA8777DFE254E1C2C501AB827750EB722C36C6E84`。

安装仓库提供的兼容插件和可选诊断插件：

```powershell
.\tools\install-plugins.ps1
.\tools\install-plugins.ps1 -Diagnostics
```

刷新桌面快捷方式：

```powershell
.\tools\install-shortcut.ps1
```

新建的快捷方式名为 `网易云音乐 (NextNCM)`；它引用当前测试好的启动器及 payload 目录，不是未经迁移就直接改指到构建输出目录。快捷方式通过系统 `wscript.exe` 运行 `build\launcher-test\NextNCM.vbs`，再由脚本用 `WshShell.Exec`（`CreateProcess`）启动窗口版启动器，因此不会因为每次重新编译、启动器哈希变化而反复触发 SmartScreen；SmartScreen 本身保持开启。快捷方式图标会复制到 `%LOCALAPPDATA%\NextNCM\nextncm.ico`，避免 Explorer 无法从受沙箱 ACL 影响的 `build` 目录读取图标而显示空白页。

## 本次源码修改涉及的行为

- 数据根目录、日志位置、管理器标题、快捷方式和错误提示改用 NextNCM 品牌。
- payload 在首次启动时会自行创建插件目录，不假定先由安装器建好目录。
- 插件解压清理使用错误码迭代，避免其它 CEF 进程删除目录时因迭代器异常调用 `std::terminate`；其余解压阶段也有异常兜底。
- 禁止旧版 `app.auto_update` 的自动下载/替换安装。显式插件安装是另外的 API。
- bootstrap、安装工具和兼容插件使用同一目录选择规则，不再硬编码 `C:\betterncm` 作为日志根目录。
- 启动器保持 AUMID 激活、CEF 导入表挂钩和禁止在 DLL 加载锁里加载 payload 的既有方案；当 Toolhelp 返回空快照时回退到 `EnumProcesses` + `QueryFullProcessImageName`，避免加固环境把已启动的客户端误判为未运行。

## 故意保留的兼容名称

以下名称是文件加载或第三方插件接口名称，**不是未改干净的界面品牌**：

- `BetterNCMII.dll` 文件名；
- `betterncm`、`betterncm_native`、`BETTERNCM_API_PATH`、`BETTERNCM_API_KEY`；
- 插件配置键及 BetterNCM 的本地 HTTP API 路由；
- 上游市场仓库地址和源代码中的历史说明。

只有 `NEXTNCM_PROFILE` 是新增的 NextNCM 专用环境变量。自定义旧目录仍保留，因此用户若确实自行指定了其它数据位置，也会继续看到那个位置，而不是被无条件改名。

## 目标客户端

| 项目 | 值 |
| --- | --- |
| 客户端版本 | `3.1.23.204814` |
| MSIX 包 | `1F8B0F94.122165AE053F_3.1.23.0_x64__j2p0p5q0044a6` |
| AUMID | `1F8B0F94.122165AE053F_j2p0p5q0044a6!CLOUDMUSIC` |
| 客户端 CEF | Chromium `91.0.4472.169` |
| 对齐的编译头文件 | CEF `91.1.23` / Chromium `91.0.4472.164` |

WindowsApps 的 MSIX 安装目录只读。启动器不往客户端目录丢 `msimg32.dll` 代理，也不修改云音乐的已安装应用文件；它通过 AUMID 激活并注入自己的 BnBootstrap，再由后者在 CEF 初始化前加载 payload。

## 许可和附加资料

仓库根目录的 `LICENSE` 与 `payload/LICENSE` 保留 GNU GPL 第 3 版原许可文本。上游原始说明见 `payload/README.upstream.md`，源码及固定提交见 `SOURCE_UPSTREAM.md`。早期二进制注入问题的详细排查保存在 `docs/legacy-injection-notes.md`，其中的旧目录不作为当前路径说明。

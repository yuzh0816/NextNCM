<div align=center>
<img src=https://github.com/user-attachments/assets/4e0d0de3-c117-44e0-aed5-f95eaac33ba7 width=200/>
<h1>chromatic</h1>
<h5>Universal modifier for Chromium/V8 | 广谱注入 Chromium/V8 的通用修改器</h5>  
</div>

> [!NOTE]
> 在找 BetterNCM ？
> 
> 由于作者迁移至 QQ 音乐，BetterNCM 疏于维护，以及其年代已久，现将相关代码整体重写并支持极多其它软件，改名为 chromatic。
>
> 点击以查看 [BetterNCM 相关代码存档](https://github.com/std-microblock/chromatic/tree/v2) 或 [最后一版 BetterNCM Release](https://github.com/std-microblock/chromatic/releases/tag/1.3.4)

> [!WARNING]
> This project is still in active development. File a bug report if you meet
> any!\
> 此项目仍在开发阶段，如果遇到问题请发送 Issue
>
> Both English and Chinese issues are accepted.
> Issue 中使用中文或英文均可

## 网易云音乐 3.x 注入适配 / NetEase Cloud Music 3.x

本仓库的 `src/launcher` 是针对**最新版网易云音乐（MSIX / Microsoft Store 版）**的注入启动器，
用于把 BetterNCM 1.3.4 的原生载荷（`BetterNCMII.dll`）送进客户端进程。

### 目标客户端

| 项目 | 值 |
| --- | --- |
| 客户端版本 | `3.1.23.204814` |
| Store 包 | `1F8B0F94.122165AE053F_3.1.23.0_x64__j2p0p5q0044a6` |
| Store bundle | `1F8B0F94.122165AE053F_2025.1208.647.0_neutral_~_j2p0p5q0044a6`（2025-12-17 更新，即当前最新稳定版） |
| AUMID | `1F8B0F94.122165AE053F_j2p0p5q0044a6!CLOUDMUSIC` |
| CEF / Chromium | `91.0.4472.169`（`libcef.dll`，155 MB） |

Store 包名是伪装的（`1F8B0F94...` 而不是 `CloudMusic`），所以 `Get-AppxPackage *NetEase*` 找不到，
启动器改为直接读注册表 `…\AppModel\Repository\Packages` 定位
`…\VFS\ProgramFilesX86\Netease\CloudMusic\cloudmusic.exe`。

### 为什么不能再用 `msimg32.dll` 代理

1.3.4 的原版安装方式是往客户端安装目录放一个 `msimg32.dll`。3.x 是 MSIX 包，
安装目录在 `WindowsApps` 下只读，且系统 DLL 搜索顺序里 `System32` 优先，
这条路径在 3.x 上不可用，因此改为 **外部启动器 + 引导 DLL** 的注入方式。

### 工作方式

```
nextncm-launcher.exe          # 激活 + 注入 + 跟踪子进程
├─ BnBootstrap.dll            # 注入到 cloudmusic.exe 的引导 DLL
└─ BetterNCMII.dll            # BetterNCM 1.3.4 原生载荷（与引导 DLL 同目录）
```

1. 启动器用 `IApplicationActivationManager` 按 AUMID 激活客户端（MSIX 的 exe 不能直接
   `CreateProcess`，会返回 `ACCESS_DENIED`）。
2. 进程出现后按命令行分类（`--type=renderer` / `gpu-process` / 无 type = 浏览器进程），
   对浏览器进程做主线程劫持注入：`SuspendThread` → `GetThreadContext` → 把 RIP 改到远程
   stub 调用 `LoadLibraryW("BnBootstrap.dll")` → 还原 CONTEXT。
3. `BnBootstrap.dll` 在 `cloudmusic.dll` 导入表里把 `cef_execute_process` 的 IAT 槽
   替换成自己的 thunk（同时用 `LoadLibraryExW` IAT hook 和 `LdrRegisterDllNotification`
   做兜底）。NCM 调 `cef_execute_process` 时 thunk 先 `LoadLibrary` 同目录的
   `BetterNCMII.dll`，再把调用转发给 `libcef.dll` 里重新解析的 `cef_execute_process`
   （此时载荷的 Detours hook 已经挂在导出函数入口上）。这个时机在 **libcef 已映射、
   CEF 尚未初始化** 之间，是载荷能正常挂钩的最早安全点。

> DllMain 里**不**加载载荷：那时 `libcef.dll` 还没映射，载荷的 CEF 挂钩会全部落空；
> 而且 DllMain 处于 loader lock 下，加载其它 DLL 有死锁风险。

### 用法

```text
nextncm-launcher                                   # 激活 + 注入浏览器进程（默认）
nextncm-launcher --status                          # 打印每个客户端进程的 bootstrap/payload 状态
nextncm-launcher --detect                          # 只打印检测到的客户端路径
nextncm-launcher --attach                          # 注入已在运行的客户端
nextncm-launcher --follow 30                       # 启动后跟踪子进程 30 秒
nextncm-launcher --bootstrap <path>                # 指定引导 DLL（载荷取同目录的 BetterNCMII.dll）
nextncm-launcher --renderers                       # 同时注入渲染进程（见下方“已知问题”）
nextncm-launcher --log <file>                      # 捕获客户端 stdout/stderr
```

`--status` 是最快的自检手段，不需要截图：

```text
[nextncm] 3 client process(es)
[nextncm] pid 39652  browser   bootstrap=yes payload=yes
[nextncm] pid 34044  gpu       bootstrap=no  payload=no
[nextncm] pid 11332  renderer  bootstrap=no  payload=no
[nextncm] 1/3 process(es) have the bootstrap loaded
```

### 桌面快捷方式

想双击就打开“已经注入好”的客户端，先构建两个产物，再执行一次：

```text
& .\tools\install-shortcut.ps1
```

它会在桌面创建 `网易云音乐 (BetterNCM).lnk`：

| 项 | 值 |
| --- | --- |
| 目标 | `build\launcher-test\nextncm-launcherw.exe`（窗口版，无控制台窗口） |
| 参数 | `--bootstrap "<仓库>\build\test-payload\BnBootstrap.dll"` |
| 图标 | `build\launcher-test\ncm.ico`（从 `cloudmusic.exe` 提取） |

行为：

- 客户端**没在跑** → 通过 AUMID 激活，并在 `cef_execute_process` 上注入（挂钩时机正确）；
- 客户端**已在跑** → 只补注入浏览器进程，然后把窗口提到前台，不会碰渲染进程；
- 窗口版没有控制台，日志写到 `%TEMP%\nextncm-launcher.log`；
- 启动或注入失败时会弹一个错误框，不会静默退出。

移动仓库或换机器后重新跑一次脚本即可（图标缺失时会自动重新提取）。

### 当前状态（实测）

- ✅ 在 `3.1.23.204814` 上可稳定激活并注入浏览器进程：载荷加载成功
  （`payload loaded at 0x…`），BetterNCM 原生侧启动，本地 HTTP API 监听
  `127.0.0.1:<port>`，客户端可正常播放、正常退出，无崩溃弹窗。
- ✅ 引导 DLL 可以在渲染进程里同样加载载荷（`payload loaded … (error=2)` 是
  `LoadLibraryW` 内部探测的残留错误码，句柄有效即成功）。
- ❌ **渲染进程里的载荷初始化会让渲染进程终止**（见下），因此 `--renderers` 是 opt-in，
  默认只注入浏览器进程。
- ⚠️ **插件 UI 仍未出现**：载荷的 CEF 挂钩确实装上了（见下一节），但页面里既没有
  BetterNCM 入口，也观察不到页面侧对本地 API 的持续请求，说明注入的框架 JS 在
  NCM 3.x 的页面上没有跑起来。

### CEF 挂钩实测（`BnBootstrap.probe`）

引导 DLL 里带一个探针：读取 `libcef.dll` 四个关键导出的入口字节，并把 `E9` 相对跳转
解出目标地址，判断目标落在载荷还是 libcef 里。实测（3.1.23，载荷加载 4 秒后）：

```text
cef_initialize                     e9 ... -> 0x7FFDE2720298   payload=0  libcef=0
cef_execute_process                e9 ... -> 0x7FFDE27202F8   payload=0  libcef=0
cef_browser_host_create_browser    41 57 41 56 41            （未挂钩）
cef_browser_host_create_browser_sync e9 ... -> 0x7FFDE27201D8 payload=0  libcef=0
cef_register_scheme_handler_factory e9 ... -> 0x7FFDE2720238  payload=0  libcef=0
```

`0x7FFDE272xxxx` 不是载荷、也不是 libcef，而是 **Detours 在 libcef 附近分配的 relay
区**：载荷（`0x7FFF0CB20000`）离 libcef（`0x7FFE226F0000`）约 3.9 GB，远超 5 字节
`jmp rel32` 的 ±2 GB 范围，Detours 遇到这种情况会自动在目标 ±2 GB 内分配 relay 存根，
由存根再跳到真正的 hook。所以「入口字节不是 payload」并不代表挂钩失败——**挂钩是成功的**，
`EasyCEFHooks::InstallHooks()` 里的 `cef_initialize` / `cef_execute_process` /
`cef_browser_host_create_browser_sync` / `cef_register_scheme_handler_factory`
四个 Detour 都生效了。

同一份探针也读 `cloudmusic.dll` 的 IAT：`cef_initialize`、`_sync`、
`cef_register_scheme_handler_factory` 的槽位仍然指向 libcef 导出地址，也就是
“导出入口 → Detours relay → 载荷 hook”这条链，属于正常形态。

结论：注入链本身是通的；没出现 UI 的原因在框架 JS 与 NCM 3.x 页面的兼容性
（载荷里的注入脚本用的是 2.x 的 DOM 约定，例如 `.g-sd`），而不是挂钩。


### 已知问题：渲染进程崩溃

带上 `--renderers` 时，约 1 秒后渲染进程被终止，客户端弹出
“云音乐进程崩溃，程序将终止运行”。用 `tools/ncm-debug.exe` 抓到的一手证据：

```text
[dbg 44296] exception 0x80000003 first=1 at BetterNCMII+0x425a3
[dbg 44296] exception 0xc0000005 first=1 at BetterNCMII+0x425a9
```

引导 DLL 的向量化异常处理器记录了 C++ 异常（`0xE06D7363`）的调用栈：

```text
VCRUNTIME140.dll+0x55a9        <- _CxxThrowException
BetterNCMII.dll+0x425a3        <- throw 点（noreturn 调用后的 int3 填充）
BetterNCMII.dll+0x3c8d7
BetterNCMII.dll+0x3b707
BetterNCMII.dll+0x535f4        <- 引用 "plugins.json" / "manifest.json" /
                                  "directory_iterator::directory_iterator"
BetterNCMII.dll+0x5ea03        <- 线程入口
ucrtbase.dll+0x2cd30
```

即载荷的 `App::Init()`（`extractPackedPlugins()` / `loadAll()`）在**每个进程**都会跑，
在渲染进程里抛出的 `std::filesystem::filesystem_error` 没有被捕获，线程直接
`std::terminate`。清空 `plugins` 目录、预建 `plugins_runtime\tmp`、延迟 2.5 s 再加载
都不能避免，说明不是插件数据或时序问题，而是载荷自身的进程角色判断缺失。

修法只有两条，都需要能重新构建载荷（本机没有 `BetterNCMII.dll` 的源码工程，
只有 `C:\betterncm\v2_*.cpp` 里的反编译参考）：

1. 在 `App::Init()` 里判断 `IsBrowserProcess()`，非浏览器进程跳过插件扫描与服务启动；
2. 或把 `extractPackedPlugins()` / `loadAll()` 整个包在 `try/catch` 里。

### 下一步（需要重建 `BetterNCMII.dll`）

按优先级，四处改动就能让 3.1.23 上真正可用（参考 `C:\betterncm\v2_*.cpp` 里的函数名）：

1. **进程角色保护**：`App::Init()` 开头判 `--type=` 命令行，非浏览器进程只装
   CEF 挂钩（`EasyCEFHooks::InstallHooks()`）后直接返回，不跑
   `extractPackedPlugins()` / `loadAll()` / `create_server()`。这一条同时修掉渲染进程崩溃。
2. **异步创建 API**：`InstallHooks()` 里补 `cef_browser_host_create_browser`（现在只
   hook 了 `_sync`），否则走异步创建的客户端拿不到 `on_load_start`。
3. **3.x DOM 适配**：`App::Init()` 里注入的 `fix_window_position.js` / `fix_nav_disappear.js`
   以及框架的挂载点用 2.x 的 `.g-sd` 约定，需要在 3.1.23 的页面上重新取选择器
   （用 `tools/ncm-debug.exe` 拿不到 DOM，可临时挂 `--remote-debugging-port` 或用一个
   `startup_script.js` 插件把 `document.querySelectorAll` 的结果回传）。
4. **异常收口**：`App::Init()`、`PluginManager::loadAll()`、`Plugin Remote Tasks`
   线程都加 `try/catch`，避免单个插件/单次网络失败把整个进程带走。

### 诊断工具

- `tools/ncm-debug.exe` —— 迷你调试器，能一次附加到所有 `cloudmusic.exe`
  （浏览器 / GPU / 渲染进程），打印 `OutputDebugString`、异常、模块+偏移和栈回溯：

  ```text
  ncm-debug.exe --all --wait 30      # 等 30 秒内的新进程并全部附加
  ncm-debug.exe <pid>                # 附加到已存在的进程
  ```

- `tools/pe-near.js` —— 打印某个 RVA 附近的 RIP 相对寻址字符串引用，用来定位
  “这个偏移引用了哪条字符串”，从而猜出崩溃点属于哪段逻辑：

  ```text
  node tools/pe-near.js build\test-payload\BetterNCMII.dll 0x535f4 900
  ```

- 引导 DLL 的标记文件（放在 `BnBootstrap.dll` 同目录，用完请删除）：

  | 标记文件 | 作用 |
  | --- | --- |
  | `BnBootstrap.capture` | 把客户端 stderr 重定向到 `%TEMP%\nextncm-stderr-<pid>.log`，并记录未处理 C++ 异常的调用栈 |
  | `BnBootstrap.probe` | 打印 `libcef.dll` 关键导出的入口字节、解析 `E9` 跳转目标，并对照 `cloudmusic.dll` 的 IAT 槽位（加载后立即 + 4 秒后各一次） |
  | `BnBootstrap.slowrenderer` | 渲染进程延迟 2.5 s 再加载载荷（排查时序用） |
  | `BnBootstrap.earlyload` | `libcef.dll` 一被映射就加载载荷（实验性） |
  | `BnBootstrap.syncshim` | 把 `cef_browser_host_create_browser`（异步）转发到已挂钩的 `_sync` 变体（实验性） |

  引导日志写在 `C:\betterncm\bootstrap.log`，失败时回落到 `%TEMP%\nextncm-bootstrap.log`。

### 构建

需要 MSVC 2022（x64 Native Tools）与 CMake；启动器是单文件 C++17，不依赖 xmake：

```text
build\launcher-test\build.bat            # -> nextncm-launcher.exe（控制台） + nextncm-launcherw.exe（窗口版，快捷方式用）
build\launcher-test\build-bootstrap.bat  # -> build\test-payload\BnBootstrap.dll
```

`BetterNCMII.dll` 不是本仓库构建产物，需要另外放到 `BnBootstrap.dll` 同目录。

### 目录结构

```text
src/launcher/launcher.cc              # 激活、注入、进程跟踪、状态查询
src/launcher/bootstrap/bn_bootstrap.cc# 引导 DLL：IAT 重定向 + 载荷加载 + 诊断
tools/ncm-debug.cc                    # 多进程调试器
tools/pe-near.js                      # PE 字符串引用分析
tools/install-shortcut.ps1            # 创建桌面快捷方式
```

## 兼容性 / Compatibility

- 已验证目标客户端：网易云音乐 3.1.23.204814（Microsoft Store / MSIX 全信任包，x64，CEF 91.0.4472.169）。
- 激活与注入：`IApplicationActivationManager` 按 AUMID 激活 → 浏览器进程主线程注入引导 DLL → 在
  `cef_execute_process` 时机加载载荷；GPU/utility 进程跳过，渲染进程默认跳过（见“已知问题”）。
- 插件运行时：载荷原生侧可加载并起本地 API，但 3.1.23 上插件 UI / `betterncm://` 注入尚未生效。

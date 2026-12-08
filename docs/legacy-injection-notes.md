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
- ✅ **BetterNCM 入口按钮出现了**，点一下打开管理面板：头部 `BetterNCM 1.3.4` 与
  「打开插件文件夹 / 打开控制台 / 重载网易云」，左侧列出已装插件，右侧渲染所选插件的
  界面；再点一下关闭。入口是细线闪电图标（与顶栏其它图标同线宽、同颜色、同尺寸），
  钉在皮肤图标与窗口按钮之间的空隙里，不推动原生布局。
- ✅ **插件市场能正常打开**：`扩展` / `主题` 分栏、搜索框、排序按钮、插件卡片列表
  都渲染出来了，**每张卡片的封面图也能加载**（83 个 `preview` 全部 200；15 个插件本身
  没有预览图）。默认源 `raw.gitcode.com` 在本机返回 `403 Forbidden`，`NextNCM` 会把
  失效镜像透明改写到 `https://ncm.enlysure.com/`（同一份 packed-plugins 仓库），并把
  卡片封面从失效域名改写到镜像。
- ✅ **AMLL 风格歌词**：装了市场里的 `RefinedNowPlayingNext`（3.x 适配、AMLL 风格的
  逐行歌词页），实测可用——歌词随封面主色着色、当前行高亮、其余行渐隐。
  真正的 AMLL Player 对接（`amll-ws-connector`）受阻，见「AMLL 歌词接入结论」。
- ✅ **渲染进程注入可用**：载荷在渲染进程里正常初始化，页面侧拿到的是**真**
  `window.betterncm_native`（`test` / `fs` / `app` / `native_plugin`），管理面板正常挂载，
  客户端不再弹「云音乐进程崩溃」。崩溃的两个成因和修法见
  「渲染进程载荷：崩溃已修复」。渲染进程注入仍是 opt-in 实验特性
  （`BnBootstrap.rendererinject` 标记文件），因为它的安全前提是 `NextNCM` 1.1.2+
  的那个防线（见下文）。

### 插件 UI 之前为什么出不来（已定位并修复）

三个独立问题叠在一起，缺任意一个面板都出不来：

1. **`disable_list.txt` 把所有插件禁了。**
   `%LOCALAPPDATA%\BetternCM\disable_list.txt` 里有一行 `PluginMarket`，载荷的
   `extractPackedPlugins()` 读到同 slug 就 `continue`，于是 `plugins_runtime` 是空的，
   框架 JS 拿到的插件表也是空的。清空这个文件即可（`tools\install-plugins.ps1` 会自动清）。
2. **渲染进程里没有原生桥，框架渲染第一步就抛异常。**
   框架的 `ya()` 先 `betterncm_native.fs.readDir("./plugins_runtime")` 扫插件，`cn()`
   再 `ReactDOM.render` 管理面板；而 `window.betterncm_native` 只由载荷的**渲染进程**
   render-process handler（`process_context()`）安装。载荷在浏览器进程里跑得再正常，
   页面上 `typeof betterncm_native === "undefined"`，`ReactDOM.render` 抛 `TypeError`，
   `.better-ncm-manager` 永远建不出来，绑在入口图标上的点击监听也一起没装——表现就是
   “按钮点了没反应”。
   修法：`plugins/bn-compat` 用同步 XHR 把 `app.version`、`fs.exists`、`fs.readDir`、
   `fs.readFileText`、`fs.getProperties`、`fs.watchDirectory`、`app.restart`、
   `app.reloadIgnoreCache` 按原生签名实现一遍（框架 + 插件市场总共只用到这几个），
   走载荷自己的 HTTP API。真桥存在时脚本直接 `return`，不覆盖原生实现。
3. **入口按钮插错了容器。**
   框架把克隆出来的图标 `appendChild` 到设置图标的父节点；3.1.23 的图标行
   （`MiniModeIconBar_`，90×20）已经被三个 20px 徽标占满，且外层 `IconBar_`
   （200×36）容不下第四个，于是图标被挤到第二行、浮在内容区上方，连带把窗口按钮
   也挤下去。`NextNCM` 在页面里常驻校正：把入口移动到 `<body>`、`position:fixed`
   到皮肤图标与窗口按钮组之间的空隙（18×18，左右间距相等），完全不参与原生布局，
   并补一个“只在框架监听缺失时才生效”的点击兜底（捕获阶段快照 + 冒泡阶段比对，
   避免和框架自己的监听互相抵消）。
   图标也不再沿用框架塞进来的 BetterNCM 密集螺旋 logo（在细线图标中间显得又重又脏），
   改成同一线宽的 24×24 细线闪电路径，`stroke="currentColor"` 直接取相邻原生图标的
   `color`，所以跟随主题；分隔线只 `visibility:hidden`（保留盒子，否则 flex 少 15px
   会把窗口按钮整体左移）。实测顶栏其它图标位置一个像素没动。
4. 另外 `NextNCM` 还接管了插件市场的镜像：`raw.gitcode.com` / `raw.githubusercontent.com` /
   `github.com/…/raw` / `bncm-plugin.microblock.cc` 这几个源在本机都不可用（403 或超时），
   脚本把 `fetch` 里指向它们的 URL 改写到 `https://ncm.enlysure.com/`，失败再退到
   `https://ghfast.top/<github raw>`。
   **封面图另走一条路**：市场用 `plugin.source + plugin.preview` 拼地址并塞进
   `background-image: url(...)`，不经过 `fetch`，所以 JSON 里的 `preview` 必须保持相对路径
   （试过改成绝对地址，页面直接拼成 `源 + https://…`，整排卡片变黑）。正确做法是在 DOM
   里改：每轮扫描 `[style*="url("]` 与 `<img src>`，把命中失效域名的 URL 换成镜像，
   实测 83 个 `preview` 返回 200，卡片封面全部显示。
5. **页面重新加载后要重新接管。** 客户端在「重载插件」/内部导航时会重建页头并重新注入
   startup 脚本，所以 `NextNCM` 写成可重复执行：原生桥只装一次（已存在就跳过），
   入口按钮则常驻每 600 ms 重新定位，并始终取最新克隆出来的那个节点（旧副本隐藏），
   同时拦下 `document.body` 还没就绪的时序问题。实测 `location.reload()` 之后脚本会再跑
   一遍（临时插件写入的计数为 `run=2`），按钮位置与点击均保持正常。

### AMLL 歌词接入结论

试了两条路，一条通、一条堵：

- ✅ **`RefinedNowPlayingNext`（AMLL 风格，3.x 适配）可用。** 装上后正在播放页变成
  逐行歌词：当前行加粗高亮、其余行渐隐，背景主色跟随封面。这是目前 3.x 上最接近
  AMLL 观感的方案，已装在本机。
- ❌ **`amll-ws-connector`（对接 AMLL Player 的 WS 服务器）仍然跑不通**，但原因查清了，
  而且不是"原生 API 没注册"：

  1. 渲染进程载荷修好之后，`native_plugin.getRegisteredAPIs()` **不是**空的——装上
     `InfLinkrs-3.4.0` 后它返回 `inflink.dispatch` / `inflink.dispatchWithArrayBuffer` /
     `inflink.initialize` / `inflink.registerEventCallback` / `inflink.registerLogger` /
     `inflink.setLogLevel` / `inflink.terminate` 七个 API，原生插件 DLL 在渲染进程里是
     真能用的。（之前记的 `[]` 只是当时没装原生插件。）
  2. 真正的堵点在**同步调用 + 后端阻塞**：载荷的 `native_plugin.call` 是
     `api->function(args)` 直接在 JS 线程上同步执行（`v2_v8NativeCalls.cpp` 的
     `native_call`），而 InfLink-rs 的 `backend.dll` 在 `initialize` 里阻塞住了——
     实测在管理面板点开 `InfLink-rs` 面板后（面板本身渲染正常，能看到 SMTC 选项），
     再调 `inflink.initialize` 就**再也不返回**：该页面的 JS 线程整个卡死，
     `11444` 端口始终没起来，`amll-ws-connector` 只能一直等。
  3. 所以这条链要通，得让载荷把原生插件调用**派发到工作线程**（并保证回调能回到 JS），
     或者让 InfLink-rs 的 `initialize` 变成非阻塞。两者都超出"改插件"的范围：
     `InfLink-rs` 的 `initialize` 是插件自己的 Rust 代码，载荷那侧则要重建 `BetterNCMII.dll`。

  **实用结论**：想要 AMLL 观感就继续用 `RefinedNowPlayingNext`；`InfLink-rs` 面板
  偶尔点开会让客户端看起来"卡死"，装它的收益不大——留着会占一个原生插件槽，
  建议卸掉（`%LOCALAPPDATA%\BetternCM\plugins\InfLinkrs-3.4.0.plugin` 与
  `amll-ws-connector-0.1.4.plugin` 一起删，重启客户端即可）。


### 插件安装

```text
& .\tools\install-plugins.ps1                 # 装 bn-compat（必需），并清空 disable_list.txt
& .\tools\install-plugins.ps1 -Diagnostics    # 同时装 bn-probe（诊断用，会写 bnprobe.txt）
```

`bn-compat` 只是适配层的补丁：等载荷能自己判断进程角色（渲染进程不跑
`App::Init()` 的插件扫描）之后，它就可以删掉，届时真桥会接管、脚本自动让位。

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

结论：注入链本身是通的；之前没出现 UI 的原因是页面侧缺 `betterncm_native`（见上一节），
不是挂钩。

### 渲染进程载荷：崩溃已修复

引导 DLL 能把**渲染进程**也注进去（`libcef.dll` 的 `CreateProcessW` 被重定向：先
`CREATE_SUSPENDED` 起子进程，注入 `BnBootstrap.dll`，再 `ResumeThread`；日志里能看到
`renderer child pid=… injected=1`）。之前载荷一进去就带走渲染进程，退出码固定是
**`0xC0000409`**（`__fastfail`，不是普通异常，所以 WER/事件日志里什么都没有）。
两个独立成因，都不是「载荷的进程角色判断缺失」这种笼统理由：

**成因 1：`App::Init()` → `PluginManager::extractPackedPlugins()` 在多进程间竞争。**

`v2_PluginManager.cpp:249` 是 `for (auto file : fs::directory_iterator(datapath + "/plugins"))`，
而 `try/catch` 只包住了**循环体**（`251` 行之后），**`operator++` 在 try 之外**（227 行的
`plugins_runtime` 清扫循环同理）。浏览器进程和刚起来的渲染进程会同时解压 / 删除
`plugins_runtime`：输的一方在自增时踩到对方刚删掉的目录项，`directory_iterator` 抛
`std::filesystem::filesystem_error`，异常逃出 `App::Init()` 的线程 → `std::terminate` →
`__fastfail`。用 `BnBootstrap.capture` 抓到的两次 `0xE06D7363` 就是它：

```text
VCRUNTIME140.dll+0x55a9   <- _CxxThrowException
BetterNCMII.dll+0x2461    <- std::filesystem::_Throw_system_error
BetterNCMII.dll+0x18685   <- 目录迭代器自增
BetterNCMII.dll+0x2bcad
BetterNCMII.dll+0x535f4   <- App::Init 的线程入口
```

清空 `plugins`、延迟 2.5 s 再加载都没用，正是因为竞争发生在 `plugins_runtime` 的清扫上，
和插件数量无关。

修法（在引导 DLL 里做，不碰载荷二进制）：**把各进程的解压串行化**。
`load_payload_serialized()` 让非浏览器进程（`--type=` 子进程）先等
`%LOCALAPPDATA%\BetternCM\PLUGIN_EXTRACTING_LOCK.lock` 消失（载荷自己在
`extractPackedPlugins()` 首尾创建/删除它），再抢 `Local\NextNCM.PluginExtractLock` 命名互斥体，
加载载荷、等自己这轮解压结束才放行下一个；浏览器进程不等待（它是第一个，等待只会拖慢
CEF 启动）。代价是每个渲染进程多花约 1.5 s 做自己的那轮解压。

**成因 2：页面调 `betterncm_native.app.auto_update` → 载荷在渲染进程里跑插件强制更新。**

载荷 `App::Init()` 的 `onLoadStart` 会给每个主页注入一段
`fetch('https://microblock.cc/bncm-config.txt') … .then(betterncm_native.app.auto_update)`。
`app.auto_update`（`v2_v8NativeCalls.cpp:485`）转调
`PluginManager::performForceInstallAndUpdateAsync()`，在**调用它的进程**里开线程下载
`plugins.json`、`fs::remove` / 覆盖 `plugins\*.plugin`——也就是浏览器进程正在读的那批文件。
真正致命的是它的错误处理：`performForceInstallAndUpdateSync` 的外层 `catch`（`456` 行）
里面又调了会抛异常的 `util::FetchWebContent`（`460` 行），异常从 catch 块里再抛出来，
没人接 → 线程 terminate → `__fastfail`。所以第一次异常（网络/文件失败被内层捕获）之后
约 1 s 必死，实测总是「渲染进程起来 2–4 s 后消失」。

修法（`NextNCM` 1.1.2+）：startup 脚本在框架的异步初始化还没回来之前，把
`betterncm_native.app.auto_update` 换成空函数（`neutralizeAutoUpdate()`，先赋值、
失败再 `Object.defineProperty`），插件维护留在浏览器侧。诊断文件
`C:\betterncm\bncompat-diag.txt` 的 `autoUpdateBlocked` 字段就是这条防线的自检，
实测为 `true`，同时 `nativeKeys` 是 `["test","fs","app","native_plugin"]`、
`managers: 1`、`buttons: 1`——真桥 + 管理面板同时成立。

**仍然存在的限制**（都要改载荷本身，本机只有 `C:\betterncm\v2_*.cpp` 反编译参考）：

1. ~~`native_plugin.getRegisteredAPIs()` 在渲染进程返回 `[]`~~：**这条结论是错的**，当时
   InfLink-rs 没装，`[]` 只说明"没有原生插件"。装上 `InfLinkrs-3.4.0` 后渲染进程实测拿到
   `inflink.dispatch` / `inflink.initialize` / `inflink.registerEventCallback` 等 7 个 API，
   也就是说渲染进程里的原生插件是能用的（`amll-ws-connector` 的数据源因此可达）。
2. `App::~App()` 会 `fs::remove_all(datapath + "/plugins_runtime")`。载荷在渲染进程退出时
   如果执行了析构，就会把**共享**的 `plugins_runtime` 清空，而 `remove_all` 撞上别的进程
   正在读的文件时会抛 `filesystem_error`——在析构函数里抛就是 `std::terminate`。
   这是目前**唯一还没排除**的闪退嫌疑（见下）。
3. 渲染进程注入仍是 opt-in：`BnBootstrap.rendererinject` 标记文件存在才开启。
   而且它**依赖 `NextNCM` 1.1.2+**（成因 2 的防线在它的 startup 脚本里），所以引导 DLL
   自己做了互锁：子进程里找不到 `%LOCALAPPDATA%\BetternCM\plugins\BnCompat.plugin` 时就
   不加载载荷，只打一行
   `BN Compat is not installed, keeping the payload out of child processes`（这行是编译进引导 DLL 的字符串，改名后没重编所以仍是旧名）。
   实测把插件目录改名后渲染进程照样活着（没有真桥、没有面板，但不会崩），改回来即恢复。

### 入口图标偶尔掉回第二行（1.2.0 修）

现象：点「重载插件」或页面重新渲染之后，闪电路由偶尔跑到顶栏第二行。

根因不是定位算法，而是**"哪个节点才是最新的"判断错了**。框架每次重渲染都会新克隆一个
`[title="BetterNCM"]` 塞进设置徽标里，而我们把上一份克隆搬到了 `<body>` 并保持显示。
按文档顺序取最后一个于是取到了 **`<body>` 里那个旧的**：新的克隆被 `display:none` 藏起来，
旧的继续被定位——两个都"在场"，看起来就像图标回到了第二行。

修法（`plugins/bn-compat/startup_script.js`）：

- 用 `data-bncompat-pinned="1"` 标记"这一份归我管"，每次优先接管**没有标记的新克隆**
  （它带框架自己的点击监听），同时把旧的托管节点隐藏并摘掉标记；
- 拆成 `adoptButton()`（纯 DOM，读不到布局，便宜）和 `positionButton()`（才读
  `getBoundingClientRect`）；
- 加 `MutationObserver({childList, subtree})` 监听，新克隆一出现就接管（40 ms 合并），
  不再等 600 ms 定时器——那段空窗正是"肉眼看到掉到第二行"的时间；
- 定时器保留作兜底，`resize` 也走同一条路径。

实测：连续 6 次 `app.reloadIgnoreCache()`（等价于点「重载插件」）之后，每次
`entryRow = [9, 1, 1]`——入口在图标条内、可见入口 1 个、总节点 1 个，没有重复也没有掉行。

### 入口放进「私信 / 设置 / 皮肤」组内（1.3.x）

要求是：闪电放在皮肤右侧，**和那三个按钮同一组、同一套间距**，而不是悬在图标条与窗口
按钮之间的空档里（早期版本用 `position: fixed` 定位，间距永远是 21 px，和组内的 35 px
对不上，视觉上就是"贴在组外面"）。

现在的做法：入口是一个自己创建的 `<span id="bn-compat-entry">`，作为
`MiniModeIconBar_*` 的**最后一个子元素**。组内是 `display:flex; gap:5px`，前两项
`margin-right:10px`、末项 0，所以"20 + 5 + 10 = 35 px"的节距对第四个按钮同样成立，
尺寸/颜色/线宽都从相邻图标读出来，不需要硬编码。

顶栏不是 flex 而是**固定 9 列 grid**（实测列宽
`28 8 258 8 36 20 327.6 20 200`），最后一列 200 px 正好按"三个图标 + 分隔线 + 四个窗口
按钮"算好的。多塞一个 20 px 图标 + 15 px 间距后内容变成 241 px，会溢出到窗口右边缘，
最小化/最大化/关闭整体右移 35 px（用户立刻能看出来）。修法是**把宽度从弹性列借过来**
（`reserveRowSpace()`）：

```
327.6px 20px 200px   ->   292.6px 20px 235px
```

用户信息列（`Bar_*`）里的内容是右对齐的、只占 199 px，让出 35 px 不影响昵称；图标条列
变宽后窗口按钮回到 `1061..1156`——和加入口之前**逐像素一致**。窗口尺寸变化时会按
`clientWidth` 重算一次，避免写死 px 之后不能自适应。

配色踩了一个坑：页面自己的样式表有 `svg { fill: currentColor }`，而闪电是**空心描边**
图形，被这条规则一填充就变成实心黑块（用户反馈"颜色有问题"）。所以入口的 `<svg>`/
`<path>` 上都写了内联 `fill:none; stroke:currentColor`，描边宽度按
`stroke-width * 24 / 实际尺寸` 换算（viewBox 24、盒子 20 px → 1.8 用户单位 = 1.5 CSS px），
颜色直接取相邻 `.cmd-icon` 的计算 `color`（实测 `rgba(40, 50, 72, 0.6)`）。

### 管理页 / 插件市场改成本体风格（1.4.x）

原来的市场页是"深色玻璃"那一套：卡片 150 px 高、文字压在封面上、hover 时信息栏从底部
滑上来、`backdrop-filter: blur(10px)`、大投影、标签页 `transform: scale(1.1)`、4 px 红条
带左右生长动画。放在网易云 3.1 里既不是同一种材质，动效也过重。

现在由 bn-compat 注入一张 `<style id="bn-compat-market-theme">`，**所有选择器都以
`.better-ncm-manager` 开头**，只覆盖外观、不碰结构（页面结构由打包的框架和
`PluginMarket.plugin` 生成，仓库里改不了，所以规则统一带 `!important`）。取的是本体的
设计值：白底、`#333` / `#666` / `#999` 三级文字、`#ec4141` 主色、8~10 px 圆角、13~14 px
正文、hover 只改背景和透明度、`transition` 统一 150 ms、`animation-duration: 0`。

卡片从"封面 + 浮在封面上的白字"改成"封面 + 封面下方的信息"，因此有两类原始样式必须清掉，
否则白色卡片上会显得发灰甚至看不见：

* `.plugin-item-meta span { color: hsla(0,0%,100%,.658) }` —— 给深色封面准备的白字，
  放到白底上就是"版本号/星标数看不见"；
* `text-shadow: 0 1px 3px rgba(0,0,0,.75)` —— 同样是为了压住封面，白底上变成一圈灰
  晕，整体观感是"糊"。

排版上描述区固定 `min-height: 36px`（两行），同一行的卡片元信息就能对齐，又不会出现
空白撑高；市场网格 `minmax(206px, 1fr)`，980 px 宽的窗口下稳定三列。

顺手记一个截图工具的坑：`PrintWindow` 必须在 **DPI-aware** 的进程里调用（
`build/launcher-test/shot_window.ps1` 里先 `SetProcessDpiAwareness(2)`）。否则
`GetWindowRect` 返回逻辑像素（125% 缩放下 1189×790），而 `PrintWindow` 输出整窗物理像素
（1486×987），位图按逻辑尺寸分配就会把右侧和底部裁掉——看起来像"布局溢出"，其实是截图
问题。

### 插件改名 NextNCM（2.0）

这个插件现在是 NextNCM 本体的一部分，名字和版本都改掉了：`manifest.json` 里
`name` = `NextNCM`、`version` = `2.0.0`，插件列表里显示的就是 `NextNCM`。

**但 `slug` 仍然必须是 `BnCompat`**，源码目录也仍然是 `plugins/bn-compat`：

* `src/launcher/bootstrap/bn_bootstrap.cc:795` 用硬编码路径
  `%LOCALAPPDATA%\BetternCM\plugins\BnCompat.plugin` 做互锁——子进程里找不到这个目录就
  不加载载荷。改 slug 等于要重编引导 DLL，否则渲染进程注入会静默失效。
* `tools/install-plugins.ps1` 按 manifest 的 `slug` 决定安装目录名，所以安装出来还是
  `BnCompat.plugin`；目录名对用户不可见，只在资源管理器里能看到。

引导 DLL 里那句日志 `BN Compat is not installed, keeping the payload out of child processes`
同理是编译进去的字符串，没重编之前仍是旧名（见上一节）。

### 插件市场细节（2.0）

上一轮把页面刷成网易云 3.1 的样子，这一轮修的是「看着不对」的地方：

* **「被 xxx 依赖」收进问号**：插件市场原本在卡片下方挂一条 `plugin-item-compatibility-info`
  横条，hover 时用 clip-path 擦出来，会盖住描述。现在横条隐藏，文本挪进标题右侧一个
  14px 的 `?` 圆点（`decorateCompatibility()` 在标题**同级**插入 `<span class="bncm-dep-badge">`，
  不碰标题的文本节点——往 React 管理的文本节点里塞元素会让市场在下次渲染时抛错并卸载整个
  管理页）。提示框是圆点的 `::after`，只有 hover 圆点才出现，`width: max-content` 保证
  一行放得下。
* **搜索框点不中**：胶囊是 32px 圆、展开 200px，但里面没有 `position: relative`，绝对定位的
  `<input>` 于是相对筛选行定位，整个盒子压在排序按钮上面——点搜索实际点到的是排序。
  现在胶囊自己做定位上下文，input 铺满胶囊、图标 `pointer-events: none`。
* **卡片按钮**：`.plugin-item` 加了 8px 内边距，动作按钮原来按 padding box 定位，正好骑在
  封面圆角上。改成 16px 内缩（离封面 6px），26px 白圆、灰色图标，hover 才变红。
* **点击发黏**：全局 `transition-duration: .15s` 会让每次样式重算都排一次过渡，侧边栏和
  筛选行因此发黏。现在全局 `transition-property: none`，只给真正要淡的元素单独开过渡。
* **封面左上角的角标**：那个插件/主题小图标和 `NEW` 标签是插件自己画的
  （`plugin-item-state-indicator-container` 里的 `plugin-item-state-indicator`，
  `new` 变体就是 NEW），直接 `display: none` 删掉。
* **卡片边界**：`.plugin-item` 白底 + 1px `#ededed` 描边 + 10px 圆角，hover 只加深描边和
  加一点阴影，不做位移。
* **头部**：五个描边胶囊按钮太抢眼，改成无边框文字按钮（hover 才出现浅灰底），
  最后一个「已是最新版本」不是操作而是状态，改成绿色圆点 + 灰字标签；头像 48px、
  标题 19px，右侧两个工具图标收成 30px 圆点。
* **筛选行**：搜索框和排序从「分段的描边方框」改成同一行的 30px 圆角按钮——搜索是
  浅灰圆、聚焦时展开成输入框，排序选中项用浅红底 + 红图标，不再用整块红底。

### 点账户名卡死（2.0 修）

症状是点右上角的账户名之后窗口不再响应。抓到的现场：

- 渲染进程稳定占满一个核（8 秒里烧掉 8.7 秒 CPU），工作集涨到约 2 GB，随后进程被回收；
  WER 里是 `RADAR_PRE_LEAK_64` + Application Error `0xc0000409`；
- 同一时刻客户端自己的 stderr 有
  `ERROR:render_process_center.cpp(150)] Can't find source function call(winhelper.onlosefocus)`，
  即它去找「窗口失焦」的原生实现没找到。

插件这一侧确实在放大这个过程，三处都改了：

* **入口守护进程对整页每个 mutation 做几何计算**。原来的 40ms 防抖只合并、不限速：文档任何
  一处变动都会跑 `adoptButton` + `positionButton` + `fixMedia`，而 `positionButton` 读布局、
  还会重写表头的 `grid-template-columns`。菜单弹出一次几百条 mutation，等于每秒二十多次强制
  同步布局。现在单次回调超过 150 条记录直接跳过，只有入口真的被重新插入时才读几何。
* **`fixMedia` 扫全站**。它只服务插件市场的封面（那个源站挂了），却在每次变动时遍历整个文档的
  `[style*="url("]` 和所有 `<img>`。现在管理页不在 DOM 里就直接返回，并且限流到 800ms 一次。
* **入口按钮会被来回抢位**。原来只要它后面多出任何节点就重新 `appendChild` 到末尾；客户端若在
  同一位置插自己的节点，两边会交换同一个槽位。现在只在入口真的丢了时才接管。

改完之后点账户名不再卡死。没归因的部分：客户端那条 `winhelper.onlosefocus` 缺失仍在日志里，
而且同一时间段里**不注入插件的裸客户端**也有自己退出的情况，所以那 100% CPU 不能全算在插件头上。

### 闪退：仍未复现，抓取方式

在装了 `InfLinkrs-3.4.0` + `amll-ws-connector-0.1.4` 的同一份配置下，连续跑 40 分钟、
中间触发 6 次重载，**没能复现**「程序将终止运行」；那段日志里唯一死掉的进程是载荷自己的
`0x80000003`（`libcef.dll+0x2a3a424`，`int3`）发生在 14:02:14，紧接着客户端重启了。

留了两件东西用来抓下一次：

- `build\test-payload\BnBootstrap.capture` 现在**是开着的**：它把客户端 stderr 重定向到
  `%TEMP%\nextncm-stderr-<pid>.log`，并记录未处理 C++ 异常的调用栈和抛出对象；
- `bn-compat` 每次页面加载都往 `C:\betterncm\bncompat-diag.txt` 写一份状态
  （`tag` / `nativeKeys` / `autoUpdateBlocked` / `entryRow` / `registeredApis` / `errors`）。

再闪退的话，把 `C:\betterncm\bootstrap.log` 的最后 100 行和
`%TEMP%\nextncm-stderr-*.log` 里对应时间的那份发出来就能定位。

### 下一步（需要重建 `BetterNCMII.dll`）

要彻底摆脱适配插件，载荷侧需要这几处改动（参考 `C:\betterncm\v2_*.cpp` 里的函数名）：

1. **进程角色保护**：`App::Init()` 开头判 `--type=` 命令行，非浏览器进程只装
   CEF 挂钩（`EasyCEFHooks::InstallHooks()`）后直接返回，不跑
   `extractPackedPlugins()` / `loadAll()` / `create_server()`。这一条同时修掉渲染进程崩溃，
   修好之后渲染进程就能自己装 `betterncm_native`，`bn-compat` 的原生桥 shim 会自动让位。
2. **异常收口**：`App::Init()`、`PluginManager::loadAll()`、`Plugin Remote Tasks`
   线程都加 `try/catch`，避免单个插件/单次网络失败把整个进程带走。
3. **3.x DOM 归位**：框架挂载入口时用设置图标的父节点做宿主，3.1.23 里那层是
   `DIV.cmd-badge`，应该改为插进顶栏图标条（`[class^="IconBar_"]`）。目前由 `bn-compat`
   在页面侧每 500 ms 纠正一次。
4. **插件源更新**：`PluginMarket` 的内置源 `raw.gitcode.com` / `raw.githubusercontent.com`
   在本机不可用，建议把默认源换成可用的镜像（当前 `bn-compat` 用 `fetch` 改写顶住）。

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
  | `BnBootstrap.capture` | 把客户端 stderr 重定向到 `%TEMP%\nextncm-stderr-<pid>.log`，并记录未处理 C++ 异常的调用栈与抛出对象 |
  | `BnBootstrap.probe` | 打印 `libcef.dll` 关键导出的入口字节、解析 `E9` 跳转目标，并对照 `cloudmusic.dll` 的 IAT 槽位（加载后立即 + 4 秒后各一次） |
  | `BnBootstrap.rendererinject` | 挂钩 `libcef.dll!CreateProcessW`，把引导 DLL 也注入到 `--type=renderer` 子进程（实验性：需要 `NextNCM` 1.1.2+ 兜住 `app.auto_update`，见「渲染进程载荷：崩溃已修复」） |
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
src/launcher/bootstrap/bn_bootstrap.cc# 引导 DLL：IAT 重定向 + 载荷加载 + 子进程注入 + 诊断
plugins/bn-compat                     # 适配插件：原生桥 shim + 入口按钮归位 + 市场镜像改写
plugins/bn-probe                      # 诊断插件：把页面 DOM 状态写进 bnprobe.txt
tools/install-plugins.ps1             # 把上面两个插件装进 %LOCALAPPDATA%\BetternCM\plugins
tools/ncm-debug.cc                    # 多进程调试器
tools/pe-near.js                      # PE 字符串引用分析
tools/install-shortcut.ps1            # 创建桌面快捷方式
```

## 兼容性 / Compatibility

- 已验证目标客户端：网易云音乐 3.1.23.204814（Microsoft Store / MSIX 全信任包，x64，CEF 91.0.4472.169）。
- 激活与注入：`IApplicationActivationManager` 按 AUMID 激活 → 浏览器进程注入引导 DLL → 在
  `cef_execute_process` 时机加载载荷；GPU/utility 进程跳过，渲染进程默认跳过（见“已知问题”）。
- 插件运行时：管理面板与插件市场在 3.1.23 上可用（依赖 `plugins/bn-compat` 补齐页面侧原生桥）；
  `betterncm://` 一类由载荷渲染进程 handler 提供的协议仍然不可用。

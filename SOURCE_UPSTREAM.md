# Payload 源码来源与许可

## 精确快照

`payload/` 中的 BetterNCM 原生 payload 来源于：

| 内容 | 固定版本 |
| --- | --- |
| 主源码 | `std-microblock/chromatic` 的 **1.3.4 标签**，commit `e89db61f1254554cf0e9dc5866bfd234c7814f15` |
| CEF 头文件和导入库 | `BetterNCM/libcef` commit `615be4a613a63225aade97ba287cb3f343bff797` |
| JavaScript 框架 | `BetterNCM/js-framework` commit `44b4df2f14c3dbc536731a9247a4fe84eb23860c` |
| vcpkg 注册表/脚本 | `microsoft/vcpkg` commit `69efe9cc2df0015f0bb2d37d55acde4a75c9a25b`，同上游 CI 固定值 |

未混用 moving `v2` 分支的后续修改。1.3.4 标签的主源码版本仍为 `1.3.4`，不是另外一个 `v2` 标签。

之所以将两个子模块内容也保存进本仓库，是为了不需要依赖空 gitlink、远程仓库当前状态或后续节点下载才能查看和构建。原上游 `.gitmodules` 不再相应适用于这些已接管的目录；来源仍保存在这里。源码下载、导入库等依赖没有从运行中的旧 DLL 反推或改写。

上游源码与发布地址：

- <https://github.com/std-microblock/chromatic/tree/1.3.4>
- <https://github.com/std-microblock/chromatic/releases/tag/1.3.4>
- <https://github.com/BetterNCM/libcef/tree/615be4a613a63225aade97ba287cb3f343bff797>
- <https://github.com/BetterNCM/js-framework/tree/44b4df2f14c3dbc536731a9247a4fe84eb23860c>

## 许可证

`payload/LICENSE` 保留上游 GNU GPL 第 3 版许可文本。`payload/README.upstream.md` 和上游源码中的版权声明保留。NextNCM 对该派生源码集成继续使用 GPL-3.0 许可。CEF 文件保留其自身 BSD 风格版权及许可声明。

## 工具版本 vs. 上游版本

上游 CI 固定的旧 `vcpkg.exe 2023-03-29` 已无法识别 MSVC 14.44，而且它引用的旧 MSYS2 工具归档已从镜像删除。`tools/build-payload.ps1` 因此只替换 **vcpkg 构建工具**：

- 原始固定注册表/port 配方：`microsoft/vcpkg` commit `69efe9cc2df0015f0bb2d37d55acde4a75c9a25b`，继续作为应用依赖来源。
- 构建工具源码：`microsoft/vcpkg` commit `8f363bdc11359ede4bc51e5eb32a2617538049c8`（其 bootstrap 工具发布标识为 `2026-10-29`）。
- 固定源码归档 SHA-512：`BE8EF2CA00BA0C7E6ADC8662781D45A105DD0045A318F631CE7BDB34659AE7D9940B1F03630D433A53630FC70C72DE83E78A490979AF298180F848593C7DB3C5`。

脚本会把旧注册表的 `ports/` 配方复制到新版构建工具的端口目录，然后运行该官方工具。因此 `libiconv` 等应用依赖仍显示原固定版本（例如 `libiconv:x64-windows@1.17#1`），不会因为工具升级而更新。新版工具自身通过官方 bootstrap 获取；脚本检查其 Authenticode 状态必须为 `Valid`，实际签名为 Microsoft Corporation。

旧版 `vcpkg-tool-meson` 0.63 携带 Meson 0.62.1，后者依赖 Python 3.15 已删除的 `distutils`，因此 `fontconfig` 会在配置阶段失败。构建脚本从同一个固定归档中提取当前构建辅助 port：`vcpkg-tool-meson@1.12.1#1`、`vcpkg-cmake@2025-08-07`、`vcpkg-cmake-config@2026-07-21`、`vcpkg-cmake-get-vars@2025-05-29`，以 `--overlay-ports` 只覆盖这些工具包。应用依赖版本、源码归档和链接 API 均未借此升级。

旧版 MSYS2 地址不再需要手工补包；官方新工具自带当前可用的 MSYS2 获取逻辑。仍需保留的是 vcpkg 支持的 `PKG_CONFIG` 覆盖：原生 pkg-config-lite 0.28 来自 SourceForge，以 SHA-256 `2038c49d23b5ca19e2218ca89f06df18fe6d870b4c6b54c0498548ef88771f6f` 校验。依赖构建子进程只额外保留这个主机侧工具路径变量，不改变成品 payload 或链接库 API。

这不要求伪造下载成果或把不可用归档改成空文件：只有完整归档且哈希匹配，才会解包、执行其工具或参与后续编译。

## 源码集成的改动

除数据目录品牌外，接入构建时还做了这些可审计的源码修正：

- 通过 `src/NextNCMConfig.h` 统一原生 payload 与 PowerShell 工具的根目录选择；没有在运行中的旧 DLL 上打补丁。
- 插件解压和运行时目录清理增加异常/错误码边界，避免 CEF 进程并发删除时触发 `std::terminate`；锁文件用非抛出方式清理。
- 禁用旧 `app.auto_update` 的自动下载与替换；插件管理器头部移除自更新、远程下载和重启任务，只保留本地插件操作。原远程 logo 改为由 esbuild 以内联 data URL 打包的本地 PNG，管理器不再依赖该图片服务器。该图来自上游发布资源 <https://ganbei-hot-update-1258625969.file.myqcloud.com/betterncm-data/bncm.png>（324×324），源文件保存在 `payload/src/js-framework/src/assets/nextncm-logo.png`。
- 插件管理器的侧栏展示层把内置 `PluginMarket` 统一显示为“插件市场”，并按 slug 过滤内部 `BnCompat` 兼容层，使它不再作为名为 NextNCM 的普通插件出现在用户列表中；插件清单本身仍保留 `PluginMarket` 名称和原有 slug，避免影响市场插件逻辑。
- 首次启动欢迎页改为透明底 onboarding：不渲染独立顶部导航，只保留主标题、两张功能卡片和收费提醒；按 `Esc` 或“开始使用”关闭。内容放在响应式居中容器中，宽屏限制最大宽度，窄屏自动改为单列。欢迎页展示期间管理器标题栏隐藏，插件内容保持挂载但不可见，关闭后直接恢复，避免重新挂载导致市场内容空白。
- 修正 MSVC 14.44 下的宽字符串初始化与含中文源文件的编码声明；移除 Debug 配置里会 `taskkill` 客户端并复制 DLL 到固定安装目录的上游 PostBuildEvent。
- 兼容插件移除了开发期临时诊断写入；运行时品牌和 `.better-ncm-manager` 样式留在源码中。

## 兼容边界

`BetterNCMII.dll`、`betterncm`、`betterncm_native` 和 `BETTERNCM_API_*` 是现有加载/插件协议名，不因改名而随意更改。NextNCM 更改的是数据目录和用户可见品牌。原始二进制备份仅用于部署前的回退实验，不作为源码构建输入。

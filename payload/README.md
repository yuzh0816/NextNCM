# NextNCM payload

这里包含 **BetterNCM 1.3.4** 的完整原生 payload 源码及固定提交的 CEF 头文件和 JavaScript 框架。来源、固定提交和许可说明见仓库根目录的 `SOURCE_UPSTREAM.md`；上游原始说明保留在 `README.upstream.md`。不是仅凭旧 DLL 反编译出来的代码。

NextNCM 的主要定制：

- 默认数据目录改为 `%LOCALAPPDATA%\NextNCM`。
- 优先支持 `NEXTNCM_PROFILE`。旧默认的 `BETTERNCM_PROFILE=%LOCALAPPDATA%\BetterNCM` 会转到新目录，自定义旧目录则仍然保留。
- 原生日志、管理器标题和首次启动提示使用 NextNCM 品牌。
- 兼容 `betterncm`/`betterncm_native`、插件 API、`BETTERNCM_API_KEY` 和插件目录格式。`BetterNCMII.dll` 文件名也保留，供现有启动器加载。

## 构建（x64，CEF 91）

需要 Windows、Visual Studio 2022（含 x64 C++ 工具链和 Windows SDK）、Node.js/npm、curl，以及 PowerShell：

```powershell
powershell -ExecutionPolicy Bypass -File tools\build-payload.ps1
```

默认输出到 `build\next-payload\BetterNCMII.dll`，不会覆盖正在使用的 DLL 或请求管理员权限。清理 `build\` 后，脚本重新下载固定的依赖。

首次构建使用上游 CI 固定的 vcpkg 注册表提交，只更新独立 `vcpkg.exe` 的 bootstrap 版本，使 MSVC 14.4 仍映射为 v143。旧 7-Zip 下载地址已经失效，脚本从 SourceForge 补入文件前检查上游清单中的 SHA-512。所有生成目录均被 Git 忽略。

重建或跳过已安装的原生库：

```powershell
tools\build-payload.ps1 -SkipDependencies
```

可用 `-OutputDirectory` 和 `-DependencyDirectory` 指定其他隔离目录；完成后显示 DLL 的 SHA-256。脚本还会生成本地框架资源、编译并运行目录选择测试。

Win32 项目保留用于上游参考，但 NextNCM 当前只验证 NCM 3.1.23 的 **x64** 加载链。

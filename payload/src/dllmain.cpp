#include "pch.h"
#include "pystring/pystring.h"
#include "EasyCEFHooks.h"
#include <Windows.h>
#include "App.h"
#include "resource.h"
#include "utils/utils.h"
#include "NextNCMConfig.h"
#include <stdlib.h>
#include <PluginManager.h>
#pragma comment(lib, "dbghelp.lib")
#pragma comment(lib, "Wininet.lib")

std::string script;

void message(const std::string& title, const std::string& text) {
	MessageBox(nullptr, util::s2ws(text).c_str(), util::s2ws(title).c_str(), 0);
}

extern BNString datapath;

NCMProcessType process_type = Undetected;
LONG WINAPI BNUnhandledExceptionFilter(EXCEPTION_POINTERS* ExceptionInfo);
extern HMODULE g_hModule;
void bncmMain() {
		SetUnhandledExceptionFilter(BNUnhandledExceptionFilter);


		try {
			if (!getenv("BETTERNCM_DISABLED_FLAG")) {
				if (util::get_command_line().includes(L"--type=renderer"))process_type = Renderer;
				else if (util::get_command_line().includes(L"--type=gpu-process"))process_type = GpuProcess;
				else if (util::get_command_line().includes(L"--type=utility"))process_type = Utility;
				else process_type = Main;
				namespace fs = std::filesystem;

				// Keep a shared data root in every NCM child process. The legacy
				// BETTERNCM_PROFILE value is still supported for custom folders.
				datapath = nextncm_config::current_data_path();

				if (process_type == Main) {
					AllocConsole();
					freopen("CONOUT$", "w", stdout);
					ShowWindow(GetConsoleWindow(), SW_HIDE);

					std::wcout << L"Data folder picked: " << datapath << "\n";

					// NextNCM does not rely on a separate installer creating its
					// per-user directory before the first native payload start.
					std::error_code create_error;
					fs::create_directories(datapath + L"/plugins", create_error);
					if (!create_error && static_cast<int>(fs::status((std::wstring)datapath).permissions()) & static_cast<int>(
						std::filesystem::perms::owner_write)) {
						
						// PluginMarket
						if (!fs::exists(datapath + L"/plugins/PluginMarket.plugin")) {
							util::extractPluginMarket();
						}

						// Inject NCM
						new App();
					}
					else {
						util::alert(L"NextNCM访问数据目录失败！可能需要以管理员身份运行或更改数据目录。\n\nNextNCM将不会运行");
					}
				}
				else if (process_type == Renderer) {
					EasyCEFHooks::InstallHooks();

					PluginManager::loadAll();
					SetUnhandledExceptionFilter(BNUnhandledExceptionFilter);
					for (auto& plugin : PluginManager::getAllPlugins()) {
						plugin->loadNativePluginDll(process_type);
					}
				}
				else {
					PluginManager::loadAll();
					SetUnhandledExceptionFilter(BNUnhandledExceptionFilter);
					for (auto& plugin : PluginManager::getAllPlugins()) {
						plugin->loadNativePluginDll(process_type);
					}
				}
			}

		}
		catch (std::exception& e) {
			std::optional<std::string> probableReason;
			const auto systemReason = std::string(e.what());

			if(systemReason.find("Unicode") != std::string::npos) {
				probableReason = "请检查 NEXTNCM_PROFILE 设置及数据目录（默认 %LOCALAPPDATA%\\NextNCM）的访问权限。\n\nPlease check NEXTNCM_PROFILE and access to your data directory (default: %LOCALAPPDATA%\\NextNCM).";
			}

			if (systemReason.find("remove_all") != std::string::npos) {
				probableReason = "这有可能是因为你运行了多个实例的网易云，请只点击一次，然后等待网易云打开。不要多次点击。\n\nThis is probably because you ran multiple instances of CloudMusic. Please only click once.";
			}

			util::alert("NextNCM 崩溃了！\n\nNextNCM 将不会运行\n网易云将有可能崩溃\n\n崩溃原因：" + systemReason + (probableReason.has_value() ? "\n\n" + probableReason.value() : ""));
		}
}

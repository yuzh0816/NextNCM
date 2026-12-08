#include <iostream>
#include <stdexcept>
#include <string>
#include "NextNCMConfig.h"

namespace {
void check(bool condition, const char* name) {
	if (!condition) throw std::runtime_error(name);
	std::cout << "PASS " << name << '\n';
}
}

int main() {
  try {
	using nextncm_config::resolve_data_path;
	const std::wstring local = L"C:\\test-user\\AppData\\Local";
	const std::wstring home = L"C:\\test-user";
	const std::wstring next = local + L"\\NextNCM";
	check(resolve_data_path(L"", L"", local, home) == next, "default uses per-user NextNCM");
	check(resolve_data_path(L"", local + L"\\BetterNCM", local, home) == next,
		"legacy default upgrade uses NextNCM");
	check(resolve_data_path(L"", local + L"\\betterncm\\", local, home) == next,
		"legacy comparison ignores case and slash");
	check(resolve_data_path(L"", L"C:\\work\\BetterNCM", local, home) == L"C:\\work\\BetterNCM",
		"custom legacy root remains supported");
	check(resolve_data_path(L"D:\\plugins-profile", local + L"\\BetterNCM", local, home) == L"D:\\plugins-profile",
		"NEXTNCM_PROFILE wins over every legacy value");
	check(resolve_data_path(L"", L"", L"", home) == home + L"\\NextNCM",
		"user profile fallback is not a drive root");
	check(nextncm_config::default_data_path(L"", L"") == L"C:\\NextNCM",
		"fully unset environment stays scoped to NextNCM");
	check(!nextncm_config::same_windows_path(local + L"\\BetterNCM", next),
		"different data roots never conflate");
	// Values are set only in this test process, not in the user's persistent
	// environment. They model the same expansion as the PowerShell installer.
	SetEnvironmentVariableW(L"NEXTNCM_TEST_ROOT", local.c_str());
	check(resolve_data_path(L"%NEXTNCM_TEST_ROOT%\\custom", L"", local, home) == local + L"\\custom",
		"expand an explicit NextNCM profile");
	check(resolve_data_path(L"", L"%NEXTNCM_TEST_ROOT%\\BetterNCM", local, home) == next,
		"expand a legacy default before choosing the root");
	check(resolve_data_path(L"", L"test-relative\\BetterNCM", L"test-relative", home) == L"test-relative\\NextNCM",
		"resolve a relative legacy default against the working directory");
	SetEnvironmentVariableW(L"NEXTNCM_TEST_ROOT", nullptr);
	std::cout << "data-root selection tests passed\n";
  } catch (const std::exception& error) {
	std::cerr << "FAIL " << error.what() << '\n';
	return 1;
  }
}

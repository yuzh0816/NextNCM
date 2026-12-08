#pragma once

#include <cstdlib>
#include <filesystem>
#include <string>
#include <windows.h>

// Keep legacy BetterNCM APIs/filenames intact; this controls only the data root.
namespace nextncm_config {
inline std::wstring environment(const wchar_t* name) {
	const auto size = GetEnvironmentVariableW(name, nullptr, 0);
	if (!size) return {};
	std::wstring value(size, L'\0');
	value.resize(GetEnvironmentVariableW(name, value.data(), size));
	return value;
}

inline std::wstring normalized_path(const std::wstring& value) {
	const auto path = std::filesystem::path(value).lexically_normal();
	auto result = path.native();
	while (result.size() > path.root_path().native().size() &&
		(result.back() == L'/' || result.back() == L'\\')) result.pop_back();
	return result;
}

inline bool same_windows_path(const std::wstring& left, const std::wstring& right) {
	// Compare the same current-directory-resolved form as Path.GetFullPath().
	// Explicit custom profiles keep their original relative-path behavior.
	const auto canonical = [](const std::wstring& value) {
		auto path = std::filesystem::absolute(value).lexically_normal();
		path.make_preferred();
		return normalized_path(path.native());
	};
	const auto a = canonical(left);
	const auto b = canonical(right);
	return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL;
}

inline std::wstring default_data_path(const std::wstring& local_app_data = environment(L"LOCALAPPDATA"),
	const std::wstring& user_profile = environment(L"USERPROFILE")) {
	const auto& parent = local_app_data.empty() ? user_profile : local_app_data;
	return (std::filesystem::path(parent.empty() ? L"C:\\" : parent) / L"NextNCM").native();
}

inline std::wstring expand_environment_value(const std::wstring& value) {
	if (value.empty() || value.find(L'%') == std::wstring::npos) return value;
	const auto needed = ExpandEnvironmentStringsW(value.c_str(), nullptr, 0);
	if (!needed) return value;
	std::wstring expanded(needed, L'\0');
	const auto actual = ExpandEnvironmentStringsW(value.c_str(), expanded.data(), needed);
	if (!actual || actual > expanded.size()) return value;
	expanded.resize(actual - 1);
	return expanded;
}

inline std::wstring resolve_data_path(const std::wstring& next_profile, const std::wstring& legacy_profile,
	const std::wstring& local_app_data, const std::wstring& user_profile) {
	// Match PowerShell's %VAR% expansion before making default/custom decisions.
	const auto next = expand_environment_value(next_profile);
	const auto legacy = expand_environment_value(legacy_profile);
	const auto local = expand_environment_value(local_app_data);
	const auto home = expand_environment_value(user_profile);
	if (!next.empty()) return normalized_path(next);
	// The old installer left BETTERNCM_PROFILE in the user environment. Do not
	// let that legacy default silently redirect a NextNCM payload anymore.
	if (!legacy.empty() && (local.empty() ||
		!same_windows_path(legacy, (std::filesystem::path(local) / L"BetterNCM").native())))
		return normalized_path(legacy);
	return default_data_path(local, home);
}

inline std::wstring current_data_path() {
	return resolve_data_path(environment(L"NEXTNCM_PROFILE"), environment(L"BETTERNCM_PROFILE"),
		environment(L"LOCALAPPDATA"), environment(L"USERPROFILE"));
}
}

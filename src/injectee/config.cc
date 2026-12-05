#include "config.h"

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fmt/core.h>
#include <lzma.h>
#include <rfl.hpp>
#include <rfl/json.hpp>
#include <stdexcept>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#ifdef _WIN32
#define EXPORT __declspec(dllexport)
#else
#define EXPORT __attribute__((visibility("default")))
#endif

namespace chromatic::injectee {

/// Exported symbol that fripack CLI patches after compilation.
extern "C" EXPORT EmbeddedConfig g_embedded_config{};

namespace {

/// Anchor used to resolve this module's own directory at runtime. Taking the
/// address of a function defined in this translation unit yields module-local
/// code, which GetModuleHandleEx maps back to our HMODULE.
void module_anchor() {}

std::string module_directory() {
#ifdef _WIN32
  HMODULE hmod = nullptr;
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                              GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          reinterpret_cast<LPCWSTR>(&module_anchor), &hmod)) {
    return {};
  }
  wchar_t buf[MAX_PATH];
  DWORD n = GetModuleFileNameW(hmod, buf, MAX_PATH);
  if (n == 0 || n >= MAX_PATH) {
    return {};
  }
  return std::filesystem::path(buf).parent_path().string();
#else
  return {};
#endif
}

bool file_exists(const std::string &path) {
  if (path.empty()) {
    return false;
  }
  std::error_code ec;
  return std::filesystem::is_regular_file(path, ec);
}

/// Launcher / sidecar mode: when the binary has not been patched by fripack,
/// load a plain JavaScript file (env CHROMATIC_JS, else `chromatic.js` placed
/// next to the injectee) and evaluate it in watch-path mode.
EmbeddedConfigData resolve_sidecar_js() {
  std::string js_path;
  if (const char *env = std::getenv("CHROMATIC_JS"); env && *env) {
    js_path = env;
  }
  if (!file_exists(js_path)) {
    const std::string dir = module_directory();
    if (!dir.empty()) {
      js_path = (std::filesystem::path(dir) / "chromatic.js").string();
    }
  }

  if (!file_exists(js_path)) {
    throw std::runtime_error(
        "No embedded config and no chromatic.js found (was the binary patched "
        "by fripack? or is chromatic.js next to the injectee?)");
  }

  fmt::print("[chromatic-injectee] No patched config; using sidecar JS: {}\n",
             js_path);

  EmbeddedConfigData data{};
  data.mode = EmbeddedConfigData::Mode::WatchPath;
  data.watch_path = js_path;
  return data;
}

} // namespace

EmbeddedConfigData parseEmbeddedConfig() {
  const bool magic_ok = g_embedded_config.magic1 == 0x0d000721 &&
                        g_embedded_config.magic2 == 0x1f8a4e2b &&
                        g_embedded_config.version == 1;
  const bool has_data =
      g_embedded_config.data_size > 0 && g_embedded_config.data_offset > 0;

  if (!magic_ok || !has_data) {
    // Not patched by fripack: fall back to a sidecar JavaScript file so the
    // library can be used by the launcher-based injector.
    return resolve_sidecar_js();
  }

  // Read raw data from the struct's offset
  char *p_data = reinterpret_cast<char *>(&g_embedded_config) +
                 g_embedded_config.data_offset;
  std::vector<char> data(g_embedded_config.data_size);
  std::memcpy(data.data(), p_data, g_embedded_config.data_size);

  // Decompress if xz-compressed
  if (g_embedded_config.data_xz) {
    lzma_stream strm = LZMA_STREAM_INIT;

    lzma_ret ret = lzma_stream_decoder(&strm, UINT64_MAX, LZMA_CONCATENATED);
    if (ret != LZMA_OK) {
      lzma_end(&strm);
      throw std::runtime_error("Failed to initialize LZMA decoder");
    }

    strm.next_in = reinterpret_cast<const uint8_t *>(data.data());
    strm.avail_in = data.size();

    std::vector<char> decompressed;
    constexpr size_t chunk_size = 64 * 1024;
    constexpr size_t max_size = 300 * 1024 * 1024; // 300MB safety limit

    while (true) {
      std::vector<char> chunk(chunk_size);
      strm.next_out = reinterpret_cast<uint8_t *>(chunk.data());
      strm.avail_out = chunk.size();

      ret = lzma_code(&strm, LZMA_FINISH);

      size_t decoded = chunk.size() - strm.avail_out;
      if (decompressed.size() + decoded > max_size) {
        lzma_end(&strm);
        throw std::runtime_error("Decompressed data too large (> 300MB)");
      }

      decompressed.insert(decompressed.end(), chunk.begin(),
                          chunk.begin() + decoded);

      if (ret == LZMA_STREAM_END || strm.avail_in == 0) {
        break;
      } else if (ret != LZMA_OK) {
        lzma_end(&strm);
        throw std::runtime_error("LZMA decompression failed");
      }
    }

    lzma_end(&strm);
    data = std::move(decompressed);
  }

  // Parse JSON
  auto json_str = std::string(data.data(), data.size());

  auto result = rfl::json::read<EmbeddedConfigData>(json_str);
  if (!result) {
    throw std::runtime_error(fmt::format(
        "Failed to parse embedded config JSON: {}", result.error().what()));
  }

  return std::move(result.value());
}

} // namespace chromatic::injectee

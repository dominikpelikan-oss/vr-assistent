#include "win/common.h"

#include <d3dcompiler.h>
#include <shlobj.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <sstream>

namespace vra {
namespace {

std::mutex g_logMutex;
FILE* g_log = nullptr;
const wchar_t* g_folderName = L"VR-Assistent";

std::filesystem::path configPath() { return dataFolder() / L"config.ini"; }

}  // namespace

void nameDataFolder(const wchar_t* name) { g_folderName = name; }

std::filesystem::path dataFolder() {
    static const std::filesystem::path folder = [] {
        PWSTR raw = nullptr;
        std::filesystem::path p;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &raw))) p = raw;
        CoTaskMemFree(raw);
        p /= g_folderName;
        std::error_code ec;
        std::filesystem::create_directories(p, ec);
        return p;
    }();
    return folder;
}

double clockSeconds() {
    LARGE_INTEGER t, f;
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&f);
    return static_cast<double>(t.QuadPart) / static_cast<double>(f.QuadPart);
}

void openLog(const wchar_t* name) {
    const std::lock_guard lock(g_logMutex);
    if (g_log) return;
    const auto path = dataFolder() / name;
    std::error_code ec;
    const bool tooBig = std::filesystem::file_size(path, ec) > 512 * 1024 && !ec;
    g_log = _wfsopen(path.c_str(), tooBig ? L"w" : L"a", _SH_DENYNO);
}

void logLine(const char* format, ...) {
    const std::lock_guard lock(g_logMutex);
    if (!g_log) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    std::fprintf(g_log, "%04d-%02d-%02d %02d:%02d:%02d.%03d  ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute,
                 t.wSecond, t.wMilliseconds);
    va_list args;
    va_start(args, format);
    std::vfprintf(g_log, format, args);
    va_end(args);
    std::fputc('\n', g_log);
    std::fflush(g_log);
}

Config loadConfig() {
    std::ifstream in(configPath(), std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return Config::parse(text.str());
}

bool saveConfig(const Config& config) {
    // Erst vollständig daneben schreiben, dann ersetzen: Die Layer liest nie eine halbe Datei.
    const auto path = configPath();
    auto temp = path;
    temp += L".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        out << config.serialize();
        if (!out.flush()) return false;
    }
    return MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}

uint64_t configTimestamp() {
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (!GetFileAttributesExW(configPath().c_str(), GetFileExInfoStandard, &data)) return 0;
    return (static_cast<uint64_t>(data.ftLastWriteTime.dwHighDateTime) << 32) | data.ftLastWriteTime.dwLowDateTime;
}

ComPtr<ID3DBlob> compileShader(const char* source, const char* entry, const char* target) {
    static const auto compile = [] {
        const HMODULE dll = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        return dll ? reinterpret_cast<pD3DCompile>(GetProcAddress(dll, "D3DCompile")) : nullptr;
    }();
    ComPtr<ID3DBlob> code, errors;
    if (!compile) {
        logLine("d3dcompiler_47.dll fehlt");
        return nullptr;
    }
    const HRESULT hr = compile(source, std::strlen(source), nullptr, nullptr, nullptr, entry, target,
                               D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
    if (FAILED(hr)) {
        logLine("Shader %s: 0x%08lX %s", entry, hr,
                errors ? static_cast<const char*>(errors->GetBufferPointer()) : "");
        return nullptr;
    }
    return code;
}

bool upload(ID3D11DeviceContext* context, ID3D11Buffer* buffer, const void* data, size_t bytes) {
    D3D11_MAPPED_SUBRESOURCE mapped;
    if (FAILED(context->Map(buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
    std::memcpy(mapped.pData, data, bytes);
    context->Unmap(buffer, 0);
    return true;
}

}  // namespace vra

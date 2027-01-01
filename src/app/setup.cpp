#include "app/setup.h"

#include <shlobj.h>
#include <winsvc.h>

#include <algorithm>
#include <cwctype>
#include <fstream>
#include <iterator>
#include <sstream>
#include <vector>

#include "core/ini.h"

namespace vra {
namespace {

namespace fs = std::filesystem;

constexpr wchar_t kOpenXrKey[] = L"SOFTWARE\\Khronos\\OpenXR\\1";
constexpr wchar_t kLayersKey[] = L"SOFTWARE\\Khronos\\OpenXR\\1\\ApiLayers\\Implicit";
constexpr wchar_t kRuntimesKey[] = L"SOFTWARE\\Khronos\\OpenXR\\1\\AvailableRuntimes";
constexpr wchar_t kActive[] = L"ActiveRuntime";
constexpr char kDepthSection[] = "OpenXR", kDepthKey[] = "DepthLayerExtensionEnabled";

std::string utf8(const std::wstring& s) {
    std::string out(static_cast<size_t>(WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr)), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), static_cast<int>(out.size()), nullptr, nullptr);
    return out;
}

fs::path knownFolder(REFKNOWNFOLDERID id) {
    PWSTR raw = nullptr;
    fs::path folder;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &raw))) folder = raw;
    CoTaskMemFree(raw);
    return folder;
}

std::wstring environment(const wchar_t* name) {
    wchar_t text[1024] = {};
    GetEnvironmentVariableW(name, text, ARRAYSIZE(text));
    return text;
}

bool isPimax(const fs::path& json) {
    std::wstring name = json.wstring();
    std::transform(name.begin(), name.end(), name.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return name.find(L"pimax") != std::wstring::npos || name.find(L"piopenxr") != std::wstring::npos;
}

fs::path activeRuntime() {
    wchar_t path[1024] = {};
    DWORD size = sizeof(path);
    RegGetValueW(HKEY_LOCAL_MACHINE, kOpenXrKey, kActive, RRF_RT_REG_SZ, nullptr, path, &size);
    return path;
}

// Installierte Pimax-Laufzeit: erst die eingetragenen, dann der übliche Ort.
fs::path pimaxRuntime() {
    std::vector<fs::path> candidates;
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, kRuntimesKey, 0, KEY_READ, &key) == ERROR_SUCCESS) {
        for (DWORD i = 0;; ++i) {
            wchar_t name[1024] = {};
            DWORD length = ARRAYSIZE(name);
            if (RegEnumValueW(key, i, name, &length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
            if (isPimax(name)) candidates.emplace_back(name);
        }
        RegCloseKey(key);
    }
    candidates.push_back(knownFolder(FOLDERID_ProgramFiles) / L"Pimax" / L"Runtime" / L"PiOpenXR_64.json");
    for (const fs::path& path : candidates) {
        std::error_code ec;
        if (fs::is_regular_file(path, ec)) return path;
    }
    return {};
}

// Alle Layer, die OpenXR-Programme ungefragt laden, in der Reihenfolge der Registry.
std::string installedLayers() {
    std::string out;
    for (const HKEY root : {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER}) {
        HKEY key = nullptr;
        if (RegOpenKeyExW(root, kLayersKey, 0, KEY_READ, &key) != ERROR_SUCCESS) continue;
        for (DWORD i = 0;; ++i) {
            wchar_t name[1024] = {};
            DWORD length = ARRAYSIZE(name), type = 0, disabled = 0, size = sizeof(disabled);
            if (RegEnumValueW(key, i, name, &length, nullptr, &type, reinterpret_cast<BYTE*>(&disabled), &size) != ERROR_SUCCESS) break;
            out += (type == REG_DWORD && !disabled ? "an   " : "aus  ") + utf8(name) + "\n";
        }
        RegCloseKey(key);
    }
    return out.empty() ? "(keine)\n" : out;
}

fs::path iracingSettings() { return knownFolder(FOLDERID_Documents) / L"iRacing" / L"rendererDX11OpenXR.ini"; }

std::string readText(const fs::path& path, size_t last = std::string::npos) {
    std::ifstream file(path, std::ios::binary);
    std::string text{std::istreambuf_iterator<char>(file), {}};
    return text.size() > last ? text.substr(text.size() - last) : text;
}

void replaceAll(std::string& text, const std::string& what, const char* with) {
    if (what.size() < 3) return;
    for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + std::strlen(with))) text.replace(at, what.size(), with);
}

bool elevated(HANDLE process, bool& known) {
    HANDLE token = nullptr;
    TOKEN_ELEVATION elevation{};
    DWORD size = sizeof(elevation);
    known = OpenProcessToken(process, TOKEN_QUERY, &token) && GetTokenInformation(token, TokenElevation, &elevation, size, &size);
    if (token) CloseHandle(token);
    return elevation.TokenIsElevated != 0;
}

}  // namespace

SetupFacts readSetup() {
    SetupFacts facts;
    const std::wstring override = environment(L"XR_RUNTIME_JSON");
    facts.runtimeOverridden = !override.empty();
    const fs::path runtime = override.empty() ? activeRuntime() : fs::path(override);
    facts.runtime = utf8(runtime.filename().wstring());
    facts.runtimePimax = isPimax(runtime);
    facts.pimaxFound = !pimaxRuntime().empty();
    std::error_code ec;
    if (fs::is_regular_file(iracingSettings(), ec)) {
        facts.iracingOpenXr = true;
        facts.iracingDepth = iniNumber(readText(iracingSettings()), kDepthSection, kDepthKey);
    }
    facts.numLock = GetKeyState(VK_NUMLOCK) & 1;
    std::istringstream layers(installedLayers());
    for (std::string line; std::getline(layers, line);) {
        std::transform(line.begin(), line.end(), line.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        facts.ultraleapLayer |= line.starts_with("an ") && line.find("ultraleap") != std::string::npos;
    }
    return facts;
}

bool usePimaxRuntime() {
    const fs::path path = pimaxRuntime();
    if (path.empty()) return false;
    logLine("OpenXR-Laufzeit: %s -> %s", utf8(activeRuntime().wstring()).c_str(), utf8(path.wstring()).c_str());
    const std::wstring text = path.wstring();
    return RegSetKeyValueW(HKEY_LOCAL_MACHINE, kOpenXrKey, kActive, REG_SZ, text.c_str(), static_cast<DWORD>((text.size() + 1) * sizeof(wchar_t))) ==
           ERROR_SUCCESS;
}

bool startLeapService() {
    const SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!manager) return false;
    bool running = false;
    for (const wchar_t* name : {L"UltraleapTracking", L"LeapService"}) {
        const SC_HANDLE service = running ? nullptr : OpenServiceW(manager, name, SERVICE_START | SERVICE_QUERY_STATUS);
        if (!service) continue;
        running = StartServiceW(service, 0, nullptr) || GetLastError() == ERROR_SERVICE_ALREADY_RUNNING;
        if (!running) logLine("Dienst %ls starten: Fehler %lu", name, GetLastError());
        CloseServiceHandle(service);
    }
    CloseServiceHandle(manager);
    return running;
}

bool setIRacingDepth(bool on) {
    const fs::path path = iracingSettings();
    std::string text = readText(path);
    if (!setIniNumber(text, kDepthSection, kDepthKey, on)) return false;
    std::error_code ec;
    fs::path backup = path, fresh = path;
    backup += L".vr-assistent-sicherung";
    fresh += L".neu";
    fs::copy_file(path, backup, fs::copy_options::overwrite_existing, ec);
    if (ec) return false;
    {
        std::ofstream file(fresh, std::ios::binary);
        file.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!file.flush()) return false;
    }
    fs::rename(fresh, path, ec);
    logLine("iRacing: %s=%d%s", kDepthKey, on, ec ? " fehlgeschlagen" : "");
    return !ec;
}

void switchNumLock() {
    const BYTE scan = static_cast<BYTE>(MapVirtualKeyW(VK_NUMLOCK, MAPVK_VK_TO_VSC));
    keybd_event(VK_NUMLOCK, scan, KEYEVENTF_EXTENDEDKEY, 0);
    keybd_event(VK_NUMLOCK, scan, KEYEVENTF_EXTENDEDKEY | KEYEVENTF_KEYUP, 0);
}

bool runsElevated(DWORD processId) {
    bool known = false;
    if (elevated(GetCurrentProcess(), known) || !known) return false;
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
    if (!process) return false;
    const bool result = elevated(process, known);
    const bool denied = !known && GetLastError() == ERROR_ACCESS_DENIED;
    CloseHandle(process);
    return known ? result : denied;
}

fs::path saveReport(const std::string& status) {
    std::string out = "VR-Assistent " VRA_VERSION ", Bericht\n\n" + status + "\n";
    out += "\n===== OpenXR-Layer =====\n" + installedLayers();
    constexpr size_t kLast = 256 * 1024;
    for (const wchar_t* name : {L"config.ini", L"app.log", L"layer.log", L"kalibrierung.txt", L"testfahrt.txt", L"testfahrt-vorher.txt"}) {
        const std::string text = readText(dataFolder() / name, std::wstring_view(name).starts_with(L"testfahrt.") ? 4u << 20 : kLast);
        out += "\n===== " + utf8(name) + " =====\n" + (text.empty() ? "(leer)\n" : text);
    }
    const std::string renderer = readText(iracingSettings());
    out += "\n===== iRacing: rendererDX11OpenXR.ini =====\n" + (renderer.empty() ? std::string("(nicht vorhanden)\n") : renderer);
    replaceAll(out, utf8(environment(L"USERPROFILE")), "<Benutzerordner>");
    replaceAll(out, utf8(environment(L"USERNAME")), "<Benutzer>");
    replaceAll(out, utf8(environment(L"COMPUTERNAME")), "<Rechner>");
    const fs::path path = dataFolder() / L"Bericht.txt";
    std::ofstream file(path, std::ios::binary);
    file.write(out.data(), static_cast<std::streamsize>(out.size()));
    return file.flush() ? path : fs::path{};
}

}  // namespace vra

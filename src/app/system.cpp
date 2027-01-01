#include "app/system.h"

#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <vector>

namespace vra {
namespace {

namespace fs = std::filesystem;

constexpr wchar_t kLayerKey[] = L"SOFTWARE\\Khronos\\OpenXR\\1\\ApiLayers\\Implicit";
constexpr wchar_t kRunKey[] = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunName[] = L"VR-Assistent";

fs::path executablePath() {
    wchar_t path[MAX_PATH * 4] = {};
    GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
    return path;
}

// Der Ordner ist nur mit Adminrechten beschreibbar. Das ist wichtig, weil die DLL
// systemweit in OpenXR-Programme geladen wird.
fs::path installFolder() {
    PWSTR raw = nullptr;
    fs::path folder;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramFiles, 0, nullptr, &raw))) folder = raw;
    CoTaskMemFree(raw);
    return folder / L"VR-Assistent";
}

bool sameContent(const fs::path& a, const fs::path& b) {
    std::ifstream fa(a, std::ios::binary), fb(b, std::ios::binary);
    if (!fa || !fb) return false;
    return std::equal(std::istreambuf_iterator<char>(fa), {}, std::istreambuf_iterator<char>(fb), {});
}

struct WindowSearch {
    const std::vector<DWORD>& processes;
    HWND best = nullptr;
    LONG bestArea = 0;
};

BOOL CALLBACK considerWindow(HWND window, LPARAM param) {
    auto& search = *reinterpret_cast<WindowSearch*>(param);
    DWORD process = 0;
    GetWindowThreadProcessId(window, &process);
    if (std::find(search.processes.begin(), search.processes.end(), process) == search.processes.end()) return TRUE;
    if (!IsWindowVisible(window) || GetWindow(window, GW_OWNER) ||
        (GetWindowLongW(window, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)) {
        return TRUE;
    }
    WINDOWPLACEMENT placement{sizeof(placement)};  // liefert auch bei minimierten Fenstern die echte Größe
    if (!GetWindowPlacement(window, &placement)) return TRUE;
    const RECT& r = placement.rcNormalPosition;
    const LONG width = r.right - r.left, height = r.bottom - r.top;
    if (width >= 300 && height >= 200 && width * height > search.bestArea) {
        search.best = window;
        search.bestArea = width * height;
    }
    return TRUE;
}

}  // namespace

IRacingProcesses findIRacing() {
    IRacingProcesses result;
    std::vector<DWORD> uiProcesses;
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return result;
    PROCESSENTRY32W entry{sizeof(entry)};
    for (BOOL ok = Process32FirstW(snapshot, &entry); ok; ok = Process32NextW(snapshot, &entry)) {
        if (_wcsnicmp(entry.szExeFile, kSimPrefix, wcslen(kSimPrefix)) == 0) result.simulation = entry.th32ProcessID;
        if (_wcsicmp(entry.szExeFile, kUiProcess) == 0) uiProcesses.push_back(entry.th32ProcessID);
    }
    CloseHandle(snapshot);
    result.ui = !uiProcesses.empty();
    if (result.ui) {
        WindowSearch search{uiProcesses};
        EnumWindows(considerWindow, reinterpret_cast<LPARAM>(&search));
        result.uiWindow = search.best;
    }
    return result;
}

LayerInstall layerInstallState() {
    const fs::path json = installFolder() / kLayerJson;
    DWORD disabled = 1, size = sizeof(disabled);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, kLayerKey, json.c_str(), RRF_RT_REG_DWORD, nullptr, &disabled, &size) !=
            ERROR_SUCCESS || disabled != 0) {
        return LayerInstall::Missing;
    }
    const fs::path source = executablePath().parent_path();
    for (const wchar_t* name : {kLayerDll, kLayerJson}) {
        if (!sameContent(source / name, installFolder() / name)) return LayerInstall::Outdated;
    }
    return LayerInstall::Installed;
}

bool installLayer() {
    const fs::path source = executablePath().parent_path(), target = installFolder();
    std::error_code ec;
    fs::create_directories(target, ec);
    for (const wchar_t* name : {kLayerDll, kLayerJson}) {
        fs::copy_file(source / name, target / name, fs::copy_options::overwrite_existing, ec);
        if (ec) {
            logLine("Layer installieren: %ls: %s", name, ec.message().c_str());
            return false;
        }
    }
    const DWORD enabled = 0;  // OpenXR: 0 = aktiv
    const LSTATUS status = RegSetKeyValueW(HKEY_LOCAL_MACHINE, kLayerKey, (target / kLayerJson).c_str(), REG_DWORD,
                                           &enabled, sizeof(enabled));
    if (status != ERROR_SUCCESS) logLine("Layer eintragen: Fehler %ld", status);
    return status == ERROR_SUCCESS;
}

bool uninstallLayer() {
    const fs::path target = installFolder();
    // Zuerst austragen: Ab dann lädt sie kein Programm mehr, auch wenn die DLL noch gesperrt ist.
    const LSTATUS status = RegDeleteKeyValueW(HKEY_LOCAL_MACHINE, kLayerKey, (target / kLayerJson).c_str());
    if (status != ERROR_SUCCESS && status != ERROR_FILE_NOT_FOUND) {
        logLine("Layer austragen: Fehler %ld", status);
        return false;
    }
    std::error_code ec;
    for (const wchar_t* name : {kLayerDll, kLayerJson}) fs::remove(target / name, ec);
    fs::remove(target, ec);
    return true;
}

bool runElevated(HWND owner, const wchar_t* argument) {
    const std::wstring exe = executablePath().wstring();
    SHELLEXECUTEINFOW info{sizeof(info)};
    info.fMask = SEE_MASK_NOCLOSEPROCESS;
    info.hwnd = owner;
    info.lpVerb = L"runas";
    info.lpFile = exe.c_str();
    info.lpParameters = argument;
    if (!ShellExecuteExW(&info) || !info.hProcess) return false;
    WaitForSingleObject(info.hProcess, 30'000);
    DWORD code = 1;
    GetExitCodeProcess(info.hProcess, &code);
    CloseHandle(info.hProcess);
    return code == 0;
}

std::optional<LayerStatus> readLayerStatus(DWORD processId) {
    const HANDLE mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, kLayerStatusMapping);
    if (!mapping) return std::nullopt;
    std::optional<LayerStatus> result;
    if (const void* view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, sizeof(LayerStatus))) {
        const auto& status = *static_cast<const LayerStatus*>(view);
        if (status.version == kLayerStatusVersion && status.processId == processId) {
            result.emplace();
            result->version = status.version;
            result->processId = status.processId;
            result->state = status.state;
            result->leapState = status.leapState;
            result->visibleHands = status.visibleHands;
            result->tapCount = status.tapCount;
            std::memcpy(result->taps, status.taps, sizeof(status.taps));
            result->driving = status.driving;
            result->speed = status.speed;
            result->sampleCount = status.sampleCount;
            std::memcpy(result->samples, status.samples, sizeof(status.samples));
            result->depth = status.depth;
            std::memcpy(result->car, status.car, sizeof(status.car));
            result->car[sizeof(result->car) - 1] = 0;
        }
        UnmapViewOfFile(view);
    }
    CloseHandle(mapping);
    return result;
}

namespace {

// Schreibt in den Teil der Statusmeldung, der dem Programm gehört.
template <class Fn>
void tellLayer(DWORD processId, Fn&& fn) {
    const HANDLE mapping = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, kLayerStatusMapping);
    if (!mapping) return;
    if (void* view = MapViewOfFile(mapping, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(LayerStatus))) {
        auto& status = *static_cast<LayerStatus*>(view);
        if (status.version == kLayerStatusVersion && status.processId == processId) fn(status);
        UnmapViewOfFile(view);
    }
    CloseHandle(mapping);
}

}  // namespace

void sendHint(DWORD processId, int hint, int progress) {
    tellLayer(processId, [&](LayerStatus& status) {
        status.hintProgress = progress;
        status.hintTick = GetTickCount();
        status.hint = hint;
    });
}

std::vector<DepthImage> fetchDepth(DWORD processId, uint32_t& seen) {
    std::vector<DepthImage> out;
    tellLayer(processId, [](LayerStatus& status) { status.depthTick = GetTickCount(); });
    const HANDLE mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, kLayerDepthMapping);
    if (!mapping) return out;
    if (const void* view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, sizeof(LayerDepth))) {
        const auto& depth = *static_cast<const LayerDepth*>(view);
        const uint32_t count = depth.count;
        if (count < seen) seen = 0;  // iRacing wurde neu gestartet
        for (uint32_t n = std::max(seen, count > kLayerDepthImages ? count - kLayerDepthImages : 0); depth.version == kLayerStatusVersion && n < count; ++n) {
            const LayerDepth::Image& in = depth.images[n % kLayerDepthImages];
            DepthImage image;
            image.size = kLayerDepthSize;
            image.eye = {{in.eye[0], in.eye[1], in.eye[2], in.eye[3]}, {in.eye[4], in.eye[5], in.eye[6]}};
            image.left = in.edges[0], image.right = in.edges[1], image.up = in.edges[2], image.down = in.edges[3];
            image.steering = in.steering;
            image.steeringSpeed = in.steeringSpeed;
            image.z.resize(std::size(in.z));
            for (size_t i = 0; i < image.z.size(); ++i) image.z[i] = static_cast<float>(in.z[i]) * 1e-4f;
            MemoryBarrier();
            if (depth.count - n < kLayerDepthImages) out.push_back(std::move(image));  // sonst inzwischen überschrieben
        }
        seen = count;
        UnmapViewOfFile(view);
    }
    CloseHandle(mapping);
    return out;
}

bool autostartEnabled() {
    return RegGetValueW(HKEY_CURRENT_USER, kRunKey, kRunName, RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
}

void setAutostart(bool enabled) {
    if (enabled) {
        const std::wstring command = L"\"" + executablePath().wstring() + L"\" --tray";
        RegSetKeyValueW(HKEY_CURRENT_USER, kRunKey, kRunName, REG_SZ, command.c_str(),
                        static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, kRunName);
    }
}

}  // namespace vra

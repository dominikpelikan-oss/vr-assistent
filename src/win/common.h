#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <d3d11_1.h>
#include <wrl/client.h>

#include <filesystem>
#include <string>

#include "core/config.h"

namespace vra {

template <class T>
using ComPtr = Microsoft::WRL::ComPtr<T>;

// %LOCALAPPDATA%\VR-Assistent (wird bei Bedarf angelegt)
std::filesystem::path dataFolder();
// Anderer Name statt VR-Assistent, für eigenständige Programme. Vor dem ersten dataFolder() aufrufen.
void nameDataFolder(const wchar_t* name);

// Öffnet <dataFolder>\<name>; vorher sind logLine-Aufrufe wirkungslos.
void openLog(const wchar_t* name);
void logLine(const char* format, ...);

double clockSeconds();  // QueryPerformanceCounter, in allen Prozessen dieselbe Uhr

Config loadConfig();
bool saveConfig(const Config& config);
// Ändert sich bei jedem Schreiben der Datei; 0, wenn es noch keine gibt.
uint64_t configTimestamp();

// Füllt einen Puffer, der mit D3D11_USAGE_DYNAMIC angelegt wurde.
bool upload(ID3D11DeviceContext* context, ID3D11Buffer* buffer, const void* data, size_t bytes);
// Kompiliert HLSL mit dem d3dcompiler_47.dll aus System32.
ComPtr<ID3DBlob> compileShader(const char* source, const char* entry, const char* target);

}  // namespace vra

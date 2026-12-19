// SPDX-FileCopyrightText:  2026-2026 The DOSBox Staging Team
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef DOSBOX_SHADER_COMPILER_DXC_H
#define DOSBOX_SHADER_COMPILER_DXC_H

// Windows only: DXC, the DirectX Shader Compiler, ships as a DLL for Windows.

#include <cstdint>
#include <memory>
#include <string>
#include <variant>
#include <vector>

// clang-format off
// 'windows.h' must come before the DXC header
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <wrl/client.h>
#include <directx-dxc/dxcapi.h>
// clang-format on

#include "shader_compiler.h"

// Compiles HLSL into DXIL, the binary shader format Direct3D 12 runs.
//
// DXC is Microsoft's HLSL compiler. We don't link against it: we load
// `dxcompiler.dll` from the folder of the running program when the first
// DXIL shader is compiled, so building and running everything else doesn't
// need it.
//
// Since version 1.8.2505, DXC signs the DXIL it produces. Direct3D 12 only
// runs signed DXIL; older versions needed a second DLL, `dxil.dll`, for that.
class DxcLibrary {
public:
	// Loads `dxcompiler.dll` and creates a compiler. Returns the library,
	// or the error text.
	static std::variant<std::unique_ptr<DxcLibrary>, std::string> Load();

	DxcLibrary() = default;
	~DxcLibrary();

	DxcLibrary(const DxcLibrary&)            = delete;
	DxcLibrary& operator=(const DxcLibrary&) = delete;

	// Compiles the HLSL `source` of one stage, which SPIRV-Cross produced
	// with `main` as its entry function. Returns the DXIL, or the error
	// text from DXC.
	std::variant<std::vector<uint8_t>, std::string> CompileToDxil(
	        const std::string& source, ShaderStage stage) const;

private:
	HMODULE module = nullptr;

	// DXC's compiler object. DXC uses COM, Windows' component model:
	// objects are reference counted, and `ComPtr` releases ours when it
	// goes away.
	Microsoft::WRL::ComPtr<IDxcCompiler3> compiler = {};
};

#endif // DOSBOX_SHADER_COMPILER_DXC_H

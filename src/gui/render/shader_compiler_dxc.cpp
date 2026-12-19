// SPDX-FileCopyrightText:  2026-2026 The DOSBox Staging Team
// SPDX-License-Identifier: GPL-2.0-or-later

#include "private/shader_compiler_dxc.h"

#include "utils/checks.h"

CHECK_NARROWING();

using Microsoft::WRL::ComPtr;

std::variant<std::unique_ptr<DxcLibrary>, std::string> DxcLibrary::Load()
{
	// The DLL is next to the program, so look only in the program's folder
	auto dxc    = std::make_unique<DxcLibrary>();
	dxc->module = LoadLibraryExW(L"dxcompiler.dll",
	                             nullptr,
	                             LOAD_LIBRARY_SEARCH_APPLICATION_DIR);
	if (!dxc->module) {
		return "Cannot load 'dxcompiler.dll'";
	}

	// DXC objects are created through the DLL's `DxcCreateInstance`
	// function. Looking it up by name gives a generic function pointer,
	// which has to be cast to its real type.
	const auto create_instance = reinterpret_cast<DxcCreateInstanceProc>(
	        reinterpret_cast<void*>(
	                GetProcAddress(dxc->module, "DxcCreateInstance")));

	if (!create_instance ||
	    FAILED(create_instance(CLSID_DxcCompiler, IID_PPV_ARGS(&dxc->compiler)))) {
		return "Cannot create the DXC compiler";
	}
	return dxc;
}

DxcLibrary::~DxcLibrary()
{
	// The compiler object's code is in the DLL, so release it before
	// unloading the DLL
	compiler.Reset();
	if (module) {
		FreeLibrary(module);
	}
}

std::variant<std::vector<uint8_t>, std::string> DxcLibrary::CompileToDxil(
        const std::string& source, const ShaderStage stage) const
{
	const DxcBuffer buffer = {source.data(), source.size(), DXC_CP_UTF8};

	// A profile names the stage and the shader model, the feature level of
	// the HLSL. DXC produces DXIL for shader model 6.0 and newer only, so
	// we use 6.0, the oldest; SPIRV-Cross generated the HLSL for it.
	const auto profile = (stage == ShaderStage::Vertex) ? L"vs_6_0" : L"ps_6_0";

	// The same arguments as on the command line: `-E` names the entry
	// function, `-T` the profile
	std::vector<LPCWSTR> args = {L"-E", L"main", L"-T", profile};

	ComPtr<IDxcResult> result = {};
	if (FAILED(compiler->Compile(&buffer,
	                             args.data(),
	                             static_cast<UINT32>(args.size()),
	                             nullptr,
	                             IID_PPV_ARGS(&result)))) {
		return "DXC failed to run";
	}

	// `Compile()` succeeding only means DXC ran; whether the HLSL compiled
	// is in the result's status
	HRESULT status = E_FAIL;
	result->GetStatus(&status);

	if (FAILED(status)) {
		ComPtr<IDxcBlobUtf8> errors = {};
		result->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(&errors), nullptr);

		return errors ? std::string(errors->GetStringPointer())
		              : std::string("DXC failed");
	}

	// The compiled DXIL is the result's "object" output
	ComPtr<IDxcBlob> object = {};
	result->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(&object), nullptr);
	if (!object) {
		return "DXC returned no DXIL";
	}

	const auto data = static_cast<const uint8_t*>(object->GetBufferPointer());
	return std::vector<uint8_t>(data, data + object->GetBufferSize());
}

// HLSL -> DXIL with dxcompiler.dll only (no dxil.dll), then a D3D12 pipeline
// with SDL GPU's register spaces on every adapter, WARP included.

#include "native.h"

#include "compiler.h"

#include <cstdint>
#include <string>
#include <vector>

#include <windows.h>
#include <wrl/client.h>

#include <d3d12.h>
#include <directx-dxc/dxcapi.h>
#include <dxgi1_6.h>

using Microsoft::WRL::ComPtr;

namespace {

using Blob = std::vector<uint8_t>;

ComPtr<IDxcCompiler3> compiler = {};
Blob last_vs                   = {};
Blob last_fs                   = {};

std::string hex(const HRESULT hr)
{
	char buf[16] = {};
	snprintf(buf, sizeof(buf), "0x%08lx", static_cast<unsigned long>(hr));
	return buf;
}

std::string hash_of(const Blob& blob)
{
	std::string s = {};
	char buf[4]   = {};
	for (int i = 4; i < 20 && i < static_cast<int>(blob.size()); ++i) {
		snprintf(buf, sizeof(buf), "%02x", blob[i]);
		s += buf;
	}
	return s;
}

bool hash_is_zero(const Blob& blob)
{
	for (int i = 4; i < 20 && i < static_cast<int>(blob.size()); ++i) {
		if (blob[i] != 0) {
			return false;
		}
	}
	return true;
}

std::string exe_dir()
{
	char path[MAX_PATH] = {};
	GetModuleFileNameA(nullptr, path, MAX_PATH);
	std::string s = path;
	return s.substr(0, s.find_last_of("\\/"));
}

bool load_dxc(std::string& report)
{
	const auto dll = exe_dir() + "\\dxcompiler.dll";
	const auto module = LoadLibraryA(dll.c_str());
	if (!module) {
		report += "  cannot load " + dll + "\n";
		return false;
	}
	const auto create = reinterpret_cast<DxcCreateInstanceProc>(
	        GetProcAddress(module, "DxcCreateInstance"));
	if (!create || FAILED(create(CLSID_DxcCompiler, IID_PPV_ARGS(&compiler)))) {
		report += "  DxcCreateInstance failed\n";
		return false;
	}
	ComPtr<IDxcVersionInfo> version = {};
	if (SUCCEEDED(compiler.As(&version))) {
		UINT32 major = 0;
		UINT32 minor = 0;
		version->GetVersion(&major, &minor);
		report += "  dxcompiler " + std::to_string(major) + "." +
		          std::to_string(minor) + "\n";
	}
	return true;
}

Blob compile(const std::string& source, const wchar_t* target,
             std::string& report, const char* what)
{
	const DxcBuffer buffer = {source.data(), source.size(), DXC_CP_UTF8};
	std::vector<LPCWSTR> args = {L"-E", L"main", L"-T", target};

	ComPtr<IDxcResult> result = {};
	compiler->Compile(&buffer,
	                  args.data(),
	                  static_cast<UINT32>(args.size()),
	                  nullptr,
	                  IID_PPV_ARGS(&result));

	ComPtr<IDxcBlobUtf8> errors = {};
	result->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(&errors), nullptr);
	if (errors && errors->GetStringLength() > 0) {
		report += std::string("  ") + what +
		          " messages: " + errors->GetStringPointer() + "\n";
	}

	HRESULT status = E_FAIL;
	result->GetStatus(&status);
	if (FAILED(status)) {
		return {};
	}
	ComPtr<IDxcBlob> object = {};
	result->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(&object), nullptr);
	const auto data = static_cast<const uint8_t*>(object->GetBufferPointer());
	return {data, data + object->GetBufferSize()};
}

HRESULT make_pipeline(ID3D12Device* device, std::string& error)
{
	// SDL GPU layout: fragment sampler t0/s0 in space2, fragment uniforms
	// b0 in space3, vertex uniforms b0 in space1
	D3D12_DESCRIPTOR_RANGE srv_range = {};
	srv_range.RangeType          = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
	srv_range.NumDescriptors     = 1;
	srv_range.BaseShaderRegister = 0;
	srv_range.RegisterSpace      = 2;

	D3D12_DESCRIPTOR_RANGE sampler_range = srv_range;
	sampler_range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;

	D3D12_ROOT_PARAMETER params[4] = {};
	params[0].ParameterType        = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
	params[0].DescriptorTable      = {1, &srv_range};
	params[0].ShaderVisibility     = D3D12_SHADER_VISIBILITY_PIXEL;
	params[1].ParameterType        = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
	params[1].DescriptorTable      = {1, &sampler_range};
	params[1].ShaderVisibility     = D3D12_SHADER_VISIBILITY_PIXEL;
	params[2].ParameterType        = D3D12_ROOT_PARAMETER_TYPE_CBV;
	params[2].Descriptor           = {0, 3};
	params[2].ShaderVisibility     = D3D12_SHADER_VISIBILITY_PIXEL;
	params[3].ParameterType        = D3D12_ROOT_PARAMETER_TYPE_CBV;
	params[3].Descriptor           = {0, 1};
	params[3].ShaderVisibility     = D3D12_SHADER_VISIBILITY_VERTEX;

	D3D12_ROOT_SIGNATURE_DESC desc = {};
	desc.NumParameters             = 4;
	desc.pParameters               = params;
	desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

	ComPtr<ID3DBlob> serialised = {};
	ComPtr<ID3DBlob> errors     = {};
	auto hr = D3D12SerializeRootSignature(&desc,
	                                      D3D_ROOT_SIGNATURE_VERSION_1,
	                                      &serialised,
	                                      &errors);
	if (FAILED(hr)) {
		error = "root signature serialisation";
		return hr;
	}
	ComPtr<ID3D12RootSignature> root = {};
	hr = device->CreateRootSignature(0,
	                                 serialised->GetBufferPointer(),
	                                 serialised->GetBufferSize(),
	                                 IID_PPV_ARGS(&root));
	if (FAILED(hr)) {
		error = "CreateRootSignature";
		return hr;
	}

	const D3D12_INPUT_ELEMENT_DESC input = {
	        "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0,
	        D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0};

	D3D12_GRAPHICS_PIPELINE_STATE_DESC pso = {};
	pso.pRootSignature                     = root.Get();
	pso.VS = {last_vs.data(), last_vs.size()};
	pso.PS = {last_fs.data(), last_fs.size()};
	pso.InputLayout = {&input, 1};
	pso.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
	pso.SampleMask               = UINT_MAX;
	pso.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
	pso.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
	pso.PrimitiveTopologyType    = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
	pso.NumRenderTargets         = 1;
	pso.RTVFormats[0]            = DXGI_FORMAT_R8G8B8A8_UNORM;
	pso.SampleDesc.Count         = 1;

	ComPtr<ID3D12PipelineState> state = {};
	hr = device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&state));
	if (FAILED(hr)) {
		error = "CreateGraphicsPipelineState";
	}
	return hr;
}

} // namespace

const char* NativeCompilerName()
{
	return "DXC";
}

NativeTimes NativeCompile(const std::string& vs_source,
                          const std::string& fs_source, std::string& report)
{
	NativeTimes times = {};

	if (!compiler) {
		const auto t0 = NowMs();
		if (!load_dxc(report)) {
			return times;
		}
		times.load_ms = NowMs() - t0;
	}

	auto t0       = NowMs();
	last_vs       = compile(vs_source, L"vs_6_0", report, "vs");
	times.vs_ms   = NowMs() - t0;
	t0            = NowMs();
	last_fs       = compile(fs_source, L"ps_6_0", report, "ps");
	times.fs_ms   = NowMs() - t0;
	times.ok      = !last_vs.empty() && !last_fs.empty();
	return times;
}

void NativePipelineCheck(std::string& report)
{
	if (last_vs.empty() || last_fs.empty()) {
		report += "  no DXIL to check\n";
		return;
	}
	report += "  DXIL sizes: vs " + std::to_string(last_vs.size()) +
	          " bytes, ps " + std::to_string(last_fs.size()) + " bytes\n";
	report += "  container hash: vs " + hash_of(last_vs) +
	          (hash_is_zero(last_vs) ? " (ZERO = unsigned)" : " (filled)") +
	          ", ps " + hash_of(last_fs) +
	          (hash_is_zero(last_fs) ? " (ZERO = unsigned)" : " (filled)") + "\n";
	report += std::string("  dxil.dll loaded in process: ") +
	          (GetModuleHandleA("dxil.dll") ? "YES" : "no") + "\n";

	ComPtr<IDXGIFactory4> factory = {};
	CreateDXGIFactory1(IID_PPV_ARGS(&factory));

	struct Adapter {
		std::string name           = {};
		ComPtr<IDXGIAdapter1> item = {};
	};
	std::vector<Adapter> adapters = {};

	ComPtr<IDXGIAdapter1> adapter = {};
	for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
		DXGI_ADAPTER_DESC1 desc = {};
		adapter->GetDesc1(&desc);
		if (!(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
			char name[128] = {};
			WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name,
			                    sizeof(name), nullptr, nullptr);
			adapters.push_back({name, adapter});
		}
	}
	ComPtr<IDXGIAdapter1> warp = {};
	factory->EnumWarpAdapter(IID_PPV_ARGS(&warp));
	adapters.push_back({"WARP", warp});

	for (const auto& a : adapters) {
		ComPtr<ID3D12Device> device = {};
		const auto hr = D3D12CreateDevice(a.item.Get(),
		                                  D3D_FEATURE_LEVEL_11_0,
		                                  IID_PPV_ARGS(&device));
		if (FAILED(hr)) {
			report += "  " + a.name + ": no D3D12 device (" + hex(hr) + ")\n";
			continue;
		}
		D3D12_FEATURE_DATA_SHADER_MODEL model = {D3D_SHADER_MODEL_6_0};
		device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL,
		                            &model,
		                            sizeof(model));
		std::string error = {};
		const auto pso_hr = make_pipeline(device.Get(), error);
		report += "  " + a.name + " (highest SM " + hex(model.HighestShaderModel) +
		          "): pipeline " +
		          (SUCCEEDED(pso_hr) ? std::string("OK")
		                             : "FAILED in " + error + " " + hex(pso_hr)) +
		          "\n";
	}
}

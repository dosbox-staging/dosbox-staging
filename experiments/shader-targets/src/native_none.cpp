// Linux: SDL GPU's Vulkan backend consumes the SPIR-V directly.

#include "native.h"

const char* NativeCompilerName()
{
	return "none (Vulkan takes SPIR-V)";
}

NativeTimes NativeCompile(const std::string&, const std::string&, std::string&)
{
	return {};
}

void NativePipelineCheck(std::string& report)
{
	report += "  no native compiler step on Linux\n";
}

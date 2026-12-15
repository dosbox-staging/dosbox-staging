// Native shader compiler checks: DXC on Windows, Metal on macOS.

#ifndef SHADER_TARGETS_NATIVE_H
#define SHADER_TARGETS_NATIVE_H

#include <string>

struct NativeTimes {
	double load_ms = 0.0;
	double vs_ms   = 0.0;
	double fs_ms   = 0.0;
	bool ok        = false;
};

const char* NativeCompilerName();

// Compiles both stages once; the first call in a process is the cold one
NativeTimes NativeCompile(const std::string& vs_source,
                          const std::string& fs_source, std::string& report);

// Builds a pipeline from the last compiled stages, on every device found
void NativePipelineCheck(std::string& report);

#endif

// MSL -> Metal library via newLibraryWithSource, then a render pipeline with
// SDL GPU's vertex buffer slot (buffer 14).

#include "native.h"

#include "compiler.h"

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

namespace {

id<MTLDevice> device         = nil;
id<MTLLibrary> last_vs       = nil;
id<MTLLibrary> last_fs       = nil;

id<MTLLibrary> compile(const std::string& source, std::string& report,
                       const char* what)
{
	MTLCompileOptions* options = [MTLCompileOptions new];
	options.languageVersion    = MTLLanguageVersion2_4;

	NSError* error = nil;
	NSString* text = [NSString stringWithUTF8String:source.c_str()];
	id<MTLLibrary> library = [device newLibraryWithSource:text
	                                              options:options
	                                                error:&error];
	if (error) {
		report += std::string("  ") + what + " messages: " +
		          error.localizedDescription.UTF8String + "\n";
	}
	return library;
}

} // namespace

const char* NativeCompilerName()
{
	return "Metal";
}

NativeTimes NativeCompile(const std::string& vs_source,
                          const std::string& fs_source, std::string& report)
{
	NativeTimes times = {};
	@autoreleasepool {
		if (!device) {
			const auto t0 = NowMs();
			device        = MTLCreateSystemDefaultDevice();
			times.load_ms = NowMs() - t0;
			if (!device) {
				report += "  MTLCreateSystemDefaultDevice returned nil: no "
				          "Metal device\n";
				return times;
			}
			report += std::string("  Metal device: ") +
			          device.name.UTF8String + "\n";
		}
		auto t0     = NowMs();
		last_vs     = compile(vs_source, report, "vs");
		times.vs_ms = NowMs() - t0;
		t0          = NowMs();
		last_fs     = compile(fs_source, report, "fs");
		times.fs_ms = NowMs() - t0;
		times.ok    = last_vs && last_fs;
	}
	return times;
}

void NativePipelineCheck(std::string& report)
{
	@autoreleasepool {
		if (!last_vs || !last_fs) {
			report += "  no Metal libraries to check\n";
			return;
		}
		id<MTLFunction> vs = [last_vs newFunctionWithName:@"main0"];
		id<MTLFunction> fs = [last_fs newFunctionWithName:@"main0"];
		if (!vs || !fs) {
			report += "  entry point main0 not found\n";
			return;
		}

		MTLVertexDescriptor* vertex = [MTLVertexDescriptor vertexDescriptor];
		vertex.attributes[0].format      = MTLVertexFormatFloat2;
		vertex.attributes[0].offset      = 0;
		vertex.attributes[0].bufferIndex = 14;
		vertex.layouts[14].stride        = 8;

		MTLRenderPipelineDescriptor* desc = [MTLRenderPipelineDescriptor new];
		desc.vertexFunction   = vs;
		desc.fragmentFunction = fs;
		desc.vertexDescriptor = vertex;
		desc.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA8Unorm;

		NSError* error = nil;
		id<MTLRenderPipelineState> state =
		        [device newRenderPipelineStateWithDescriptor:desc error:&error];
		report += std::string("  render pipeline: ") +
		          (state ? "OK"
		                 : std::string("FAILED: ") +
		                           error.localizedDescription.UTF8String) +
		          "\n";
	}
}

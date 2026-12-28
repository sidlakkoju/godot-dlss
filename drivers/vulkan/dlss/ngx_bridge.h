/**************************************************************************/
/*  ngx_bridge.h                                                          */
/**************************************************************************/
/*                         This file is part of:                          */
/*                              godot-dlss                                */
/*              https://github.com/sidlakkoju/godot-dlss                  */
/*        A community fork of Godot Engine: https://godotengine.org       */
/**************************************************************************/
/* Copyright (c) 2026-present godot-dlss contributors.                    */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#pragma once

#include <volk.h>

struct NVSDK_NGX_Handle;
struct NVSDK_NGX_Parameter;
struct NVSDK_NGX_Resource_VK;

// One temporal history for the main upscaled viewport.
class NgxBridge {
public:
	struct Image {
		VkImage image;
		VkImageView view;
		VkFormat format;
		uint32_t width, height;
	};

	NgxBridge() = default;
	NgxBridge(const NgxBridge &) = delete;
	NgxBridge &operator=(const NgxBridge &) = delete;

	static NVSDK_NGX_Resource_VK resource(const Image &image, bool writable = false);
	static bool requested();
	static void disable();
#ifdef DLSS_FRAME_GENERATION_ENABLED
	static bool generate();
	static void disable_generation();
	NVSDK_NGX_Parameter *capabilities() const { return caps; }
#endif
	// Query before instance creation with two null handles, then again before
	// device creation with both handles. Copy the SDK-owned names immediately.
	static bool extensions(VkInstance instance, VkPhysicalDevice physical_device,
			uint32_t &count, const VkExtensionProperties *&properties, bool generation = false);
	// Whether this GPU, driver and OS can run Super Resolution. Quick, and compiles nothing.
	static bool supported(VkInstance instance, VkPhysicalDevice physical_device);
	// NVIDIA's driver compiles the DLSS kernels in init() and in the first creation, which takes seconds until
	// its disk cache has them. Both can run on another thread as long as nothing else uses the bridge meanwhile.
	bool init(VkInstance instance, VkPhysicalDevice physical_device, VkDevice device);
	// Creates the feature. Its commands run with the first evaluate().
	bool prepare(uint32_t queue_family, VkExtent2D input, VkExtent2D output);
	// Makes init() and prepare() fail soon if they are running on another thread.
	static void cancel();

	// Render thread only, outside a render pass. Inputs are SHADER_READ_ONLY_OPTIMAL
	// and output is GENERAL. Caller waits on the graphics queue before resize.
	bool evaluate(VkCommandBuffer cmd, const Image &color, const Image &depth, const Image &motion,
			const Image &output, float jitter_x, float jitter_y, float seconds, bool reset);
	// After GPU idle, before destroying the Vulkan device.
	void shutdown();

private:
	VkDevice device = VK_NULL_HANDLE;
	NVSDK_NGX_Parameter *caps = nullptr;
	NVSDK_NGX_Parameter *params = nullptr;
	NVSDK_NGX_Handle *feature = nullptr;
	NVSDK_NGX_Handle *unused_feature = nullptr; // Prepared for a size that changed before its first use.
	VkCommandPool creation_pool = VK_NULL_HANDLE;
	VkCommandBuffer creation = VK_NULL_HANDLE; // Recorded by prepare(), until it runs.
	VkExtent2D input_size{}, output_size{};

	bool create(VkCommandBuffer cmd, const Image &color, const Image &output);
};

/**************************************************************************/
/*  dlss.cpp                                                              */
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

#include "dlss.h"

#include "ngx_bridge.h"
#ifdef DLSS_FRAME_GENERATION_ENABLED
#include "fg_present.h"
#include "frame_generation.h"
#endif

#include "core/os/thread.h"
#include "drivers/vulkan/rendering_device_driver_vulkan.h"

#include <atomic>

namespace {
struct Dispatch {
	NgxBridge::Image color, depth, motion, output;
	Vector2 jitter;
	float seconds;
	bool reset;
};

// One render-thread history. A second viewport in the same frame uses stock FSR2.
// Driver callbacks are encoded as the RD graph is finalized, before the next frame.
NgxBridge bridge;
bool initialized = false;

// The bridge belongs to this thread in the STARTING and PREPARING stages, and to the render thread otherwise.
// FSR 2 draws until READY.
enum Stage { STAGE_STARTING,
	STAGE_WAITING_FOR_SIZE,
	STAGE_PREPARING,
	STAGE_READY,
	STAGE_FAILED };
std::atomic_int stage{ STAGE_READY };
Thread thread;
struct Preparation {
	VkInstance instance;
	VkPhysicalDevice physical_device;
	VkDevice device;
	uint32_t queue_family;
	VkExtent2D size, target;
} preparation;
constexpr int SR = DLSS::SUPER_RESOLUTION;
#ifdef DLSS_FRAME_GENERATION_ENABLED
constexpr int FG = DLSS::FRAME_GENERATION;
#endif
// Only the script-facing counters and masks cross threads. Take one snapshot at
// frame start so a menu change cannot split motion, resolve and presentation.
std::atomic_int supported{ 0 }, wanted{ 0 }, active{ 0 };
std::atomic_uint64_t presents{ 0 }, midpoints{ 0 };
bool resolved = false;
int mode = 0, last_mode = 0;
Size2i last_size, last_target;
RID last_output;
uint64_t last_frame = 0;
Dispatch dispatch;

void fail(const char *reason) {
	supported = 0;
	stage = STAGE_FAILED;
	WARN_PRINT(vformat("%s Using stock rendering.", reason));
}

void run(Thread::Callback p_task) {
#ifdef THREADS_ENABLED
	thread.start(p_task, nullptr);
#else
	p_task(nullptr);
#endif
}

void start_task(void *) {
	if (bridge.init(preparation.instance, preparation.physical_device, preparation.device)) {
		stage = STAGE_WAITING_FOR_SIZE;
	} else {
		fail("DLSS initialization failed.");
	}
}

void prepare_task(void *) {
	if (bridge.prepare(preparation.queue_family, preparation.size, preparation.target)) {
		stage = STAGE_READY;
	} else {
		// Frame Generation can still work.
		supported &= ~SR;
		stage = STAGE_READY;
		WARN_PRINT("DLSS creation failed. Using FSR 2.");
	}
}

NgxBridge::Image image(RD *rd, RID rid, Size2i size) {
	return {
		reinterpret_cast<VkImage>(rd->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE, rid)),
		reinterpret_cast<VkImageView>(rd->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE_VIEW, rid)),
		static_cast<VkFormat>(rd->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE_DATA_FORMAT, rid)),
		uint32_t(size.x), uint32_t(size.y)
	};
}

void evaluate(RDD *, RDD::CommandBufferID id, void *) {
	const VkCommandBuffer cmd = RenderingDeviceDriverVulkan::get_vk_command_buffer(id);
	const auto &f = dispatch;
	if (!bridge.evaluate(cmd, f.color, f.depth, f.motion, f.output, f.jitter.x, f.jitter.y, f.seconds, f.reset)) {
		supported &= ~SR;
		WARN_PRINT("DLSS evaluation failed. Returning to FSR 2.");
	} else {
		resolved = true;
	}
}

int available() {
#ifdef DLSS_FRAME_GENERATION_ENABLED
	if (!NgxBridge::generate()) {
		return supported.load() & SR;
	}
#endif
	return supported.load();
}
} // namespace

Dictionary DLSS::get_status() {
	Dictionary result;
	result["available"] = available();
	result["requested"] = wanted.load();
	result["active"] = active.load();
	result["presented_frames"] = presents.load(std::memory_order_relaxed);
	result["generated_frames"] = midpoints.load(std::memory_order_relaxed);
	return result;
}

void DLSS::set_mode(int p_mask) {
	wanted = p_mask & available();
}

bool DLSS::initialize() {
	RD *rd = RD::get_singleton();
	// Other Forward+ drivers expose different native handles. Never pass
	// those pointers to Vulkan, even when an NVIDIA adapter is selected.
	if (!rd || !rd->get_device_driver() || rd->get_device_api_name() != "Vulkan" ||
			rd->get_device_vendor_name() != "NVIDIA" || !NgxBridge::requested()) {
		return false;
	}
	if (initialized) {
		return true;
	}
	preparation.instance = reinterpret_cast<VkInstance>(rd->get_driver_resource(RD::DRIVER_RESOURCE_TOPMOST_OBJECT));
	preparation.physical_device = reinterpret_cast<VkPhysicalDevice>(rd->get_driver_resource(RD::DRIVER_RESOURCE_PHYSICAL_DEVICE));
	preparation.device = reinterpret_cast<VkDevice>(rd->get_driver_resource(RD::DRIVER_RESOURCE_LOGICAL_DEVICE));
	preparation.queue_family = uint32_t(rd->get_driver_resource(RD::DRIVER_RESOURCE_QUEUE_FAMILY));
	supported = SR;
#ifdef DLSS_FRAME_GENERATION_ENABLED
	// Only on request. It adds latency and is experimental.
	supported |= FG;
#endif
	if (NgxBridge::supported(preparation.instance, preparation.physical_device)) {
		initialized = true;
		stage = STAGE_STARTING;
		run(start_task);
	} else {
		// The answer decides which anti-aliasing the project starts with, so wait for it.
		initialized = bridge.init(preparation.instance, preparation.physical_device, preparation.device);
		if (!initialized) {
			fail("DLSS initialization failed.");
			return false;
		}
		stage = STAGE_WAITING_FOR_SIZE;
	}
	set_mode(SR);
	return true;
}

void DLSS::begin_frame() {
	const int current = stage;
	const int allowed = wanted.load() & available();
	// Frame Generation alone needs no preparation. It mustn't overlap with one either.
	mode = current == STAGE_READY || (current == STAGE_WAITING_FOR_SIZE && !(allowed & SR)) ? allowed : 0;
	resolved = false;
#ifdef DLSS_FRAME_GENERATION_ENABLED
	// A dropped present or a switch to native TAA must never reuse a mid-frame.
	FgPresent::ready(VK_NULL_HANDLE, {});
#endif
}

void DLSS::presented(bool p_real, bool p_generated) {
	// Count successful WSI submissions, including real-only frames on
	// camera cuts and resizes. This cannot measure physical scanout.
	presents.fetch_add(int(p_real) + int(p_generated), std::memory_order_relaxed);
	int effects = p_real && resolved ? SR : 0;
#ifdef DLSS_FRAME_GENERATION_ENABLED
	if (p_generated) {
		midpoints.fetch_add(1, std::memory_order_relaxed);
		effects |= FG;
	}
#endif
	active = effects;
}

bool DLSS::is_requested() {
	return mode != 0;
}

void DLSS::upscale(RendererRD::FSR2Effect *p_fsr2, RendererRD::FSR2Effect::Parameters &p_params, Size2i p_target, bool p_cut, uint64_t p_frame) {
	RD *rd = RD::get_singleton();
	const Size2i size = p_params.internal_size;
	const Size2i rounding = (size * 3 - p_target * 2).abs();
	if (stage == STAGE_WAITING_FOR_SIZE && !mode && (wanted.load() & available() & SR) && rounding.x <= 3 && rounding.y <= 3) {
		if (thread.is_started()) {
			thread.wait_to_finish();
		}
		preparation.size = { uint32_t(size.x), uint32_t(size.y) };
		preparation.target = { uint32_t(p_target.x), uint32_t(p_target.y) };
		stage = STAGE_PREPARING;
		run(prepare_task);
	}
	const bool consecutive = last_output == p_params.output && last_frame + 1 == p_frame;
	if (!mode || (last_output.is_valid() && last_frame == p_frame) || rounding.x > 3 || rounding.y > 3) {
		p_params.reset_accumulation = consecutive && (last_mode & SR);
		p_fsr2->upscale(p_params);
		return;
	}

	// A resolve change invalidates both temporal histories, even when the
	// output RID and scale stay the same. Keep a fallback on the first frame.
	const bool new_history = !consecutive || last_mode != mode;
	if (new_history || !(mode & SR)) {
		p_params.reset_accumulation = new_history || p_cut;
		p_fsr2->upscale(p_params);
	}
	// Only the graphics queue uses this history. Other queues can be busy
	// streaming textures. Never block on any queue in ordinary frames.
	if (last_output.is_valid() && (last_size != size || last_target != p_target)) {
		auto *driver = static_cast<RenderingDeviceDriverVulkan *>(rd->get_device_driver());
		auto queue = reinterpret_cast<VkQueue>(rd->get_driver_resource(RD::DRIVER_RESOURCE_COMMAND_QUEUE));
		if (!driver->wait_for_queue_idle(queue)) {
			supported = 0;
			WARN_PRINT("DLSS resize failed. Using FSR 2.");
			return;
		}
	}
#ifdef DLSS_FRAME_GENERATION_ENABLED
	if (mode & FG) {
		FrameGeneration::begin(bridge.capabilities(), p_params, p_target, p_frame, p_cut || new_history);
	}
#endif
	last_output = p_params.output;
	last_frame = p_frame;
	last_mode = mode;
	last_size = size;
	last_target = p_target;
	if (!(mode & SR)) {
		return; // FSR 2 supplies the scene, NGX only interpolates.
	}
	dispatch = { image(rd, p_params.color, size), image(rd, p_params.depth, size),
		image(rd, p_params.velocity, size), image(rd, p_params.output, p_target), p_params.jitter, p_params.delta_time, p_cut || new_history };
	RD::CallbackResource resources[] = {
		{ p_params.color, RD::CALLBACK_RESOURCE_TYPE_TEXTURE, RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE },
		{ p_params.depth, RD::CALLBACK_RESOURCE_TYPE_TEXTURE, RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE },
		{ p_params.velocity, RD::CALLBACK_RESOURCE_TYPE_TEXTURE, RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE },
		// NGX can clear via transfer as well as write via compute.
		{ p_params.output, RD::CALLBACK_RESOURCE_TYPE_TEXTURE, RD::CALLBACK_RESOURCE_USAGE_GENERAL }
	};
	if (rd->driver_callback_add(evaluate, nullptr, VectorView<RD::CallbackResource>(resources, 4)) != OK) {
		supported &= ~SR;
		if (!new_history) {
			p_params.reset_accumulation = true;
			p_fsr2->upscale(p_params);
		}
	}
}

void DLSS::shutdown() {
	if (initialized) {
		if (thread.is_started()) {
			NgxBridge::cancel();
			thread.wait_to_finish();
		}
#ifdef DLSS_FRAME_GENERATION_ENABLED
		FrameGeneration::shutdown();
#endif
		bridge.shutdown();
		initialized = false;
	}
	last_output = RID();
	supported = 0;
	active = 0;
	wanted = 0;
	mode = 0;
}

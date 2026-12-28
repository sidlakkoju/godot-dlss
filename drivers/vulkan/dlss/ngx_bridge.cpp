/**************************************************************************/
/*  ngx_bridge.cpp                                                        */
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

#include "ngx_bridge.h"

#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/os/os.h"
#include "core/version.h"

#ifdef DLSS_FRAME_GENERATION_ENABLED
#include <nvsdk_ngx_defs_dlssg.h>
#endif
#include <nvsdk_ngx_helpers.h>
#include <nvsdk_ngx_helpers_vk.h>

#include <atomic>
#include <string>
#ifdef WINDOWS_ENABLED
#include <windows.h>
#endif

namespace {

// Used by projects that don't set their own.
constexpr const char *default_project_id = "f7fa4fdf-d519-4436-bb7b-cda55c7df26f";
std::atomic_bool unavailable{ false };
std::atomic_bool canceled{ false };
#ifdef DLSS_FRAME_GENERATION_ENABLED
std::atomic_bool generation_disabled{ false };
#endif
constexpr auto quality = NVSDK_NGX_PerfQuality_Value_MaxQuality;

bool check(NVSDK_NGX_Result result, const char *operation) {
	if (NVSDK_NGX_FAILED(result)) {
		print_line(vformat("[DLSS] %s failed (NGX 0x%08x)", operation, uint32_t(result)));
		return false;
	}
	return true;
}

bool error(const char *reason) {
	print_line(vformat("[DLSS] %s.", reason));
	return false;
}

bool available(NVSDK_NGX_Parameter *caps) {
	int supported = 0;
	if (!check(NVSDK_NGX_Parameter_GetI(caps, NVSDK_NGX_Parameter_SuperSampling_Available, &supported), "Availability query")) {
		return false;
	}
	return supported || error("Super Resolution unavailable");
}

std::wstring native_path(const String &path) {
#ifdef WINDOWS_ENABLED
	const Char16String utf16 = path.replace_char('/', '\\').utf16();
	return { utf16.ptr(), utf16.ptr() + utf16.length() };
#else
	return { path.ptr(), path.ptr() + path.length() };
#endif
}

bool prepare_cache(DirAccess *fs, const String &dir, std::wstring &path) {
	if (!dir.is_absolute_path()) {
		return false;
	}
	if (!fs->dir_exists(dir) && (fs->make_dir_recursive(dir) != OK || !fs->dir_exists(dir))) {
		return false;
	}
	path = native_path(dir);
#ifdef WINDOWS_ENABLED
	// DirAccess::is_writable() is a stub on Windows. Check directory
	// permissions without creating or truncating a file.
	HANDLE handle = CreateFileW(path.c_str(), FILE_ADD_FILE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
			nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
	if (handle == INVALID_HANDLE_VALUE) {
		return false;
	}
	CloseHandle(handle);
	return true;
#else
	return fs->is_writable(dir);
#endif
}

// NGX compiles one kernel module per call and gives up after the first that fails.
VKAPI_ATTR VkResult VKAPI_CALL create_module(VkDevice p_device, const VkCuModuleCreateInfoNVX *info, const VkAllocationCallbacks *allocator, VkCuModuleNVX *module) {
	if (canceled) {
		return VK_ERROR_INITIALIZATION_FAILED;
	}
	static const auto create = reinterpret_cast<PFN_vkCreateCuModuleNVX>(vkGetDeviceProcAddr(p_device, "vkCreateCuModuleNVX"));
	return create(p_device, info, allocator, module);
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL get_device_proc(VkDevice p_device, const char *name) {
	PFN_vkVoidFunction function = vkGetDeviceProcAddr(p_device, name);
	return function && !strcmp(name, "vkCreateCuModuleNVX") ? reinterpret_cast<PFN_vkVoidFunction>(create_module) : function;
}

// Keep path storage alive across discovery, initialization and shutdown.
struct Config {
	std::wstring library, cache;
	CharString project_id;
	NVSDK_NGX_ProjectIdDescription project{};
	const wchar_t *path = nullptr;
	NVSDK_NGX_FeatureCommonInfo common{};
	NVSDK_NGX_FeatureDiscoveryInfo discovery{};

	Config() {
		OS *os = OS::get_singleton();
		// Exported games can be launched from an unrelated working directory
		// and installed somewhere read-only.
		const String runtime_dir = os->get_executable_path().get_base_dir();
		String name = os->get_safe_dir_name(GLOBAL_GET("application/config/name"));
		if (name.is_empty()) {
			name = "Godot";
		}
		const String cache_dir = os->get_cache_path().path_join(name).path_join("NGX");
#ifdef WINDOWS_ENABLED
		const char *runtime = "nvngx_dlss.dll";
#else
		const char *runtime = "libnvidia-ngx-dlss.so";
#endif
		Ref<DirAccess> fs = DirAccess::create(DirAccess::ACCESS_FILESYSTEM);
		if (fs.is_null() || !runtime_dir.is_absolute_path() || !fs->file_exists(runtime_dir.path_join(runtime))) {
			error("Super Resolution runtime missing next to the executable");
			return;
		}
		if (!prepare_cache(fs.ptr(), cache_dir, cache)) {
			error("Cannot access the NGX cache");
			return;
		}
		const String id = GLOBAL_GET("rendering/dlss/project_id");
		project_id = (id.is_empty() ? String(default_project_id) : id).utf8();
		project = { project_id.get_data(), NVSDK_NGX_ENGINE_TYPE_CUSTOM, "Godot " GODOT_VERSION_BRANCH };
		library = native_path(runtime_dir);
		path = library.c_str();
		common.PathListInfo = { &path, 1 };
		discovery.SDKVersion = NVSDK_NGX_Version_API;
		discovery.FeatureID = NVSDK_NGX_Feature_SuperSampling;
		discovery.Identifier.IdentifierType = NVSDK_NGX_Application_Identifier_Type_Project_Id;
		discovery.Identifier.v.ProjectDesc = project;
		discovery.ApplicationDataPath = cache.c_str();
		discovery.FeatureInfo = &common;
	}
};

const Config &config() {
	static const Config cfg;
	return cfg;
}

} // namespace

NVSDK_NGX_Resource_VK NgxBridge::resource(const Image &image, bool writable) {
	// MSAA-resolved depth is an R32 float color image on Forward+.
	const bool depth = image.format >= VK_FORMAT_D16_UNORM && image.format <= VK_FORMAT_D32_SFLOAT_S8_UINT && image.format != VK_FORMAT_S8_UINT;
	const VkImageSubresourceRange range = { depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
	return NVSDK_NGX_Create_ImageView_Resource_VK(image.view, image.image, range, image.format, image.width, image.height, writable);
}

bool NgxBridge::requested() {
	// Vulkan extensions can't be added after creating the device, so this is
	// decided once at launch, even if the project turns DLSS on later.
	static const bool enabled = []() {
		const Engine *engine = Engine::get_singleton();
		const OS *os = OS::get_singleton();
		if (engine->is_editor_hint() || engine->is_project_manager_hint() || os->get_current_rendering_method() != "forward_plus") {
			return false;
		}
		// Lets players work around a broken driver without rebuilding the project.
		const String setting = os->get_environment("GODOT_DLSS");
		return setting.is_empty() ? bool(GLOBAL_GET("rendering/dlss/enabled")) : setting == "1";
	}();
	return enabled && !unavailable;
}

void NgxBridge::disable() {
	if (!unavailable.exchange(true)) {
		error("Extension discovery failed or a required extension is missing. Using stock rendering");
	}
}

#ifdef DLSS_FRAME_GENERATION_ENABLED
bool NgxBridge::generate() {
	static const bool enabled = []() {
		const String setting = OS::get_singleton()->get_environment("GODOT_DLSS_FRAME_GENERATION");
		return setting.is_empty() ? bool(GLOBAL_GET("rendering/dlss/experimental_frame_generation")) : setting == "1";
	}();
	return enabled && requested() && !generation_disabled;
}

void NgxBridge::disable_generation() {
	if (!generation_disabled.exchange(true)) {
		error("Frame generation unavailable. Keeping real frames");
	}
}
#endif

bool NgxBridge::extensions(VkInstance instance, VkPhysicalDevice physical_device,
		uint32_t &count, const VkExtensionProperties *&properties, bool generation) {
	count = 0;
	properties = nullptr;
	if (instance) {
		VkPhysicalDeviceProperties gpu{};
		vkGetPhysicalDeviceProperties(physical_device, &gpu);
		if (gpu.vendorID != 0x10de) {
			return false;
		}
	}
	auto info = config().discovery;
#ifdef DLSS_FRAME_GENERATION_ENABLED
	if (generation) {
		info.FeatureID = NVSDK_NGX_Feature_FrameGeneration;
	}
#endif
	if (!info.FeatureInfo) {
		disable();
		return false;
	}
	VkExtensionProperties *names = nullptr;
	const auto result = instance
			? NVSDK_NGX_VULKAN_GetFeatureDeviceExtensionRequirements(instance, physical_device, &info, &count, &names)
			: NVSDK_NGX_VULKAN_GetFeatureInstanceExtensionRequirements(&info, &count, &names);
	if (!check(result, instance ? "Device extension query" : "Instance extension query") || (count && !names)) {
		count = 0;
#ifdef DLSS_FRAME_GENERATION_ENABLED
		if (generation) {
			disable_generation();
			return false;
		}
#endif
		disable();
		return false;
	}
	properties = names;
	return true;
}

bool NgxBridge::supported(VkInstance instance, VkPhysicalDevice physical_device) {
	NVSDK_NGX_FeatureRequirement requirement{};
	return config().discovery.FeatureInfo &&
			!NVSDK_NGX_FAILED(NVSDK_NGX_VULKAN_GetFeatureRequirements(instance, physical_device, &config().discovery, &requirement)) &&
			requirement.FeatureSupported == NVSDK_NGX_FeatureSupportResult_Supported;
}

void NgxBridge::cancel() {
	canceled = true;
}

bool NgxBridge::prepare(uint32_t queue_family, VkExtent2D input, VkExtent2D output) {
	const VkCommandPoolCreateInfo pool_info = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr, 0, queue_family };
	if (vkCreateCommandPool(device, &pool_info, nullptr, &creation_pool) != VK_SUCCESS) {
		creation_pool = VK_NULL_HANDLE;
		return error("Cannot create a command pool");
	}
	const VkCommandBufferAllocateInfo buffer_info = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, creation_pool, VK_COMMAND_BUFFER_LEVEL_SECONDARY, 1 };
	const VkCommandBufferInheritanceInfo inheritance = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO };
	const VkCommandBufferBeginInfo begin_info = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, &inheritance };
	VkCommandBuffer cmd = VK_NULL_HANDLE;
	if (vkAllocateCommandBuffers(device, &buffer_info, &cmd) != VK_SUCCESS || vkBeginCommandBuffer(cmd, &begin_info) != VK_SUCCESS) {
		return error("Cannot record the creation");
	}
	Image color{}, target{};
	color.width = input.width;
	color.height = input.height;
	target.width = output.width;
	target.height = output.height;
	if (!create(cmd, color, target) || vkEndCommandBuffer(cmd) != VK_SUCCESS) {
		return false;
	}
	creation = cmd;
	return true;
}

bool NgxBridge::init(VkInstance instance, VkPhysicalDevice physical_device, VkDevice p_device) {
	const auto &cfg = config();
	if (!check(NVSDK_NGX_VULKAN_Init_with_ProjectID(cfg.project.ProjectId, cfg.project.EngineType, cfg.project.EngineVersion,
					   cfg.cache.c_str(), instance, physical_device, p_device, vkGetInstanceProcAddr, get_device_proc, &cfg.common),
				"Init")) {
		return false;
	}
	device = p_device;
	if (!check(NVSDK_NGX_VULKAN_GetCapabilityParameters(&caps), "Capability query") || !caps || !available(caps) ||
			!check(NVSDK_NGX_VULKAN_AllocateParameters(&params), "Parameter allocation") || !params) {
		shutdown();
		return false;
	}
#ifdef DLSS_FRAME_GENERATION_ENABLED
	unsigned fg = 0;
	if (generate() && (NVSDK_NGX_FAILED(NVSDK_NGX_Parameter_GetUI(caps, NVSDK_NGX_Parameter_FrameGeneration_Available, &fg)) || !fg)) {
		disable_generation();
	}
#endif
	return true;
}

bool NgxBridge::create(VkCommandBuffer cmd, const Image &color, const Image &output) {
	unsigned opt_w = 0, opt_h = 0, max_w = 0, max_h = 0, min_w = 0, min_h = 0;
	float sharpness = 0.0f;
	if (!check(NGX_DLSS_GET_OPTIMAL_SETTINGS(caps, output.width, output.height, quality,
					   &opt_w, &opt_h, &max_w, &max_h, &min_w, &min_h, &sharpness),
				"Quality settings")) {
		return false;
	}
	if (color.width < min_w || color.height < min_h || color.width > max_w || color.height > max_h) {
		print_line(vformat("[DLSS] %dx%d outside Quality range %dx%d to %dx%d (optimal %dx%d)",
				color.width, color.height, min_w, min_h, max_w, max_h, opt_w, opt_h));
		return false;
	}
	if (feature) {
		// The caller waited for the graphics queue before changing dimensions.
		if (!check(NVSDK_NGX_VULKAN_ReleaseFeature(feature), "Release on resize")) {
			return false;
		}
		feature = nullptr;
	}
	NVSDK_NGX_DLSS_Create_Params desc{};
	desc.Feature.InWidth = color.width;
	desc.Feature.InHeight = color.height;
	desc.Feature.InTargetWidth = output.width;
	desc.Feature.InTargetHeight = output.height;
	desc.Feature.InPerfQualityValue = quality;
	desc.InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_IsHDR | NVSDK_NGX_DLSS_Feature_Flags_AutoExposure |
			NVSDK_NGX_DLSS_Feature_Flags_DepthInverted | NVSDK_NGX_DLSS_Feature_Flags_MVLowRes;
	if (!check(NGX_VULKAN_CREATE_DLSS_EXT1(device, cmd, 1, 1, &feature, params, &desc), "Create") || !feature) {
		return false;
	}
	input_size = { color.width, color.height };
	output_size = { output.width, output.height };
	return true;
}

bool NgxBridge::evaluate(VkCommandBuffer cmd, const Image &color, const Image &depth, const Image &motion,
		const Image &output, float jitter_x, float jitter_y, float seconds, bool reset) {
	const auto valid = [](const Image &i) {
		return i.image && i.view && i.format != VK_FORMAT_UNDEFINED && i.width && i.height;
	};
	if (!device || !cmd || !valid(color) || !valid(depth) || !valid(motion) || !valid(output) ||
			color.width != motion.width || color.height != motion.height || color.width != depth.width || color.height != depth.height) {
		return error("Invalid render inputs");
	}
	bool first = false;
	if (creation) {
		// This uploads the network, which NGX shares with features created later. So it has to run even if the size changed since.
		vkCmdExecuteCommands(cmd, 1, &creation);
		creation = VK_NULL_HANDLE;
		first = true;
		if (input_size.width != color.width || input_size.height != color.height ||
				output_size.width != output.width || output_size.height != output.height) {
			// The commands above still use it.
			unused_feature = feature;
			feature = nullptr;
		}
	}
	const bool recreate = !feature || input_size.width != color.width || input_size.height != color.height ||
			output_size.width != output.width || output_size.height != output.height;
	if (recreate && !create(cmd, color, output)) {
		return false;
	}

	auto src = resource(color), z = resource(depth), velocity = resource(motion), dst = resource(output, true);
	NVSDK_NGX_VK_DLSS_Eval_Params frame{};
	frame.Feature.pInColor = &src;
	frame.Feature.pInOutput = &dst;
	frame.pInDepth = &z;
	frame.pInMotionVectors = &velocity;
	frame.InJitterOffsetX = jitter_x;
	frame.InJitterOffsetY = jitter_y;
	// Godot writes unjittered previous UV minus current UV. NGX expects pixels.
	frame.InMVScaleX = float(color.width);
	frame.InMVScaleY = float(color.height);
	frame.InRenderSubrectDimensions = { color.width, color.height };
	frame.InReset = reset || recreate || first;
	frame.InFrameTimeDeltaInMsec = seconds * 1000.0f;
	frame.InPreExposure = 1.0f;
	frame.InExposureScale = 1.0f;
	if (!check(NGX_VULKAN_EVALUATE_DLSS_EXT(cmd, feature, params, &frame), "Evaluate")) {
		return false;
	}
	if (recreate || first) {
		print_line(vformat("[DLSS] Super Resolution Quality dispatched %dx%d -> %dx%d",
				color.width, color.height, output.width, output.height));
	}
	return true;
}

void NgxBridge::shutdown() {
	if (feature) {
		check(NVSDK_NGX_VULKAN_ReleaseFeature(feature), "Release");
		feature = nullptr;
	}
	if (unused_feature) {
		check(NVSDK_NGX_VULKAN_ReleaseFeature(unused_feature), "Release the unused feature");
		unused_feature = nullptr;
	}
	if (creation_pool) {
		vkDestroyCommandPool(device, creation_pool, nullptr);
		creation_pool = VK_NULL_HANDLE;
		creation = VK_NULL_HANDLE;
	}
	if (params) {
		check(NVSDK_NGX_VULKAN_DestroyParameters(params), "Destroy parameters");
		params = nullptr;
	}
	if (caps) {
		check(NVSDK_NGX_VULKAN_DestroyParameters(caps), "Destroy capabilities");
		caps = nullptr;
	}
	if (device) {
		check(NVSDK_NGX_VULKAN_Shutdown1(device), "Shutdown");
		device = VK_NULL_HANDLE;
	}
}

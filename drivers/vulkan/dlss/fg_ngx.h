/**************************************************************************/
/*  fg_ngx.h                                                              */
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

#include "ngx_bridge.h"

// One 2x history on the same Vulkan device and NGX session as Super Resolution.
class FgNgx {
public:
	struct Camera {
		// Unjittered, column-major Vulkan clip space, reverse Z in [0,1].
		float projection[16], reprojection[16], inv_projection[16], inv_reprojection[16];
		float position[3], right[3], up[3], forward[3];
		float near_z, far_z, fov_y, jitter_x, jitter_y, seconds;
		bool reset;
	};

	FgNgx() = default;
	FgNgx(const FgNgx &) = delete;
	FgNgx &operator=(const FgNgx &) = delete;

	using Image = NgxBridge::Image;
	// Inputs in SHADER_READ_ONLY_OPTIMAL, output in GENERAL. The caller skips
	// presenting the interpolation on the first frame, a resize or a cut.
	bool evaluate(VkCommandBuffer cmd, NVSDK_NGX_Parameter *caps, const Image &color,
			const Image &depth, const Image &motion, const Image &output, const Camera &camera);
	// Finish pending submissions before resizing or shutting down. Release
	// this feature before the Super Resolution bridge shuts down NGX.
	void shutdown();

private:
	NVSDK_NGX_Parameter *params = nullptr;
	NVSDK_NGX_Handle *feature = nullptr;
	VkExtent2D render_size{}, display_size{};
	VkFormat display_format = VK_FORMAT_UNDEFINED;

	bool create(VkCommandBuffer cmd, const Image &color, const Image &depth);
};

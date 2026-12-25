/**************************************************************************/
/*  dlss.h                                                                */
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

#include "servers/rendering/renderer_rd/effects/fsr2.h"

// Runs DLSS in place of FSR 2 for one viewport. The renderer calls this whether
// or not DLSS was compiled in. Without it, everything falls through to FSR 2.
namespace DLSS {
// Bits of the script-facing masks, see RenderingDevice.dlss_get_status().
constexpr int SUPER_RESOLUTION = 1;
constexpr int FRAME_GENERATION = 2;

#ifdef DLSS_ENABLED

// Any thread.
Dictionary get_status();
void set_mode(int p_mask);

// Render thread only.
bool initialize();
void begin_frame();
void presented(bool p_real, bool p_generated);
bool is_requested();
// Uses Forward+'s temporal inputs, before tone mapping and the UI.
void upscale(RendererRD::FSR2Effect *p_fsr2, RendererRD::FSR2Effect::Parameters &p_params, Size2i p_target, bool p_cut, uint64_t p_frame);
void shutdown();

#else

inline Dictionary get_status() {
	Dictionary status;
	status["available"] = 0;
	status["requested"] = 0;
	status["active"] = 0;
	status["presented_frames"] = 0;
	status["generated_frames"] = 0;
	return status;
}
inline void set_mode(int p_mask) {}

inline bool initialize() {
	return false;
}
inline void begin_frame() {}
inline void presented(bool p_real, bool p_generated) {}
inline bool is_requested() {
	return false;
}
inline void upscale(RendererRD::FSR2Effect *p_fsr2, RendererRD::FSR2Effect::Parameters &p_params, Size2i p_target, bool p_cut, uint64_t p_frame) {
	p_fsr2->upscale(p_params);
}
inline void shutdown() {}

#endif // DLSS_ENABLED
} // namespace DLSS

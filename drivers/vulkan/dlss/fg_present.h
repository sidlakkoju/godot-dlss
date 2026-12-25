/**************************************************************************/
/*  fg_present.h                                                          */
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

// Single swapchain, graphics and present on one queue. All calls on the render thread.
namespace FgPresent {
// Call after submitting the real frame and before presenting it, under the
// queue lock. VK_NOT_READY leaves the original image and semaphore untouched.
VkResult midpoint(VkDevice device, VkPhysicalDevice physical, uint32_t family, VkQueue queue,
		VkSwapchainKHR chain, const VkImage *images, const VkSemaphore *semaphores, VkFormat format,
		VkExtent2D extent, VkImage generated);
// Before destroying the chain or device, with the graphics queue externally synchronized.
void shutdown(VkSwapchainKHR chain = VK_NULL_HANDLE);
VkResult present(VkQueue queue, VkPresentInfoKHR &info, bool generated);

// Single-window SDR output. An empty extent suppresses generation work.
void configure(VkExtent2D extent);
void ready(VkImage image, VkExtent2D extent);
VkImage consume(VkExtent2D extent);
// Benchmarking only: GODOT_DLSS_FG_TIMING=1 logs when each image was presented.
bool measure();
void enable_wait(VkDevice device);
VkQueue owner(VkSwapchainKHR chain = VK_NULL_HANDLE);
} // namespace FgPresent

/**************************************************************************/
/*  pipeline_hash_map_rd.h                                                */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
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

#include "core/object/worker_thread_pool.h"
#include "core/os/condition_variable.h"
#include "core/os/mutex.h"
#include "core/templates/hash_map.h"
#include "core/templates/hash_set.h"
#include "core/templates/local_vector.h"
#include "core/templates/rb_map.h"
#include "core/templates/rb_set.h"
#include "core/templates/rid.h"
#include "core/templates/safe_refcount.h"
#include "core/templates/vector.h"
#include "servers/rendering/rendering_device.h"
#include "servers/rendering/rendering_server_enums.h"

#define PRINT_PIPELINE_COMPILATION_KEYS 0

template <typename Key, typename CreationClass, typename CreationFunction>
class PipelineHashMapRD {
private:
	CreationClass *creation_object = nullptr;
	CreationFunction creation_function = nullptr;
	Mutex *compilations_mutex = nullptr;
	uint32_t *compilations = nullptr;
	RBMap<uint32_t, RID> hash_map;

	struct CompiledPipeline {
		uint32_t hash = 0;
		RID pipeline;
		uint32_t epoch = 0;
	};

	LocalVector<CompiledPipeline> compiled_queue;
	Mutex compiled_queue_mutex;
	RBSet<uint32_t> compilation_set;
	HashMap<uint32_t, WorkerThreadPool::TaskID> compilation_tasks;
	Mutex local_mutex;

	// Shared with the queued tasks, which can outlive the map.
	struct TaskState {
		SafeRefCount refcount;
		BinaryMutex mutex;
		ConditionVariable retired;
		uint32_t epoch = 0; // Increased every time the pipelines are cleared.
		uint32_t running = 0; // Running tasks from the current epoch.
		uint32_t retiring = 0; // Running tasks from earlier epochs.
		HashSet<uint32_t> unfinished; // Pipelines from the current epoch that are queued or running.
	};

	struct TaskData {
		TaskState *state = nullptr;
		CreationClass *creation_object = nullptr;
		CreationFunction creation_function = nullptr;
		Key key;
		uint32_t key_hash = 0;
		uint32_t epoch = 0;
	};

	TaskState *task_state = nullptr;

	inline static thread_local uint32_t running_task_epoch = 0;

	static void _compile_task(void *p_userdata) {
		TaskData *data = static_cast<TaskData *>(p_userdata);
		TaskState *state = data->state;
		bool dropped = false;

		{
			MutexLock lock(state->mutex);
			// The map, the object and the shader may be gone if the pipelines were cleared after this was queued.
			dropped = data->epoch != state->epoch;
			if (!dropped && _is_exiting()) {
				// Nothing will draw with it. Whoever waits for this task only needs it to finish.
				state->unfinished.erase(data->key_hash);
				dropped = true;
			}
			if (!dropped) {
				state->running++;
			}
		}

		if (!dropped) {
			const uint32_t previous_epoch = running_task_epoch;
			running_task_epoch = data->epoch;
			(data->creation_object->*data->creation_function)(data->key);
			running_task_epoch = previous_epoch;

			MutexLock lock(state->mutex);
			if (data->epoch == state->epoch) {
				state->running--;
				state->unfinished.erase(data->key_hash);
			} else {
				state->retiring--;
				state->retired.notify_all();
			}
		}

		_unreference_task_state(state);
		memdelete(data);
	}

	static bool _is_exiting() {
		const RD *rd = RD::get_singleton();
		return rd == nullptr || rd->is_background_pipeline_compilation_stopped();
	}

	static void _unreference_task_state(TaskState *p_state) {
		if (p_state->refcount.unref()) {
			memdelete(p_state);
		}
	}

	bool _is_unfinished(uint32_t p_key_hash) const {
		MutexLock lock(task_state->mutex);
		return task_state->unfinished.has(p_key_hash);
	}

	bool _add_new_pipelines_to_map() {
		thread_local Vector<uint32_t> hashes_added;
		hashes_added.clear();

		{
			MutexLock lock(compiled_queue_mutex);
			for (const CompiledPipeline &compiled : compiled_queue) {
				hash_map[compiled.hash] = compiled.pipeline;
				hashes_added.push_back(compiled.hash);
			}

			compiled_queue.clear();
		}

		{
			MutexLock local_lock(local_mutex);
			for (uint32_t hash : hashes_added) {
				HashMap<uint32_t, WorkerThreadPool::TaskID>::Iterator task_it = compilation_tasks.find(hash);
				if (task_it != compilation_tasks.end()) {
					compilation_tasks.remove(task_it);
				}
			}
		}

		return !hashes_added.is_empty();
	}

public:
	void add_compiled_pipeline(uint32_t p_hash, RID p_pipeline) {
		compiled_queue_mutex.lock();
		compiled_queue.push_back({ p_hash, p_pipeline, running_task_epoch });
		compiled_queue_mutex.unlock();
	}

	// Start compilation of a pipeline ahead of time in the background. Returns true if the compilation was started, false if it wasn't required. Source is only used for collecting statistics.
	void compile_pipeline(const Key &p_key, uint32_t p_key_hash, RSE::PipelineSource p_source, bool p_high_priority) {
		DEV_ASSERT((creation_object != nullptr) && (creation_function != nullptr) && "Creation object and function was not set before attempting to compile a pipeline.");

		if (unlikely(_is_exiting())) {
			return;
		}

		MutexLock local_lock(local_mutex);
		if (compilation_set.has(p_key_hash)) {
			// Check if the pipeline was already submitted.
			return;
		}

		// Record the pipeline as submitted, a task can't be started for it again.
		compilation_set.insert(p_key_hash);

		if (compilations_mutex != nullptr) {
			MutexLock compilations_lock(*compilations_mutex);
			compilations[p_source]++;
		}

#if PRINT_PIPELINE_COMPILATION_KEYS
		String source_name = "UNKNOWN";
		switch (p_source) {
			case RSE::PIPELINE_SOURCE_CANVAS:
				source_name = "CANVAS";
				break;
			case RSE::PIPELINE_SOURCE_MESH:
				source_name = "MESH";
				break;
			case RSE::PIPELINE_SOURCE_SURFACE:
				source_name = "SURFACE";
				break;
			case RSE::PIPELINE_SOURCE_DRAW:
				source_name = "DRAW";
				break;
			case RSE::PIPELINE_SOURCE_SPECIALIZATION:
				source_name = "SPECIALIZATION";
				break;
		}

		print_line("HASH:", p_key_hash, "SOURCE:", source_name);
#endif

		// Queue a background compilation task.
		TaskData *data = memnew(TaskData);
		data->state = task_state;
		data->creation_object = creation_object;
		data->creation_function = creation_function;
		data->key = p_key;
		data->key_hash = p_key_hash;
		{
			MutexLock lock(task_state->mutex);
			data->epoch = task_state->epoch;
			task_state->unfinished.insert(p_key_hash);
		}
		task_state->refcount.ref();

		WorkerThreadPool::TaskID task_id = WorkerThreadPool::get_singleton()->add_native_task(&PipelineHashMapRD::_compile_task, data, p_high_priority, "PipelineCompilation");
		compilation_tasks.insert(p_key_hash, task_id);
	}

	void wait_for_pipeline(uint32_t p_key_hash) {
		WorkerThreadPool::TaskID task_id_to_wait = WorkerThreadPool::INVALID_TASK_ID;

		{
			MutexLock local_lock(local_mutex);
			if (!compilation_set.has(p_key_hash)) {
				// The pipeline was never submitted, we can't wait for it.
				return;
			}

			HashMap<uint32_t, WorkerThreadPool::TaskID>::Iterator task_it = compilation_tasks.find(p_key_hash);
			if (task_it != compilation_tasks.end()) {
				// Wait for and remove the compilation task if it exists.
				task_id_to_wait = task_it->value;
				compilation_tasks.remove(task_it);
			}
		}

		if (task_id_to_wait != WorkerThreadPool::INVALID_TASK_ID) {
			WorkerThreadPool::get_singleton()->wait_for_task_completion(task_id_to_wait);
		}
	}

	// Retrieve a pipeline. It'll return an empty pipeline if it's not available yet, but it'll be guaranteed to succeed if 'wait for compilation' is true and stall as necessary. Source is just an optional number to aid debugging.
	RID get_pipeline(const Key &p_key, uint32_t p_key_hash, bool p_wait_for_compilation, RSE::PipelineSource p_source) {
		RBMap<uint32_t, RID>::Element *e = hash_map.find(p_key_hash);

		if (e == nullptr) {
			// Check if there's any new pipelines that need to be added and try again. This method triggers a mutex lock.
			if (_add_new_pipelines_to_map()) {
				e = hash_map.find(p_key_hash);
			}
		}

		if (e == nullptr) {
			// Request compilation. The method will ignore the request if it's already being compiled.
			compile_pipeline(p_key, p_key_hash, p_source, p_wait_for_compilation);

			if (p_wait_for_compilation) {
				wait_for_pipeline(p_key_hash);
				const bool unfinished = _is_unfinished(p_key_hash); // Before collecting the results, or it could finish in between.
				_add_new_pipelines_to_map();

				e = hash_map.find(p_key_hash);
				if (e != nullptr) {
					return e->value();
				} else if (unfinished) {
					// A loading thread is already waiting for this one, so there was no task left to wait for. Try again next time.
					return RID();
				} else {
					// Pipeline could not be compiled due to an internal error. Store an empty RID so compilation is not attempted again.
					hash_map[p_key_hash] = RID();
					return RID();
				}
			} else {
				return RID();
			}
		} else {
			return e->value();
		}
	}

	// Delete all cached pipelines. Waits for the pipelines being compiled, so none of them uses the shader once this returns.
	// Pipelines still queued are dropped instead. Waiting for those can deadlock if all workers are waiting for this thread.
	void clear_pipelines() {
		uint32_t epoch = 0;
		{
			// Together, so that a pipeline requested from now on is still known as submitted afterwards.
			MutexLock local_lock(local_mutex);
			compilation_set.clear();
			compilation_tasks.clear();

			MutexLock lock(task_state->mutex);
			epoch = ++task_state->epoch;
			task_state->retiring += task_state->running;
			task_state->running = 0;
			task_state->unfinished.clear();
		}
		{
			MutexLock lock(task_state->mutex);
			while (task_state->retiring > 0) {
				task_state->retired.wait(lock);
			}
		}

		{
			MutexLock lock(compiled_queue_mutex);
			uint32_t kept = 0;
			for (const CompiledPipeline &compiled : compiled_queue) {
				if (compiled.epoch == epoch) {
					compiled_queue[kept++] = compiled;
				} else if (compiled.pipeline.is_valid()) {
					RD::get_singleton()->free_rid(compiled.pipeline);
				}
			}
			compiled_queue.resize(kept);
		}

		for (KeyValue<uint32_t, RID> entry : hash_map) {
			if (entry.value.is_valid()) {
				RD::get_singleton()->free_rid(entry.value);
			}
		}

		hash_map.clear();
	}

	// Set the external pipeline compilations array to increase the counters on every time a pipeline is compiled.
	void set_compilations(uint32_t *p_compilations, Mutex *p_compilations_mutex) {
		compilations = p_compilations;
		compilations_mutex = p_compilations_mutex;
	}

	void set_creation_object_and_function(CreationClass *p_creation_object, CreationFunction p_creation_function) {
		creation_object = p_creation_object;
		creation_function = p_creation_function;
	}

	PipelineHashMapRD() {
		task_state = memnew(TaskState);
		task_state->refcount.init();
	}

	~PipelineHashMapRD() {
		clear_pipelines();
		_unreference_task_state(task_state);
	}
};

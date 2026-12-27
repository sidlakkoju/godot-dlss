/**************************************************************************/
/*  test_worker_thread_pool.cpp                                           */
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

#include "tests/test_macros.h"

TEST_FORCE_LINK(test_worker_thread_pool)

#include "core/object/callable_mp.h"
#include "core/object/worker_thread_pool.h"
#include "core/os/os.h"
#include "core/os/thread.h"
#include "tests/test_tools.h"

namespace TestWorkerThreadPool {

static LocalVector<SafeNumeric<int>> counter;
static SafeFlag exit;

static void static_test(void *p_arg) {
	counter[(uint64_t)p_arg].increment();
	counter[0].add(2);
}
static void static_callable_test() {
	counter[0].sub(2);
}
TEST_CASE("[WorkerThreadPool] Process threads using individual tasks") {
	for (int iterations = 0; iterations < 500; iterations++) {
		const int count = Math::pow(2.0f, Math::random(0.0f, 5.0f));
		const bool low_priority = Math::rand() % 2;

		LocalVector<WorkerThreadPool::TaskID> tasks1;
		LocalVector<WorkerThreadPool::TaskID> tasks2;
		tasks1.resize(count);
		tasks2.resize(count);

		counter.clear();
		counter.resize(count);
		for (int i = 0; i < count; i++) {
			tasks1[i] = WorkerThreadPool::get_singleton()->add_native_task(static_test, (void *)(uintptr_t)i, low_priority);
			tasks2[i] = WorkerThreadPool::get_singleton()->add_task(callable_mp_static(static_callable_test), !low_priority);
		}
		for (int i = 0; i < count; i++) {
			WorkerThreadPool::get_singleton()->wait_for_task_completion(tasks1[i]);
			WorkerThreadPool::get_singleton()->wait_for_task_completion(tasks2[i]);
		}

		bool all_run_once = true;
		for (int i = 0; i < count; i++) {
			//Reduce number of check messages
			all_run_once &= counter[i].get() == 1;
		}
		CHECK(all_run_once);
	}
}

static void static_group_test(void *p_arg, uint32_t p_index) {
	counter[p_index].increment();
	counter[0].add((uintptr_t)p_arg);
}
static void static_callable_group_test(uint32_t p_index) {
	counter[p_index].increment();
	counter[0].sub(2);
}
TEST_CASE("[WorkerThreadPool] Process elements using group tasks") {
	for (int iterations = 0; iterations < 500; iterations++) {
		const int count = Math::pow(2.0f, Math::random(0.0f, 5.0f));
		const int tasks = Math::pow(2.0f, Math::random(0.0f, 5.0f));
		const bool low_priority = Math::rand() % 2;

		counter.clear();
		counter.resize(count);
		WorkerThreadPool::GroupID group1 = WorkerThreadPool::get_singleton()->add_native_group_task(static_group_test, (void *)2, count, tasks, !low_priority);
		WorkerThreadPool::GroupID group2 = WorkerThreadPool::get_singleton()->add_group_task(callable_mp_static(static_callable_group_test), count, tasks, low_priority);
		WorkerThreadPool::get_singleton()->wait_for_group_task_completion(group1);
		WorkerThreadPool::get_singleton()->wait_for_group_task_completion(group2);

		bool all_run_once = true;
		for (int i = 0; i < count; i++) {
			//Reduce number of check messages
			all_run_once &= counter[i].get() == 2;
		}
		CHECK(all_run_once);
	}
}

static void static_test_daemon(void *p_arg) {
	while (!exit.is_set()) {
		counter[0].add(1);
		WorkerThreadPool::get_singleton()->yield();
	}
}

static void static_busy_task(void *p_arg) {
	while (!exit.is_set()) {
		OS::get_singleton()->delay_usec(1);
	}
}

static void static_legit_task(void *p_arg) {
	*((bool *)p_arg) = counter[0].get() > 0;
	counter[1].add(1);
}

TEST_CASE("[WorkerThreadPool] Run a yielding daemon as the only hope for other tasks to run") {
	exit.clear();
	counter.clear();
	counter.resize(2);

	WorkerThreadPool::TaskID daemon_task_id = WorkerThreadPool::get_singleton()->add_native_task(static_test_daemon, nullptr, true);

	int num_threads = WorkerThreadPool::get_singleton()->get_thread_count();

	// Keep all the other threads busy.
	LocalVector<WorkerThreadPool::TaskID> task_ids;
	for (int i = 0; i < num_threads - 1; i++) {
		task_ids.push_back(WorkerThreadPool::get_singleton()->add_native_task(static_busy_task, nullptr, true));
	}

	LocalVector<bool> legit_task_needed_yield;
	int legit_tasks_count = num_threads * 4;
	legit_task_needed_yield.resize(legit_tasks_count);
	for (int i = 0; i < legit_tasks_count; i++) {
		legit_task_needed_yield[i] = false;
		task_ids.push_back(WorkerThreadPool::get_singleton()->add_native_task(static_legit_task, &legit_task_needed_yield[i], i >= legit_tasks_count / 2));
	}

	while (counter[1].get() != legit_tasks_count) {
		OS::get_singleton()->delay_usec(1);
	}

	exit.set();
	for (uint32_t i = 0; i < task_ids.size(); i++) {
		WorkerThreadPool::get_singleton()->wait_for_task_completion(task_ids[i]);
	}
	WorkerThreadPool::get_singleton()->notify_yield_over(daemon_task_id);
	WorkerThreadPool::get_singleton()->wait_for_task_completion(daemon_task_id);

	CHECK_MESSAGE(counter[0].get() > 0, "Daemon task should have looped at least once.");
	CHECK_MESSAGE(counter[1].get() == legit_tasks_count, "All legit tasks should have been able to run.");

	bool all_needed_yield = true;
	for (int i = 0; i < legit_tasks_count; i++) {
		if (!legit_task_needed_yield[i]) {
			all_needed_yield = false;
			break;
		}
	}
	CHECK_MESSAGE(all_needed_yield, "All legit tasks should have needed the daemon yielding to run.");
}

static WorkerThreadPool *exiting_pool = nullptr;
static SafeFlag request_pending;
static Semaphore request_answered;

static void static_answer_request() {
	if (request_pending.is_set()) {
		request_pending.clear();
		request_answered.post();
	}
}
static void static_requesting_task(void *p_arg) {
	// Give the other threads time to report being idle.
	OS::get_singleton()->delay_usec(20000);
	request_pending.set();
	request_answered.wait();
	counter[0].increment();
}
static void static_task_adding_another(void *p_arg) {
	OS::get_singleton()->delay_usec(20000);
	exiting_pool->add_native_task(static_requesting_task, nullptr, true);
}
static void static_slow_task(void *p_arg) {
	OS::get_singleton()->delay_usec(20000);
}
static void static_task_awaiting_another(void *p_arg) {
	WorkerThreadPool::TaskID task_id = exiting_pool->add_native_task(static_slow_task, nullptr, true);
	exiting_pool->wait_for_task_completion(task_id);
	static_requesting_task(nullptr);
}

TEST_CASE("[WorkerThreadPool] Tasks can ask the exiting thread for something while languages exit") {
	void (*task)(void *) = nullptr;
	SUBCASE("Task already running") {
		task = static_requesting_task;
	}
	SUBCASE("Task added by a running one") {
		task = static_task_adding_another;
	}
	SUBCASE("Task resumed after waiting for another") {
		task = static_task_awaiting_another;
	}

	for (int i = 0; i < 10; i++) {
		counter.clear();
		counter.resize(1);

		exiting_pool = memnew(WorkerThreadPool(false));
		exiting_pool->init(4);
		exiting_pool->add_native_task(task, nullptr, true);
		exiting_pool->exit_languages_threads(static_answer_request);
		CHECK_MESSAGE(counter[0].get() == 1, "The task should have been answered and finished.");
		exiting_pool->finish();
		memdelete(exiting_pool);
		exiting_pool = nullptr;
	}
}

// A pool whose workers all wait for a mutex that the test holds, like loading threads waiting for a shader that is compiling.
struct BlockedPool {
	WorkerThreadPool *pool = nullptr;
	Mutex mutex;
	SafeNumeric<int> workers_started;
	LocalVector<WorkerThreadPool::TaskID> tasks;

	void _block() {
		workers_started.increment();
		MutexLock lock(mutex);
	}
	static void _block_task(void *p_self) {
		((BlockedPool *)p_self)->_block();
	}

	BlockedPool(int p_threads) {
		pool = memnew(WorkerThreadPool(false));
		pool->init(p_threads);
		mutex.lock();
		for (int i = 0; i < p_threads; i++) {
			tasks.push_back(pool->add_native_task(_block_task, this, true));
			// One at a time: adding several tasks at once doesn't always wake as many workers.
			while (workers_started.get() <= i) {
				OS::get_singleton()->delay_usec(1);
			}
		}
	}
	void release() {
		mutex.unlock();
		for (WorkerThreadPool::TaskID task : tasks) {
			pool->wait_for_task_completion(task);
		}
		tasks.clear();
	}
	// Returns whether every task and group was freed.
	bool free_pool() {
		pool->exit_languages_threads();
		return free_exited_pool();
	}
	bool free_exited_pool() {
		pool->finish();
		ErrorDetector ed;
		ERR_PRINT_OFF;
		memdelete(pool);
		ERR_PRINT_ON;
		pool = nullptr;
		return !ed.has_error;
	}
};

struct GroupElements {
	// Copied into the group. Counts the copies, to check that the group deletes its own exactly once.
	struct Userdata {
		static inline SafeNumeric<int> alive;
		int value = 0;
		Userdata() { alive.increment(); }
		Userdata(const Userdata &p_other) :
				value(p_other.value) { alive.increment(); }
		Userdata &operator=(const Userdata &p_other) = default;
		~Userdata() { alive.decrement(); }
	};

	LocalVector<SafeNumeric<int>> runs;
	SafeNumeric<int> run_by_waiter;
	Thread::ID waiter = Thread::UNASSIGNED_ID;
	SafeNumeric<int> started;
	int hold_until_started = 0; // Elements on other threads wait until this many have started.

	void run(uint32_t p_index, Userdata p_userdata) {
		started.increment();
		if (Thread::get_caller_id() == waiter) {
			run_by_waiter.increment();
		} else {
			while (started.get() < hold_until_started) {
				OS::get_singleton()->delay_usec(1);
			}
		}
		runs[p_index].add(p_userdata.value);
	}
	static void run_native(void *p_self, uint32_t p_index) {
		Userdata userdata;
		userdata.value = 1;
		((GroupElements *)p_self)->run(p_index, userdata);
	}

	WorkerThreadPool::GroupID add(WorkerThreadPool *p_pool, bool p_native, int p_tasks = -1) {
		if (p_native) {
			return p_pool->add_native_group_task(run_native, this, runs.size(), p_tasks, true);
		}
		Userdata userdata;
		userdata.value = 1;
		return p_pool->add_template_group_task(this, &GroupElements::run, userdata, runs.size(), p_tasks, true);
	}
	bool all_run_once() const {
		for (const SafeNumeric<int> &count : runs) {
			if (count.get() != 1) {
				return false;
			}
		}
		return true;
	}

	GroupElements(int p_count) {
		runs.resize(p_count);
		waiter = Thread::get_caller_id();
	}
};

TEST_CASE("[WorkerThreadPool] The waiting thread completes a group when no worker is free") {
	for (int threads = 1; threads <= 4; threads++) {
		for (int native = 0; native < 2; native++) {
			for (int count : { 0, 1, 7, 64 }) {
				BlockedPool blocked(threads);
				GroupElements elements(count);
				WorkerThreadPool::GroupID group = elements.add(blocked.pool, native);
				blocked.pool->complete_group_task(group);
				CHECK_MESSAGE(elements.all_run_once(), "Every element should have run once.");
				CHECK_MESSAGE(elements.run_by_waiter.get() == count, "The waiting thread should have run every element.");
				CHECK_MESSAGE(GroupElements::Userdata::alive.get() == 0, "The group should have deleted its data once.");

				// The group's own tasks only start now.
				blocked.release();
				CHECK_MESSAGE(blocked.free_pool(), "The group and its late tasks should have been freed.");
				CHECK_MESSAGE(elements.all_run_once(), "The late tasks should have run nothing.");
			}
		}
	}
}

TEST_CASE("[WorkerThreadPool] The waiting thread shares a group with a worker") {
	WorkerThreadPool *pool = memnew(WorkerThreadPool(false));
	pool->init(1);
	for (int native = 0; native < 2; native++) {
		{
			// The worker holds one element until the waiting thread has run the rest.
			GroupElements elements(8);
			elements.hold_until_started = 8;
			WorkerThreadPool::GroupID group = elements.add(pool, native);
			while (elements.started.get() < 1) {
				OS::get_singleton()->delay_usec(1);
			}
			pool->complete_group_task(group);
			CHECK(elements.all_run_once());
			CHECK_MESSAGE(elements.run_by_waiter.get() == 7, "The waiting thread should have run what the worker hadn't started.");
		}
		{
			GroupElements elements(8);
			WorkerThreadPool::GroupID group = elements.add(pool, native);
			while (!pool->is_group_task_completed(group)) {
				OS::get_singleton()->delay_usec(1);
			}
			pool->complete_group_task(group);
			CHECK(elements.all_run_once());
			CHECK_MESSAGE(elements.run_by_waiter.get() == 0, "Nothing should have been left for the waiting thread.");
		}
		CHECK(GroupElements::Userdata::alive.get() == 0);
	}
	pool->exit_languages_threads();
	pool->finish();
	memdelete(pool);
}

struct GroupWaiter {
	WorkerThreadPool *pool = nullptr;
	GroupElements *elements = nullptr;
	WorkerThreadPool::GroupID group = WorkerThreadPool::INVALID_TASK_ID;

	static void complete(void *p_self) {
		GroupWaiter *self = (GroupWaiter *)p_self;
		self->elements->waiter = Thread::get_caller_id();
		self->pool->complete_group_task(self->group);
	}
};

TEST_CASE("[WorkerThreadPool] Two threads complete their own groups when no worker is free") {
	for (int i = 0; i < 20; i++) {
		BlockedPool blocked(2);
		GroupElements elements[2] = { GroupElements(32), GroupElements(32) };
		GroupWaiter waiters[2];
		Thread threads[2];
		for (int j = 0; j < 2; j++) {
			waiters[j].pool = blocked.pool;
			waiters[j].elements = &elements[j];
			waiters[j].group = elements[j].add(blocked.pool, j);
		}
		for (int j = 0; j < 2; j++) {
			threads[j].start(GroupWaiter::complete, &waiters[j]);
		}
		for (int j = 0; j < 2; j++) {
			threads[j].wait_to_finish();
			CHECK(elements[j].all_run_once());
			CHECK_MESSAGE(elements[j].run_by_waiter.get() == 32, "Each thread should have run its own group only.");
		}
		blocked.release();
		CHECK(blocked.free_pool());
	}
}

static void static_complete_own_group(void *p_pool) {
	GroupElements elements(16);
	WorkerThreadPool::GroupID group = elements.add((WorkerThreadPool *)p_pool, false);
	((WorkerThreadPool *)p_pool)->complete_group_task(group);
	counter[0].add(elements.all_run_once() && elements.run_by_waiter.get() == 16);
}

TEST_CASE("[WorkerThreadPool] A pool's only worker completes a group of its own") {
	counter.clear();
	counter.resize(1);
	WorkerThreadPool *pool = memnew(WorkerThreadPool(false));
	pool->init(1);
	WorkerThreadPool::TaskID task = pool->add_native_task(static_complete_own_group, pool, true);
	pool->wait_for_task_completion(task);
	CHECK(counter[0].get() == 1);
	pool->exit_languages_threads();
	pool->finish();
	memdelete(pool);
}

static BlockedPool *exiting_blocked_pool = nullptr;
static int exit_answers = 0;

static void static_release_on_exit() {
	if (++exit_answers == 5) {
		exiting_blocked_pool->mutex.unlock();
	}
}

TEST_CASE("[WorkerThreadPool] Quit while the tasks of completed groups are still queued") {
	for (int threads = 1; threads <= 4; threads++) {
		BlockedPool blocked(threads);
		for (int i = 0; i < 4; i++) {
			GroupElements elements(8);
			blocked.pool->complete_group_task(elements.add(blocked.pool, i % 2));
			CHECK(elements.all_run_once());
		}
		// The workers are still blocked, so the pool starts exiting with all of the groups' tasks queued.
		exiting_blocked_pool = &blocked;
		exit_answers = 0;
		blocked.pool->exit_languages_threads(static_release_on_exit);
		CHECK(exit_answers >= 5);
		CHECK_MESSAGE(blocked.free_exited_pool(), "The groups and their tasks should have been freed.");
		exiting_blocked_pool = nullptr;
	}
}

TEST_CASE("[WorkerThreadPool] Complete groups while the workers compete for their elements") {
	WorkerThreadPool *pool = memnew(WorkerThreadPool(false));
	pool->init(4);
	bool all_run_once = true;
	for (int i = 0; i < 2000; i++) {
		GroupElements elements(Math::rand() % 12);
		WorkerThreadPool::GroupID group = elements.add(pool, i % 2, 1 + Math::rand() % 6);
		pool->complete_group_task(group);
		all_run_once &= elements.all_run_once();
	}
	CHECK(all_run_once);
	CHECK(GroupElements::Userdata::alive.get() == 0);
	pool->exit_languages_threads();
	pool->finish();
	ErrorDetector ed;
	memdelete(pool);
	CHECK_FALSE_MESSAGE(ed.has_error, "Every group and task should have been freed.");
}

} // namespace TestWorkerThreadPool

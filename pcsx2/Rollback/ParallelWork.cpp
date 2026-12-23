// SPDX-FileCopyrightText: 2026 NA2 Evolution Online contributors
// SPDX-License-Identifier: GPL-3.0+

#include "Rollback/ParallelWork.h"

#include "Host.h"

#include "common/Threading.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <thread>

namespace
{
	struct Pool
	{
		std::mutex mutex;
		std::condition_variable wake;
		// The current job, written under the mutex. The helper copies it under the mutex too.
		const std::function<void(size_t)>* fn = nullptr;
		size_t count = 0;
		u32 generation = 0;
		// Next index to take: job generation in the upper half, index in the lower. A helper that still holds
		// an older job cannot take an index of a newer one (it would run the wrong function).
		std::atomic<u64> next{0};
		std::atomic<size_t> done{0};
		bool started = false;
	};

	// Never destroyed: the helper may still wait on it when the program exits.
	Pool* s_pool = nullptr;
	bool s_checked = false;
	bool s_enabled = true;
} // namespace

static void Work(Pool& pool, const std::function<void(size_t)>& fn, size_t count, u32 generation)
{
	for (;;)
	{
		u64 value = pool.next.load(std::memory_order_acquire);
		do
		{
			if (static_cast<u32>(value >> 32) != generation || static_cast<u32>(value) >= count)
				return;
		} while (!pool.next.compare_exchange_weak(value, value + 1, std::memory_order_acq_rel));
		fn(static_cast<u32>(value));
		pool.done.fetch_add(1, std::memory_order_release);
	}
}

static void HelperThread(Pool* pool)
{
	Threading::SetNameOfCurrentThread("Rollback snapshot");
	u32 seen = 0;
	for (;;)
	{
		const std::function<void(size_t)>* fn;
		size_t count;
		{
			std::unique_lock lock(pool->mutex);
			pool->wake.wait(lock, [&]() { return pool->generation != seen; });
			seen = pool->generation;
			fn = pool->fn;
			count = pool->count;
		}
		// Work() only calls fn while the job of this generation still has indices left, and the caller waits
		// for every index that was taken: fn is alive whenever it is called.
		if (fn)
			Work(*pool, *fn, count, seen);
	}
}

void Rollback::RunParallel(size_t count, const std::function<void(size_t)>& fn)
{
	if (!s_checked)
	{
		s_checked = true;
		s_enabled = Host::GetBaseBoolSettingValue("EmuCore/Rollback", "ParallelSnapshots", true) &&
		            std::thread::hardware_concurrency() >= 2;
	}
	if (!s_enabled || count < 2)
	{
		for (size_t i = 0; i < count; i++)
			fn(i);
		return;
	}

	if (!s_pool)
		s_pool = new Pool();
	Pool& pool = *s_pool;
	u32 generation;
	{
		std::unique_lock lock(pool.mutex);
		if (!pool.started)
		{
			pool.started = true;
			std::thread(HelperThread, &pool).detach();
		}
		generation = ++pool.generation;
		pool.fn = &fn;
		pool.count = count;
		pool.done.store(0, std::memory_order_release);
		pool.next.store(static_cast<u64>(generation) << 32, std::memory_order_release);
	}
	pool.wake.notify_one();

	Work(pool, fn, count, generation);
	// The helper may still be inside its last piece.
	while (pool.done.load(std::memory_order_acquire) < count)
		std::this_thread::yield();

	std::unique_lock lock(pool.mutex);
	pool.fn = nullptr;
}

void Rollback::CopyParallel(void* dst, const void* src, size_t size)
{
	static constexpr size_t PIECE = 1024 * 1024;
	if (size < 4 * PIECE)
	{
		std::memcpy(dst, src, size);
		return;
	}
	RunParallel((size + PIECE - 1) / PIECE, [dst, src, size](size_t i) {
		const size_t offset = i * PIECE;
		std::memcpy(static_cast<u8*>(dst) + offset, static_cast<const u8*>(src) + offset, std::min(PIECE, size - offset));
	});
}

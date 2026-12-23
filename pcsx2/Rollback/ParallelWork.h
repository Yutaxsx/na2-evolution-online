// SPDX-FileCopyrightText: 2026 NA2 Evolution Online contributors
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include "common/Pcsx2Defs.h"

#include <cstddef>
#include <functional>

namespace Rollback
{
	/// Runs fn(0) .. fn(count - 1), each exactly once, on the calling thread and on one helper thread, and
	/// returns when all of them are done. For the big memory copies and comparisons of a snapshot: one core
	/// alone does not use the memory bandwidth of the machine, and a snapshot is taken every frame.
	/// fn must be safe to run for different indices at the same time. Only one caller at a time (CPU thread).
	/// [EmuCore/Rollback] ParallelSnapshots = false: everything on the calling thread.
	void RunParallel(size_t count, const std::function<void(size_t)>& fn);

	/// memcpy for large blocks, in pieces on two threads.
	void CopyParallel(void* dst, const void* src, size_t size);
} // namespace Rollback

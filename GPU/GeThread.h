// Runs the display lists of the PSP's graphics chip on a thread of its own, so the emulated CPU goes
// on at the same time, as it does on the real machine.
//
// The rules that keep it equal to running the list at once, inside the syscall:
// - Everything on the CPU's side that looks at or changes the GPU waits for the list first (Drain(),
//   done by the "gpu" handle in GPU.h). Cache invalidations are the exception: they are noted and
//   done after the list, which is the order they had anyway.
// - The CPU never gets ahead of the GE in emulated time (Advance()), and the interrupts and events
//   a list raises are scheduled by the CPU's thread, at the tick they belong to.
// What is left is what the game does to memory while a list runs, as on a PSP.

#pragma once

#include <atomic>

#include "Common/CommonTypes.h"

class GPUCommon;

namespace GeThread {

// A list was handed over and what it did hasn't been taken in yet.
extern std::atomic<bool> g_active;
extern std::atomic<u64> g_progress;

// Follows the setting (iGeThread). Called before a list is run.
void Update();
bool Enabled();
// Once per frame: whether the game is behind its time. If that goes on, "auto" starts the thread.
void NoteFrame(bool late);
void Reset();
void Shutdown();

bool OnWorker();
// Starts running the queued lists. Drained before.
void Start(GPUCommon *gpu, u64 startTicks);

void DrainSlow();
inline void Drain() {
	if (g_active.load(std::memory_order_acquire))
		DrainSlow();
}

// For CoreTiming: waits until the GE has passed now, and says how many ticks further the CPU may go.
int AdvanceSlow(u64 now);
inline int Advance(u64 now) {
	return g_active.load(std::memory_order_relaxed) ? AdvanceSlow(now) : 0x7FFFFFFF;
}

// The worker's place in emulated time.
void Publish(u64 ticks);

// These are put off while a list runs.
void InvalidateCache(u32 addr, int size, int type);
void NotifyVideoCopy(u32 dest, u32 src, int size);

// From the worker: have the CPU's thread schedule these. False when not on the worker.
bool DeferSync(int type, int id, u64 atTicks);
bool DeferInterrupt(int listid, u32 pc, u64 atTicks);

}  // namespace GeThread

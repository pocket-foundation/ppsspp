#include "ppsspp_config.h"

#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

#include "Common/Log.h"
#include "Common/Thread/ThreadUtil.h"
#include "Core/Config.h"
#include "Core/HLE/sceGe.h"
#include "GPU/GPU.h"
#include "GPU/GPUCommon.h"
#include "GPU/GeThread.h"

namespace GeThread {

std::atomic<bool> g_active;
std::atomic<u64> g_progress;

namespace {

enum class What { SYNC, INTERRUPT, INVALIDATE, VIDEO_COPY };
struct Later {
	What what;
	int a;
	u32 b;
	int c;
	u64 ticks;
};

// How far the CPU goes before it looks where the GE is, in ticks (about 0.1 and 1 ms).
constexpr int MIN_SLICE = 33000;
constexpr int MAX_SLICE = 333000;

std::thread worker;
std::thread::id owner;
std::mutex lock;
std::condition_variable wake, idle;
bool enabled, running, quit;
bool slowGame;
int frames, lateInPart, slowParts;
GPUCommon *lists;
u64 start;
// What the owner waits to see passed, 0 for nothing.
std::atomic<u64> waitFor;
std::vector<Later> raised, putOff;
u64 fpMode;
thread_local bool onWorker;

#if PPSSPP_ARCH(ARM64) && !defined(_MSC_VER)
u64 GetFPMode() { u64 v; asm volatile("mrs %0, fpcr" : "=r"(v)); return v; }
void SetFPMode(u64 v) { asm volatile("msr fpcr, %0" : : "r"(v)); }
#else
u64 GetFPMode() { return 0; }
void SetFPMode(u64) {}
#endif

void Loop() {
	SetCurrentThreadName("GeThread");
	onWorker = true;
	std::unique_lock<std::mutex> guard(lock);
	for (;;) {
		wake.wait(guard, [] { return running || quit; });
		if (quit)
			return;
		guard.unlock();
		SetFPMode(fpMode);
		lists->RunDLQueue(start);
		guard.lock();
		running = false;
		idle.notify_all();
	}
}

}  // namespace

static void StopWorker();

void Update() {
	const bool on = g_Config.iGeThread == 2 || (g_Config.iGeThread == 1 && slowGame);
	if (on == enabled)
		return;
	Drain();
	enabled = on;
	if (!on)
		StopWorker();
}

// Two late frames of each second, for three seconds: not just a moment of loading.
void NoteFrame(bool late) {
	lateInPart += late;
	if (++frames < 60)
		return;
	slowParts = lateInPart >= 2 ? slowParts + 1 : 0;
	if (slowParts >= 3 && !slowGame) {
		slowGame = true;
		INFO_LOG(Log::G3D, "The game is slow: running its display lists on another thread");
	}
	frames = lateInPart = 0;
}

void Reset() {
	slowGame = false;
	frames = lateInPart = slowParts = 0;
}

bool Enabled() {
	return enabled;
}

void Shutdown() {
	StopWorker();
	enabled = false;
}

static void StopWorker() {
	Drain();
	if (!worker.joinable())
		return;
	{
		std::lock_guard<std::mutex> guard(lock);
		quit = true;
	}
	wake.notify_all();
	worker.join();
	quit = false;
}

bool OnWorker() {
	return onWorker;
}

void Start(GPUCommon *gpu, u64 startTicks) {
	if (!worker.joinable())
		worker = std::thread(&Loop);
	{
		std::lock_guard<std::mutex> guard(lock);
		lists = gpu;
		start = startTicks;
		owner = std::this_thread::get_id();
		fpMode = GetFPMode();
		g_progress.store(startTicks, std::memory_order_relaxed);
		running = true;
		g_active.store(true, std::memory_order_release);
	}
	wake.notify_one();
}

void DrainSlow() {
	if (onWorker)
		return;
	std::unique_lock<std::mutex> guard(lock);
	idle.wait(guard, [] { return !running; });
	// Only the CPU's thread may touch its events.
	if (!g_active || std::this_thread::get_id() != owner)
		return;
	g_active.store(false, std::memory_order_release);
	guard.unlock();

	for (const Later &e : raised) {
		if (e.what == What::SYNC)
			__GeTriggerSync((GPUSyncType)e.a, e.c, e.ticks);
		else
			__GeTriggerInterrupt(e.a, e.b, e.ticks);
	}
	raised.clear();
	for (const Later &e : putOff) {
		if (e.what == What::INVALIDATE)
			lists->InvalidateCache(e.b, e.c, (GPUInvalidationType)e.a);
		else
			lists->NotifyVideoCopy((u32)e.a, e.b, e.c);
	}
	putOff.clear();
}

int AdvanceSlow(u64 now) {
	if (onWorker || std::this_thread::get_id() != owner)
		return 0x7FFFFFFF;
	const u64 target = now + MIN_SLICE;
	bool done;
	if (g_progress.load(std::memory_order_acquire) >= target) {
		std::lock_guard<std::mutex> guard(lock);
		done = !running;
	} else {
		std::unique_lock<std::mutex> guard(lock);
		waitFor = target;
		idle.wait(guard, [&] { return !running || g_progress.load() >= target; });
		waitFor = 0;
		done = !running;
	}
	if (done) {
		Drain();
		return 0x7FFFFFFF;
	}
	const u64 ahead = g_progress.load(std::memory_order_acquire) - now;
	return ahead > MAX_SLICE ? MAX_SLICE : (int)ahead;
}

void Publish(u64 ticks) {
	if (!onWorker)
		return;
	g_progress.store(ticks);
	const u64 target = waitFor.load();
	if (target && ticks >= target) {
		std::lock_guard<std::mutex> guard(lock);
		idle.notify_all();
	}
}

void InvalidateCache(u32 addr, int size, int type) {
	// A "safe" one may read memory into a framebuffer, now.
	if (g_active && !onWorker && type != GPU_INVALIDATE_SAFE)
		putOff.push_back({What::INVALIDATE, type, addr, size, 0});
	else
		gpu->InvalidateCache(addr, size, (GPUInvalidationType)type);
}

void NotifyVideoCopy(u32 dest, u32 src, int size) {
	if (g_active && !onWorker)
		putOff.push_back({What::VIDEO_COPY, (int)dest, src, size, 0});
	else
		gpu->NotifyVideoCopy(dest, src, size);
}

bool DeferSync(int type, int id, u64 atTicks) {
	if (!onWorker)
		return false;
	raised.push_back({What::SYNC, type, 0, id, atTicks});
	return true;
}

bool DeferInterrupt(int listid, u32 pc, u64 atTicks) {
	if (!onWorker)
		return false;
	raised.push_back({What::INTERRUPT, listid, pc, 0, atTicks});
	return true;
}

}  // namespace GeThread

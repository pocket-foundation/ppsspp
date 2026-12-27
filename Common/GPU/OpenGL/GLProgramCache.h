#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#include "Common/File/Path.h"
#include "Common/GPU/OpenGL/GLCommon.h"

// The driver's finished programs, kept on disk per game.
//
// Some drivers need 20 to 50 ms to compile and link one program (PowerVR GE8300), so a new scene with a hundred
// of them stopped the game for seconds. The list of shader IDs in the shader cache doesn't help with that, it only
// moves the time. glProgramBinary takes a fraction of a millisecond.
//
// The file only ever grows at its end: a header with a hash of the driver's name and version, then entries with
// the hash of the program's sources and one of the data. Damaged or foreign files are started over. All but Open()
// is called on the render thread; a thread of its own writes.
class GLProgramCache {
public:
	~GLProgramCache();

	void Open(const Path &path);
	bool IsOpen() const { return open_; }

	// True if the program is linked now. If not, it can be used as if nothing had been tried.
	bool Load(uint64_t key, GLuint program);
	// To be called before linking a program that will be passed to Store().
	static void PrepareLink(GLuint program);
	void Store(uint64_t key, GLuint program);
	// Once per frame.
	void Tick();
	// The context goes away soon.
	void Finish();

private:
	struct Waiting { uint64_t key; GLuint program; double time; };

	void Take(const Waiting &w);
	struct Entry { size_t offset; uint32_t size; uint32_t format; };

	void Close();
	bool CheckDriver();
	void Append(uint64_t key, uint32_t format, const uint8_t *data, uint32_t size);
	void WriteLoop();

	Path path_;
	std::atomic<bool> open_{false};  // Opened by the emulation thread.
	bool driverChecked_ = false;
	bool usable_ = false;
	uint64_t fileDriver_ = 0;
	std::vector<uint8_t> data_;
	std::unordered_map<uint64_t, Entry> entries_;
	std::vector<Waiting> waiting_;

	std::thread writer_;
	std::mutex mutex_;
	std::condition_variable cond_;
	std::vector<uint8_t> pending_;  // What the file still lacks.
	bool startOver_ = false;
	bool quit_ = false;
};

#include <algorithm>
#include <chrono>
#include <cstring>
#include <string>

#include "Common/File/FileUtil.h"
#include "Common/GPU/OpenGL/GLFeatures.h"
#include "Common/GPU/OpenGL/GLProgramCache.h"
#include "Common/Log.h"
#include "Common/TimeUtil.h"
#include "ext/xxhash.h"

#ifndef GL_PROGRAM_BINARY_LENGTH
#define GL_PROGRAM_BINARY_LENGTH 0x8741
#endif
#ifndef GL_PROGRAM_BINARY_RETRIEVABLE_HINT
#define GL_PROGRAM_BINARY_RETRIEVABLE_HINT 0x8257
#endif
#ifndef GL_NUM_PROGRAM_BINARY_FORMATS
#define GL_NUM_PROGRAM_BINARY_FORMATS 0x87FE
#endif

static constexpr uint32_t FILE_MAGIC = 0x42504C47;  // GLPB
static constexpr uint32_t FILE_VERSION = 1;
// Seconds. Some drivers finish a program only when it is used, or later on a thread of their own, and what they hand
// out right after linking has to be finished again after loading.
static constexpr double TAKE_AFTER = 10.0;
static constexpr size_t MAX_FILE_SIZE = 24 * 1024 * 1024;

struct FileHeader {
	uint32_t magic;
	uint32_t version;
	uint64_t driver;
};

struct EntryHeader {
	uint64_t key;
	uint64_t check;
	uint32_t format;
	uint32_t size;
};

static uint64_t CheckSum(uint64_t key, const uint8_t *data, size_t size) {
	return XXH3_64bits_withSeed(data, size, key);
}

GLProgramCache::~GLProgramCache() {
	Close();
}

void GLProgramCache::Close() {
	if (writer_.joinable()) {
		{
			std::lock_guard<std::mutex> lock(mutex_);
			quit_ = true;
		}
		cond_.notify_one();
		writer_.join();
	}
	open_ = false;
	driverChecked_ = usable_ = startOver_ = quit_ = false;
	data_.clear();
	pending_.clear();
	entries_.clear();
	waiting_.clear();
	fileDriver_ = 0;
}

void GLProgramCache::Open(const Path &path) {
	if (open_ && path == path_)
		return;
	Close();
	path_ = path;
	FILE *f = File::OpenCFile(path, "rb");
	if (f) {
		uint64_t size = File::GetFileSize(f);
		if (size >= sizeof(FileHeader) && size <= MAX_FILE_SIZE) {
			data_.resize((size_t)size);
			if (fread(data_.data(), 1, data_.size(), f) != data_.size())
				data_.clear();
		}
		fclose(f);
	}
	size_t pos = sizeof(FileHeader);
	FileHeader header{};
	if (data_.size() >= sizeof(header))
		memcpy(&header, data_.data(), sizeof(header));
	if (header.magic == FILE_MAGIC && header.version == FILE_VERSION) {
		fileDriver_ = header.driver;
		EntryHeader entry;
		while (pos + sizeof(entry) <= data_.size()) {
			memcpy(&entry, &data_[pos], sizeof(entry));
			pos += sizeof(entry);
			if (entry.size > data_.size() - pos || entry.check != CheckSum(entry.key, &data_[pos], entry.size)) {
				// Cut off while writing, most likely. What follows can't be found, so start over.
				fileDriver_ = 0;
				break;
			}
			entries_[entry.key] = { pos, entry.size, entry.format };
			pos += entry.size;
		}
		if (pos != data_.size())
			fileDriver_ = 0;
	}
	INFO_LOG(Log::G3D, "%d programs in the program cache", (int)entries_.size());
	open_ = true;
}

bool GLProgramCache::CheckDriver() {
	if (driverChecked_)
		return usable_;
	driverChecked_ = true;
#if defined(USING_GLES2)
	GLint formats = 0;
	if (gl_extensions.GLES3 && glProgramBinary && glGetProgramBinary)
		glGetIntegerv(GL_NUM_PROGRAM_BINARY_FORMATS, &formats);
	usable_ = formats > 0;
#endif
	std::string name;
	for (GLenum e : { GL_VENDOR, GL_RENDERER, GL_VERSION, GL_SHADING_LANGUAGE_VERSION }) {
		const char *str = (const char *)glGetString(e);
		name += str ? str : "?";
		name += '\n';
	}
	uint64_t driver = XXH3_64bits(name.data(), name.size());
	if (driver != fileDriver_) {
		entries_.clear();
		data_.clear();
		fileDriver_ = driver;
		startOver_ = true;
	}
	return usable_;
}

bool GLProgramCache::Load(uint64_t key, GLuint program) {
	if (!open_ || !CheckDriver())
		return false;
#if defined(USING_GLES2)
	auto iter = entries_.find(key);
	if (iter == entries_.end())
		return false;
	const Entry entry = iter->second;
	glProgramBinary(program, entry.format, &data_[entry.offset], entry.size);
	GLint status = GL_FALSE;
	glGetProgramiv(program, GL_LINK_STATUS, &status);
	if (status == GL_TRUE)
		return true;
	// The driver doesn't want it anymore. The next Store() for the key wins.
	while (glGetError() != GL_NO_ERROR) {}
	entries_.erase(iter);
#endif
	return false;
}

void GLProgramCache::PrepareLink(GLuint program) {
#if defined(USING_GLES2)
	if (gl_extensions.GLES3 && glProgramParameteri)
		glProgramParameteri(program, GL_PROGRAM_BINARY_RETRIEVABLE_HINT, GL_TRUE);
#endif
}

void GLProgramCache::Store(uint64_t key, GLuint program) {
	if (!open_ || !CheckDriver())
		return;
	// The name may have belonged to a deleted one.
	waiting_.erase(std::remove_if(waiting_.begin(), waiting_.end(), [=](const Waiting &w) { return w.program == program; }), waiting_.end());
	waiting_.push_back({ key, program, time_now_d() });
}

void GLProgramCache::Tick() {
	if (waiting_.empty() || time_now_d() < waiting_.front().time + TAKE_AFTER)
		return;
	Take(waiting_.front());
	waiting_.erase(waiting_.begin());
}

void GLProgramCache::Finish() {
	for (const Waiting &w : waiting_)
		Take(w);
	waiting_.clear();
}

void GLProgramCache::Take(const Waiting &w) {
#if defined(USING_GLES2)
	if (!glIsProgram(w.program))
		return;
	GLint size = 0;
	glGetProgramiv(w.program, GL_PROGRAM_BINARY_LENGTH, &size);
	if (size <= 0 || data_.size() + size > MAX_FILE_SIZE)
		return;
	std::vector<uint8_t> binary(size);
	GLsizei length = 0;
	GLenum format = 0;
	glGetProgramBinary(w.program, size, &length, &format, binary.data());
	if (glGetError() != GL_NO_ERROR || length <= 0 || length > size)
		return;
	Append(w.key, format, binary.data(), (uint32_t)length);
#endif
}

void GLProgramCache::Append(uint64_t key, uint32_t format, const uint8_t *data, uint32_t size) {
	// Also kept here: the same program is created again after a reset or when the shaders are cleared.
	entries_[key] = { data_.size(), size, format };
	data_.insert(data_.end(), data, data + size);

	const EntryHeader entry{ key, CheckSum(key, data, size), format, size };
	{
		std::lock_guard<std::mutex> lock(mutex_);
		pending_.insert(pending_.end(), (const uint8_t *)&entry, (const uint8_t *)(&entry + 1));
		pending_.insert(pending_.end(), data, data + size);
	}
	if (!writer_.joinable())
		writer_ = std::thread([this] { WriteLoop(); });
	cond_.notify_one();
}

void GLProgramCache::WriteLoop() {
	std::unique_lock<std::mutex> lock(mutex_);
	while (true) {
		cond_.wait(lock, [this] { return quit_ || !pending_.empty(); });
		if (pending_.empty())
			return;
		// They come in groups. One write for a group is enough, and it shouldn't be in the way of the next.
		cond_.wait_for(lock, std::chrono::seconds(3), [this] { return quit_; });
		std::vector<uint8_t> data;
		data.swap(pending_);
		bool startOver = startOver_;
		startOver_ = false;
		lock.unlock();
		FILE *f = File::OpenCFile(path_, startOver ? "wb" : "ab");
		if (f) {
			const FileHeader header{ FILE_MAGIC, FILE_VERSION, fileDriver_ };
			if (startOver)
				fwrite(&header, sizeof(header), 1, f);
			fwrite(data.data(), data.size(), 1, f);
			fclose(f);
		}
		lock.lock();
	}
}

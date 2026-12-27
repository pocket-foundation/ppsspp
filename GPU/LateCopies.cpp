#include <algorithm>
#include <cstring>

#include "Core/MemMap.h"
#include "GPU/LateCopies.h"
#include "GPU/ge_constants.h"

namespace LateCopies {

int g_count;

struct Copy {
	u32 dst, src, size;  // dst is an offset in VRAM.
};
static constexpr int MAX_COPIES = 32;
static Copy copies[MAX_COPIES];

// All mirrors of VRAM show the same bytes.
static u32 Offset(u32 addr) {
	return addr & 0x001FFFFF;
}

static void Make(int i) {
	const Copy c = copies[i];
	memcpy(Memory::GetPointerWriteUnchecked(0x04000000 | c.dst), Memory::GetPointerUnchecked(c.src), c.size);
}

static void Remove(int i) {
	g_count--;
	memmove(&copies[i], &copies[i + 1], (g_count - i) * sizeof(Copy));
}

static void Append(const Copy &c) {
	if (g_count == MAX_COPIES) {
		Make(0);
		Remove(0);
	}
	copies[g_count++] = c;
}

void Add(u32 dst, u32 src, u32 size) {
	const u32 at = Offset(dst), end = at + size;
	// What it overwrites need not be copied any more. They don't overlap each other, so the order doesn't matter.
	for (int i = 0; i < g_count; ) {
		Copy &c = copies[i];
		const u32 cEnd = c.dst + c.size;
		if (at >= cEnd || c.dst >= end) {
			i++;
		} else if (at <= c.dst && end >= cEnd) {
			Remove(i);
		} else if (at <= c.dst) {
			c = {end, c.src + (end - c.dst), cEnd - end};
			i++;
		} else {
			const Copy tail = {end, c.src + (end - c.dst), cEnd - end};
			c.size = at - c.dst;
			if (end < cEnd) {
				Append(tail);
				break;  // Nothing else can overlap.
			}
			i++;
		}
	}
	Append({at, src, size});
}

const u8 *Read(u32 addr, u32 size, u32 *room) {
	u32 next = 0xFFFFFFFF;
	if (Waiting(addr)) {
		const u32 at = Offset(addr);
		for (int i = 0; i < g_count; i++) {
			const Copy &c = copies[i];
			if (at >= c.dst && at + size <= c.dst + c.size) {
				if (room)
					*room = c.dst + c.size - at;
				return Memory::GetPointerUnchecked(c.src + (at - c.dst));
			}
		}
		FinishSlow(addr, size);
		for (int i = 0; i < g_count; i++) {
			if (copies[i].dst >= at)
				next = std::min(next, copies[i].dst - at);
		}
	}
	if (room)
		*room = next;
	return Memory::GetPointerOrException(addr);
}

void FinishSlow(u32 addr, u32 size) {
	const u32 at = Offset(addr);
	for (int i = 0; i < g_count; ) {
		const Copy &c = copies[i];
		if (at < c.dst + c.size && c.dst < at + size) {
			Make(i);
			Remove(i);
		} else {
			i++;
		}
	}
}

void FinishListSlow(u32 addr) {
	const u32 *vram = (const u32 *)Memory::GetPointerUnchecked(0x04000000);
	u32 at = Offset(addr) & ~3;
	while (at < 0x00200000) {
		u32 next = 0x00200000;
		for (int i = 0; i < g_count; ) {
			const Copy &c = copies[i];
			if (at >= c.dst && at < c.dst + c.size) {
				Make(i);
				Remove(i);
			} else {
				if (c.dst > at)
					next = std::min(next, c.dst);
				i++;
			}
		}
		for (; at < next; at += 4) {
			const u32 cmd = vram[at / 4] >> 24;
			if (cmd == GE_CMD_RET || cmd == GE_CMD_JUMP || cmd == GE_CMD_END)
				return;
		}
	}
}

void FinishAllSlow() {
	for (int i = 0; i < g_count; i++)
		Make(i);
	g_count = 0;
}

}  // namespace LateCopies

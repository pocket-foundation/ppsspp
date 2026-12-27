// Copies from RAM to VRAM that a display list asked for and that nothing has read yet.
//
// Some games keep their vertices and textures in RAM and copy each into the same piece of VRAM right before drawing
// with it, megabytes per frame. That empties the CPU's caches, for every thread. So the copy waits: vertices,
// indices, textures and palettes are read from where they come from, and what the next copy overwrites is never
// made. Whatever else reads or writes VRAM makes the copies first, and none is left when a list ends, stalls or
// raises an interrupt, so the game can't tell.
//
// Used by whoever runs the lists, one thread at a time.

#pragma once

#include "Common/CommonTypes.h"
#include "Core/MemMap.h"

namespace LateCopies {

extern int g_count;

void Add(u32 dst, u32 src, u32 size);
// Where to read size bytes from addr. room: how many there are in one piece.
const u8 *Read(u32 addr, u32 size, u32 *room = nullptr);
void FinishAllSlow();
void FinishSlow(u32 addr, u32 size);
void FinishListSlow(u32 addr);

// Whether it matters for that address at all.
inline bool Waiting(u32 addr) {
	return g_count && Memory::IsVRAMAddress(addr);
}
inline void FinishAll() {
	if (g_count)
		FinishAllSlow();
}
// Before size bytes at addr are read directly.
inline void FinishRead(u32 addr, u32 size) {
	if (Waiting(addr))
		FinishSlow(addr, size);
}
// Before a display list goes on at addr: up to its end or its next jump.
inline void FinishList(u32 addr) {
	if (Waiting(addr))
		FinishListSlow(addr);
}
// Before they are written. RAM is where the waiting ones come from, and not worth sorting out.
inline void FinishWrite(u32 addr, u32 size) {
	if (g_count) {
		if (Memory::IsVRAMAddress(addr))
			FinishSlow(addr, size);
		else
			FinishAllSlow();
	}
}

inline void FinishForDraw(u32 vertices, u32 indices) {
	FinishRead(vertices, 0x100000);
	FinishRead(indices, 0x20000);
}

// Makes all of them when it goes out of scope.
struct Scope {
	~Scope() { FinishAll(); }
};

}  // namespace LateCopies

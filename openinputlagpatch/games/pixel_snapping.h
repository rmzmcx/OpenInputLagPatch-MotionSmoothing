#pragma once

#include <stddef.h>
#include <stdint.h>

// A bullet manager owns a fixed pool of bullet objects, and each object embeds
// the animation VMs that are submitted through the sprite draw function. A VM
// therefore falls inside the manager's pool exactly when it belongs to a
// bullet; the other sprites live outside it.
static inline bool pixel_snapping_vm_in_pool(const void* vm, const void* manager,
                                             size_t offset, size_t stride, size_t count) {
	if (vm == nullptr || manager == nullptr)
		return false;

	const uintptr_t address = (uintptr_t)vm;
	const uintptr_t pool = (uintptr_t)manager + offset;
	return address >= pool && address < pool + stride * count;
}

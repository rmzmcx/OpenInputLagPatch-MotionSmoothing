#pragma once

#include <Windows.h>
#include <stdint.h>
#include <string.h>

namespace FullRedraw {
	struct SnapshotRegion {
		uintptr_t rva;
		size_t size;
	};

	// Each buffer belongs to one region table, fixed after game version selection.
	struct RegionSnapshot {
		uint8_t* data = nullptr;
		size_t size = 0;

		template<size_t N>
		bool Save(uintptr_t base, const SnapshotRegion (&regions)[N]) {
			if (!data) {
				size = 0;
				for (const auto& region : regions)
					size += region.size;
				data = (uint8_t*)VirtualAlloc(nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
				if (!data)
					return false;
			}
			uint8_t* dst = data;
			for (const auto& region : regions) {
				memcpy(dst, (const void*)(base + region.rva), region.size);
				dst += region.size;
			}
			return true;
		}

		template<size_t N>
		void Restore(uintptr_t base, const SnapshotRegion (&regions)[N]) const {
			const uint8_t* src = data;
			for (const auto& region : regions) {
				memcpy((void*)(base + region.rva), src, region.size);
				src += region.size;
			}
		}
	};
}

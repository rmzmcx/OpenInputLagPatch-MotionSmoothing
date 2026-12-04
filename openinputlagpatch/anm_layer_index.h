#pragma once

#include <stddef.h>

// A small intrusive index from a layer number to the sprites on that layer.
//
// The games keep the order of the sprites inside a layer in the order they appear in the world
// and UI lists, so the index appends instead of prepending. The link is stored in a field of the
// sprite that the game itself uses for its per-layer lists (or leaves unused after the render
// pipeline rework), which keeps this allocation-free.
class AnmLayerIndex {
public:
	static const unsigned int kMaxLayers = 128;

	void Clear() {
		for (unsigned int i = 0; i < kMaxLayers; ++i) {
			heads_[i] = nullptr;
			tails_[i] = nullptr;
			counts_[i] = 0;
		}
		total_ = 0;
	}

	void Append(unsigned int layer, void* sprite, size_t next_offset) {
		if (sprite == nullptr || layer >= kMaxLayers)
			return;

		void** next = (void**)((char*)sprite + next_offset);
		*next = nullptr;
		if (tails_[layer] != nullptr)
			*(void**)((char*)tails_[layer] + next_offset) = sprite;
		else
			heads_[layer] = sprite;
		tails_[layer] = sprite;
		++counts_[layer];
		++total_;
	}

	void* Head(unsigned int layer) const {
		return layer < kMaxLayers ? heads_[layer] : nullptr;
	}

	void* Next(void* sprite, size_t next_offset) const {
		return sprite != nullptr ? *(void**)((char*)sprite + next_offset) : nullptr;
	}

	unsigned int Count(unsigned int layer) const {
		return layer < kMaxLayers ? counts_[layer] : 0;
	}

	unsigned int Total() const {
		return total_;
	}

private:
	void* heads_[kMaxLayers];
	void* tails_[kMaxLayers];
	unsigned int counts_[kMaxLayers];
	unsigned int total_;
};

// The same layer partition, but without writing a link into the sprites. Some builds treat the
// per-sprite fields that look unused as an invariant in their destructor, so the draw index has to
// live outside the AnmVm. Counting sort keeps the order of the world/UI lists and leaves one
// contiguous range per layer for the draw callbacks.
class AnmLayerSortedIndex {
public:
	static const unsigned int kMaxLayers = 128;
	static const unsigned int kMaxEntries = 65536;

	void Clear() {
		for (unsigned int i = 0; i < kMaxLayers; ++i) {
			counts_[i] = 0;
			starts_[i] = 0;
			cursors_[i] = 0;
		}
		starts_[kMaxLayers] = 0;
		total_ = 0;
	}

	void Count(unsigned int layer) {
		if (layer < kMaxLayers)
			++counts_[layer];
	}

	void Prepare() {
		unsigned int running = 0;
		for (unsigned int i = 0; i < kMaxLayers; ++i) {
			starts_[i] = running;
			running += counts_[i];
			if (running > kMaxEntries)
				running = kMaxEntries;
			cursors_[i] = starts_[i];
		}
		starts_[kMaxLayers] = running;
		total_ = running;
	}

	void Add(unsigned int layer, void* sprite) {
		if (layer >= kMaxLayers || sprite == nullptr)
			return;
		unsigned int& cursor = cursors_[layer];
		if (cursor < starts_[layer + 1] && cursor < kMaxEntries)
			entries_[cursor++] = sprite;
	}

	unsigned int Begin(unsigned int layer) const {
		return layer < kMaxLayers ? starts_[layer] : 0;
	}

	unsigned int End(unsigned int layer) const {
		return layer < kMaxLayers ? starts_[layer + 1] : 0;
	}

	unsigned int LayerCount(unsigned int layer) const {
		return End(layer) - Begin(layer);
	}

	void* At(unsigned int index) const {
		return index < total_ ? entries_[index] : nullptr;
	}

	unsigned int Total() const {
		return total_;
	}

private:
	unsigned int counts_[kMaxLayers];
	unsigned int starts_[kMaxLayers + 1];
	unsigned int cursors_[kMaxLayers];
	unsigned int total_;
	void* entries_[kMaxEntries];
};

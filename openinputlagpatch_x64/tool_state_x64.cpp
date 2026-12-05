#include <Windows.h>
#include <TlHelp32.h>
#include <stdio.h>
#include <vector>
#include "tool_state_x64.h"

namespace {
HMODULE tool_module;
volatile LONG* frame_state;
bool search_started;
bool search_done;
unsigned int search_delay = 30;
unsigned int search_samples;
std::vector<volatile LONG*> candidates;

bool contains_ci(const wchar_t* haystack, const wchar_t* needle) {
	for (size_t start = 0; haystack[start] != L'\0'; ++start) {
		size_t i = 0;
		for (; needle[i] != L'\0'; ++i) {
			wchar_t a = haystack[start + i];
			wchar_t b = needle[i];
			if (a == L'\0')
				return false;
			if (a >= L'A' && a <= L'Z')
				a = (wchar_t)(a - L'A' + L'a');
			if (b >= L'A' && b <= L'Z')
				b = (wchar_t)(b - L'A' + L'a');
			if (a != b)
				break;
		}
		if (needle[i] == L'\0')
			return true;
	}
	return false;
}

HMODULE find_tool_module() {
	HANDLE snapshot = CreateToolhelp32Snapshot(
		TH32CS_SNAPMODULE, GetCurrentProcessId());
	if (snapshot == INVALID_HANDLE_VALUE)
		return nullptr;

	HMODULE result = nullptr;
	MODULEENTRY32W entry = {};
	entry.dwSize = sizeof(entry);
	if (Module32FirstW(snapshot, &entry)) {
		do {
			if (contains_ci(entry.szModule, L"thprac")) {
				result = entry.hModule;
				break;
			}
		} while (Module32NextW(snapshot, &entry));
	}
	CloseHandle(snapshot);
	return result;
}

struct DataRegion {
	uint8_t* start;
	size_t size;
};

bool collect_data_regions(std::vector<DataRegion>& regions) {
	if (tool_module == nullptr)
		return false;
	const uint8_t* base = (const uint8_t*)tool_module;
	const IMAGE_DOS_HEADER* dos = (const IMAGE_DOS_HEADER*)base;
	if (dos->e_magic != IMAGE_DOS_SIGNATURE)
		return false;
	const IMAGE_NT_HEADERS64* nt =
		(const IMAGE_NT_HEADERS64*)(base + dos->e_lfanew);
	if (nt->Signature != IMAGE_NT_SIGNATURE ||
		nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
		return false;
	}

	const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
	for (unsigned int i = 0; i < nt->FileHeader.NumberOfSections;
		++i, ++section) {
		if (!(section->Characteristics & IMAGE_SCN_MEM_WRITE))
			continue;
		const size_t size = section->Misc.VirtualSize != 0
			? section->Misc.VirtualSize
			: section->SizeOfRawData;
		if (size != 0)
			regions.push_back({ (uint8_t*)base + section->VirtualAddress, size });
	}
	return !regions.empty();
}

void filter_candidates(LONG wanted) {
	size_t kept = 0;
	for (volatile LONG* value : candidates) {
		if (*value == wanted)
			candidates[kept++] = value;
	}
	candidates.resize(kept);
}

void start_search() {
	search_started = true;
	candidates.clear();
	std::vector<DataRegion> regions;
	if (!collect_data_regions(regions)) {
		search_done = true;
		printf("TH06NC: thprac data sections unavailable, UI replay disabled\n");
		return;
	}

	constexpr size_t kCandidateLimit = 50000;
	bool truncated = false;
	for (const DataRegion& region : regions) {
		for (size_t offset = 0; offset + sizeof(LONG) <= region.size;
			offset += sizeof(LONG)) {
			volatile LONG* value =
				(volatile LONG*)(region.start + offset);
			if (*value != 2)
				continue;
			if (candidates.size() >= kCandidateLimit) {
				truncated = true;
				continue;
			}
			candidates.push_back(value);
		}
	}
	printf("TH06NC: searching thprac UI state, %llu candidates%s\n",
		(unsigned long long)candidates.size(),
		truncated ? " (truncated)" : "");
	if (candidates.empty()) {
		search_started = false;
		search_delay = 60;
		printf("TH06NC: thprac UI state not ready, retrying\n");
	}
}
}

HMODULE ToolStateX64::Module() {
	if (tool_module != nullptr)
		return tool_module;
	tool_module = GetModuleHandleW(L"thprac64.dll");
	if (tool_module == nullptr)
		tool_module = GetModuleHandleW(L"thprac.dll");
	if (tool_module != nullptr)
		return tool_module;

	static DWORD next_scan;
	const DWORD now = GetTickCount();
	if (next_scan == 0 || (int)(now - next_scan) >= 0) {
		tool_module = find_tool_module();
		next_scan = now + 1000;
	}
	return tool_module;
}

void ToolStateX64::BeginFrame(bool tool_active) {
	if (!tool_active || frame_state != nullptr || search_done ||
		Module() == nullptr) {
		return;
	}

	if (!search_started) {
		if (search_delay > 0) {
			--search_delay;
			return;
		}
		start_search();
	} else {
		filter_candidates(2);
	}
}

void ToolStateX64::EndFrame(bool tool_active) {
	if (!tool_active || !search_started || search_done ||
		frame_state != nullptr) {
		return;
	}

	filter_candidates(0);
	if (++search_samples < 3)
		return;

	search_done = true;
	if (candidates.size() == 1) {
		frame_state = candidates[0];
		printf("TH06NC: thprac UI state found by behavior, UI replay enabled\n");
	} else {
		printf("TH06NC: %llu thprac UI state candidates remain, UI replay disabled\n",
			(unsigned long long)candidates.size());
	}
}

void ToolStateX64::ReadyToDraw() {
	if (frame_state != nullptr && *frame_state == 0)
		InterlockedExchange(frame_state, 2);
}

bool ToolStateX64::HasState() {
	return frame_state != nullptr;
}

void ToolStateX64::UseState(volatile LONG* state) {
	frame_state = state;
	search_done = state != nullptr;
}

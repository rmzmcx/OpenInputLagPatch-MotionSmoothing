#include <Windows.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <shlwapi.h>
#include <tlhelp32.h>
#include "common.h"
#include "config.h"
#include "d3d11_hook.h"
#ifdef OILP_UI_TEXT_EDITOR
#include "editor_input_x64.h"
#endif
#include "imgui_overlay_x64.h"
#include "limiter.h"
#include "patch_util.h"
#include "x64_overlay.h"
#include "x64_games.h"
#include "frame_interpolation_method_A/full_redraw.h"

namespace {
volatile LONG crash_log_written;
typedef HWND(WINAPI* CreateWindowExA_t)(
	DWORD, LPCSTR, LPCSTR, DWORD, int, int, int, int,
	HWND, HMENU, HINSTANCE, LPVOID);
typedef HWND(WINAPI* CreateWindowExW_t)(
	DWORD, LPCWSTR, LPCWSTR, DWORD, int, int, int, int,
	HWND, HMENU, HINSTANCE, LPVOID);
typedef FARPROC(WINAPI* GetProcAddress_t)(HMODULE, LPCSTR);

CreateWindowExA_t create_window_ex_a_original;
CreateWindowExW_t create_window_ex_w_original;
GetProcAddress_t get_proc_address_original;

typedef void(WINAPI* ExitProcess_t)(UINT);
ExitProcess_t exit_process_original;
typedef BOOL(WINAPI* FreeLibrary_t)(HMODULE);
FreeLibrary_t free_library_original;

void WINAPI exit_process_hook(UINT exit_code) {
	d3d11_begin_shutdown();
	if (d3d11_modules_loaded()) {
		X64Imgui::Shutdown();
		x64_overlay_destroy();
		d3d11_shutdown();
	}
	exit_process_original(exit_code);
}

void install_exit_process_hook() {
	exit_process_original = (ExitProcess_t)iat_hook(nullptr,
		"kernel32.dll", "ExitProcess", (void*)&exit_process_hook);
	if (exit_process_original == nullptr)
		printf("OpenInputLagPatch x64: ExitProcess import was not hooked\n");
}

BOOL WINAPI free_library_hook(HMODULE module) {
	const HMODULE d3d11 = GetModuleHandleW(L"d3d11.dll");
	const HMODULE dxgi = GetModuleHandleW(L"dxgi.dll");
	if (module != nullptr && (module == d3d11 || module == dxgi) &&
		!d3d11_is_shutting_down()) {
		d3d11_begin_shutdown();
		if (d3d11_modules_loaded()) {
			X64Imgui::Shutdown();
			x64_overlay_destroy();
			d3d11_shutdown();
		}
	}
	return free_library_original(module);
}

void install_free_library_hook() {
	free_library_original = (FreeLibrary_t)iat_hook(nullptr,
		"kernel32.dll", "FreeLibrary", (void*)&free_library_hook);
	if (free_library_original == nullptr)
		printf("OpenInputLagPatch x64: FreeLibrary import was not hooked\n");
}

HWND WINAPI create_window_ex_a_hook(
	DWORD ex_style, LPCSTR class_name, LPCSTR window_name, DWORD style,
	int x, int y, int width, int height, HWND parent, HMENU menu,
	HINSTANCE instance, LPVOID parameter) {
	show_queued_ui_messages();
	return create_window_ex_a_original(ex_style, class_name, window_name,
		style, x, y, width, height, parent, menu, instance, parameter);
}

HWND WINAPI create_window_ex_w_hook(
	DWORD ex_style, LPCWSTR class_name, LPCWSTR window_name, DWORD style,
	int x, int y, int width, int height, HWND parent, HMENU menu,
	HINSTANCE instance, LPVOID parameter) {
	show_queued_ui_messages();
	return create_window_ex_w_original(ex_style, class_name, window_name,
		style, x, y, width, height, parent, menu, instance, parameter);
}

FARPROC WINAPI get_proc_address_hook(HMODULE module, LPCSTR name) {
	FARPROC result = get_proc_address_original(module, name);
	if (result == nullptr || name == nullptr)
		return result;
	if (_stricmp(name, "CreateWindowExA") == 0 &&
		create_window_ex_a_original != nullptr) {
		return (FARPROC)&create_window_ex_a_hook;
	}
	if (_stricmp(name, "CreateWindowExW") == 0 &&
		create_window_ex_w_original != nullptr) {
		return (FARPROC)&create_window_ex_w_hook;
	}
	return result;
}

void install_startup_message_hook() {
	HMODULE user32 = GetModuleHandleW(L"user32.dll");
	create_window_ex_a_original =
		(CreateWindowExA_t)GetProcAddress(user32, "CreateWindowExA");
	create_window_ex_w_original =
		(CreateWindowExW_t)GetProcAddress(user32, "CreateWindowExW");
	get_proc_address_original = (GetProcAddress_t)iat_hook(
		nullptr, "kernel32.dll", "GetProcAddress",
		(void*)&get_proc_address_hook);
	if (create_window_ex_a_original == nullptr ||
		create_window_ex_w_original == nullptr ||
		get_proc_address_original == nullptr) {
		printf("OpenInputLagPatch x64: startup message hook unavailable\n");
	}
}

bool is_fatal_exception(DWORD code) {
	switch (code) {
	case EXCEPTION_ACCESS_VIOLATION:
	case EXCEPTION_ILLEGAL_INSTRUCTION:
	case EXCEPTION_PRIV_INSTRUCTION:
	case EXCEPTION_INT_DIVIDE_BY_ZERO:
	case EXCEPTION_IN_PAGE_ERROR:
	case EXCEPTION_STACK_OVERFLOW:
		return true;
	default:
		return false;
	}
}

void log_memory_region(FILE* file, const char* label, const void* address) {
	MEMORY_BASIC_INFORMATION info = {};
	if (VirtualQuery(address, &info, sizeof(info)) == 0) {
		fprintf(file, "%s region %p: VirtualQuery failed, error %lu\n",
			label, address, GetLastError());
		return;
	}
	fprintf(file,
		"%s region %p: base=%p allocation=%p size=0x%llx state=0x%lx "
		"protect=0x%lx type=0x%lx\n",
		label, address, info.BaseAddress, info.AllocationBase,
		(unsigned long long)info.RegionSize, info.State, info.Protect,
		info.Type);
}

void log_code_bytes(FILE* file, const void* address) {
	MEMORY_BASIC_INFORMATION info = {};
	if (VirtualQuery(address, &info, sizeof(info)) == 0 ||
		info.State != MEM_COMMIT ||
		(info.Protect & (PAGE_NOACCESS | PAGE_EXECUTE)) == PAGE_NOACCESS) {
		return;
	}

	const size_t before = 16;
	const size_t after = 48;
	const uintptr_t start = (uintptr_t)address - before;
	BYTE bytes[before + after] = {};
	SIZE_T read = 0;
	if (!ReadProcessMemory(GetCurrentProcess(), (LPCVOID)start, bytes,
		sizeof(bytes), &read))
		return;

	fprintf(file, "code bytes around %p (start %p, read %llu):\n", address,
		(void*)start, (unsigned long long)read);
	for (SIZE_T row = 0; row < read; row += 16) {
		fprintf(file, "  %p:", (void*)(start + row));
		const SIZE_T end = read < row + 16 ? read : row + 16;
		for (SIZE_T i = row; i < end; ++i)
			fprintf(file, " %02x", bytes[i]);
		fprintf(file, "\n");
	}
}

// Records the first fatal exception before Windows Error Reporting tears the
// process down. This is a vectored handler because the fault can happen in
// another module (for example, a D3D11 DLL during shutdown).
LONG WINAPI oilp_crash_handler(EXCEPTION_POINTERS* exception_info) {
	if (exception_info == nullptr ||
		exception_info->ExceptionRecord == nullptr ||
		!is_fatal_exception(exception_info->ExceptionRecord->ExceptionCode) ||
		InterlockedCompareExchange(&crash_log_written, 1, 0) != 0) {
		return EXCEPTION_CONTINUE_SEARCH;
	}

	wchar_t path[MAX_PATH] = {};
	if (GetModuleFileNameW(nullptr, path, _countof(path)) != 0) {
		PathRemoveFileSpecW(path);
		PathAppendW(path, L"oilp_crash.txt");
	}

	FILE* file = nullptr;
	if (path[0] == L'\0' || _wfopen_s(&file, path, L"w") != 0 ||
		file == nullptr)
		return EXCEPTION_CONTINUE_SEARCH;

	const EXCEPTION_RECORD* record = exception_info->ExceptionRecord;
	fprintf(file, "OpenInputLagPatch x64 fatal exception\n");
	fprintf(file, "process id: %lu\n", GetCurrentProcessId());
	fprintf(file, "graphics modules: d3d11 %d, dxgi %d\n",
		GetModuleHandleW(L"d3d11.dll") != nullptr ? 1 : 0,
		GetModuleHandleW(L"dxgi.dll") != nullptr ? 1 : 0);
	fprintf(file, "code: 0x%08lx\n", record->ExceptionCode);
	fprintf(file, "address: 0x%p\n", record->ExceptionAddress);
	fprintf(file, "flags: 0x%08lx\n", record->ExceptionFlags);
	fprintf(file, "parameters: %lu\n", record->NumberParameters);
	for (DWORD i = 0; i < record->NumberParameters &&
		i < EXCEPTION_MAXIMUM_PARAMETERS; ++i) {
		fprintf(file, "  [%lu] 0x%p\n", i,
			(void*)record->ExceptionInformation[i]);
	}
	if (record->ExceptionCode == EXCEPTION_ACCESS_VIOLATION &&
		record->NumberParameters >= 2) {
		const char* operation = "unknown";
		if (record->ExceptionInformation[0] == 0)
			operation = "read";
		else if (record->ExceptionInformation[0] == 1)
			operation = "write";
		else if (record->ExceptionInformation[0] == 8)
			operation = "execute";
		fprintf(file, "access violation: %s at 0x%p\n", operation,
			(void*)record->ExceptionInformation[1]);
	}

	const CONTEXT* context = exception_info->ContextRecord;
	if (context != nullptr) {
		fprintf(file,
			"registers: rip=0x%llx rsp=0x%llx rbp=0x%llx "
			"rax=0x%llx rbx=0x%llx rcx=0x%llx rdx=0x%llx "
			"rsi=0x%llx rdi=0x%llx r8=0x%llx r9=0x%llx "
			"r10=0x%llx r11=0x%llx r12=0x%llx r13=0x%llx "
			"r14=0x%llx r15=0x%llx\n",
			(unsigned long long)context->Rip,
			(unsigned long long)context->Rsp,
			(unsigned long long)context->Rbp,
			(unsigned long long)context->Rax,
			(unsigned long long)context->Rbx,
			(unsigned long long)context->Rcx,
			(unsigned long long)context->Rdx,
			(unsigned long long)context->Rsi,
			(unsigned long long)context->Rdi,
			(unsigned long long)context->R8,
			(unsigned long long)context->R9,
			(unsigned long long)context->R10,
			(unsigned long long)context->R11,
			(unsigned long long)context->R12,
			(unsigned long long)context->R13,
			(unsigned long long)context->R14,
			(unsigned long long)context->R15);
	}

	log_memory_region(file, "exception", record->ExceptionAddress);
	if (record->ExceptionCode == EXCEPTION_ACCESS_VIOLATION &&
		record->NumberParameters >= 2) {
		log_memory_region(file, "target",
			(const void*)record->ExceptionInformation[1]);
	}
	log_code_bytes(file, record->ExceptionAddress);

	fprintf(file, "modules:\n");
	fprintf(file,
		"d3d11 state: tracked swap chain %d, windowed %d, "
		"FLIP_DISCARD %d, tearing %d, shutting down %d\n",
		d3d11_swapchain_is_tracked() ? 1 : 0,
		d3d11_swapchain_is_windowed() ? 1 : 0,
		d3d11_swapchain_is_flip_discard() ? 1 : 0,
		d3d11_swapchain_allows_tearing() ? 1 : 0,
		d3d11_is_shutting_down() ? 1 : 0);
	d3d11_write_diagnostics(file);
	HANDLE snapshot = CreateToolhelp32Snapshot(
		TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, GetCurrentProcessId());
	if (snapshot != INVALID_HANDLE_VALUE) {
		MODULEENTRY32W module = {};
		module.dwSize = sizeof(module);
		if (Module32FirstW(snapshot, &module)) {
			do {
				fprintf(file, "  %p-%p %ls\n", module.modBaseAddr,
					module.modBaseAddr + module.modBaseSize,
					module.szModule);
			} while (Module32NextW(snapshot, &module));
		}
		CloseHandle(snapshot);
	} else {
		fprintf(file, "  module snapshot failed: %lu\n", GetLastError());
	}

	fclose(file);
	printf("OpenInputLagPatch x64 wrote oilp_crash.txt\n");
	return EXCEPTION_CONTINUE_SEARCH;
}

void create_console() {
	AllocConsole();
	FILE* stream = nullptr;
	freopen_s(&stream, "CONOUT$", "w", stdout);
	SetConsoleTitleW(L"OpenInputLagPatch x64");
}

void patcher_main() {
	AddVectoredExceptionHandler(1, oilp_crash_handler);
	install_exit_process_hook();
	install_free_library_hook();
	install_startup_message_hook();
	if (!Config::Load()) {
		queue_ui_message(UiMessage_GamePathUnavailable, MB_ICONERROR, true);
		return;
	}
	if (Config::DebugConsole)
		create_console();
#ifdef OILP_UI_TEXT_EDITOR
	EditorInput::Install();
#endif

	const X64GameDetection detection = detect_current_game();
	if (detection.game == X64Game::Unknown) {
		queue_ui_message(UiMessage_UnsupportedGame, MB_ICONERROR, false);
		return;
	}
	if (!detection.hash_matched) {
		queue_ui_message(UiMessage_NonOriginalGame,
			MB_OK | MB_ICONWARNING, false,
			game_name(detection.game));
	}

	printf("Detected %ls\n", game_name(detection.game));
	Limiter::Initialize(game_replay_callback(detection.game));
	X64GamePatchFunction patch = game_patch_function(detection.game);
	if (patch == nullptr) {
		queue_ui_message(UiMessage_MissingPatchFunction, MB_ICONERROR, true);
		return;
	}
	FullRedraw::Select(detection.game);
	patch();
}
}

BOOL APIENTRY DllMain(HMODULE, DWORD reason, LPVOID) {
	switch (reason) {
	case DLL_PROCESS_ATTACH:
		patcher_main();
		break;
	case DLL_PROCESS_DETACH:
		if (d3d11_modules_loaded() && !d3d11_is_shutting_down()) {
			d3d11_begin_shutdown();
			X64Imgui::Shutdown();
			x64_overlay_destroy();
			d3d11_shutdown();
		}
		break;
	}
	return TRUE;
}

#include "update_checker.h"
#include <Windows.h>
#include <Shlwapi.h>
#include <winhttp.h>
#include <atomic>
#include <cstdio>
#include <ctime>
#include <memory>
#include <string>

#pragma comment(lib, "winhttp.lib")

namespace {
	// One worker publishes immutable strings. Neither the cache nor WinHTTP touches ImGui.
	const char* current_version;
	std::atomic<const char*> available{ nullptr };
	char cached[64] = {};
	char fetched[64] = {};

	bool ValidTag(const std::string& tag) {
		if (tag.size() < 2 || tag.size() >= sizeof(fetched) || (tag[0] != 'v' && tag[0] != 'V'))
			return false;
		bool digit = false;
		for (size_t i = 1; i < tag.size(); ++i) {
			if (tag[i] >= '0' && tag[i] <= '9')
				digit = true;
			else if (tag[i] == '.' && digit)
				digit = false;
			else
				return false;
		}
		return digit;
	}

	// Compare decimal components without integer overflow. Missing components count as zero.
	bool Newer(const char* remote, const char* local) {
		++remote;
		++local;
		while (*remote || *local) {
			while (*remote == '0') ++remote;
			while (*local == '0') ++local;
			const size_t a = strcspn(remote, ".");
			const size_t b = strcspn(local, ".");
			if (a != b)
				return a > b;
			const int order = strncmp(remote, local, a);
			if (order)
				return order > 0;
			remote += a;
			local += b;
			if (*remote) ++remote;
			if (*local) ++local;
		}
		return false;
	}

	void Publish(char* tag, const char* source) {
		tag[0] = 'v';
		const bool newer = Newer(tag, current_version);
		available.store(newer ? tag : nullptr);
		printf("[OILP] Update check (%s): installed %s, latest %s, %s\n",
			source, current_version, tag, newer ? "update available" : "up to date");
	}

	// Only accept the top-level tag_name. Skip escaped strings and nested release assets.
	std::string ReleaseTag(const std::string& json) {
		const char* space = " \t\r\n";
		size_t pos = json.find_first_not_of(space);
		if (pos == std::string::npos || json[pos] != '{')
			return {};
		int depth = 1;
		while (++pos < json.size() && depth) {
			const char c = json[pos];
			if (c == '{' || c == '[')
				++depth;
			else if (c == '}' || c == ']')
				--depth;
			else if (c == '"') {
				const size_t start = pos;
				while (++pos < json.size() && json[pos] != '"') {
					if (json[pos] == '\\') ++pos;
				}
				if (depth != 1 || json.compare(start, pos - start + 1, "\"tag_name\"") != 0)
					continue;
				size_t colon = json.find_first_not_of(space, pos + 1);
				if (colon == std::string::npos || json[colon] != ':')
					continue;
				size_t value = json.find_first_not_of(space, colon + 1);
				if (value == std::string::npos || json[value] != '"')
					return {};
				const size_t end = json.find('"', value + 1);
				if (end == std::string::npos)
					return {};
				return json.substr(value + 1, end - value - 1);
			}
		}
		return {};
	}

	using InternetHandle = std::unique_ptr<void, decltype(&WinHttpCloseHandle)>;

	bool HttpError() {
		printf("[OILP] GitHub update check failed (WinHTTP %lu)\n", GetLastError());
		return false;
	}

	bool FetchRelease() {
		InternetHandle session(WinHttpOpen(L"OpenInputLagPatch-MotionSmoothing",
			WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, nullptr, nullptr, 0), WinHttpCloseHandle);
		if (!session || !WinHttpSetTimeouts(session.get(), 3000, 3000, 3000, 5000))
			return HttpError();
		InternetHandle server(WinHttpConnect(session.get(), L"api.github.com",
			INTERNET_DEFAULT_HTTPS_PORT, 0), WinHttpCloseHandle);
		if (!server)
			return HttpError();
		InternetHandle request(WinHttpOpenRequest(server.get(), L"GET",
			L"/repos/rmzmcx/OpenInputLagPatch-MotionSmoothing/releases/latest",
			nullptr, nullptr, nullptr, WINHTTP_FLAG_SECURE), WinHttpCloseHandle);
		DWORD disabled = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES;
		if (!request || !WinHttpSetOption(request.get(), WINHTTP_OPTION_DISABLE_FEATURE,
				&disabled, sizeof(disabled)) ||
			!WinHttpSendRequest(request.get(), L"Accept: application/vnd.github+json\r\n",
				-1L, nullptr, 0, 0, 0) || !WinHttpReceiveResponse(request.get(), nullptr))
			return HttpError();

		DWORD status = 0, size = sizeof(status);
		if (!WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
				nullptr, &status, &size, nullptr))
			return HttpError();
		if (status != HTTP_STATUS_OK) {
			printf("[OILP] GitHub update check failed (HTTP %lu)\n", status);
			return false;
		}

		std::string body;
		char buffer[8192];
		DWORD count = 0;
		do {
			if (!WinHttpReadData(request.get(), buffer, sizeof(buffer), &count))
				return HttpError();
			if (body.size() + count > 1024 * 1024) {
				printf("[OILP] GitHub release response too large\n");
				return false;
			}
			body.append(buffer, count);
		} while (count);
		const std::string tag = ReleaseTag(body);
		if (!ValidTag(tag)) {
			printf("[OILP] GitHub release has no supported version tag\n");
			return false;
		}
		strcpy_s(fetched, tag.c_str());
		Publish(fetched, "GitHub");
		return true;
	}

	void Check() {
		wchar_t path[MAX_PATH] = {};
		const DWORD length = GetEnvironmentVariableW(L"APPDATA", path, _countof(path));
		if (!length || length >= _countof(path) ||
			!PathAppendW(path, L"ShanghaiAlice\\oilp_custom\\update_cache.ini")) {
			FetchRelease();
			return;
		}

		// Leave room to distinguish a truncated INI value from a maximum-length tag.
		wchar_t version[sizeof(cached) + 1] = {};
		const DWORD chars = GetPrivateProfileStringW(L"Update", L"LatestVersion", L"",
			version, _countof(version), path);
		bool has_cache = chars > 0 && chars < _countof(version) - 1;
		if (has_cache) {
			for (DWORD i = 0; i < chars; ++i)
				cached[i] = version[i] < 128 ? (char)version[i] : '?';
			has_cache = ValidTag(cached);
			if (has_cache)
				Publish(cached, "cache");
		}

		const time_t now = time(nullptr);
		const time_t success = GetPrivateProfileIntW(L"Update", L"LastCheckTime", 0, path);
		const time_t attempt = GetPrivateProfileIntW(L"Update", L"LastAttempt", 0, path);
		if (has_cache && now >= success && now - success < 24 * 3600)
			return;
		if (attempt > success && now >= attempt && now - attempt < 3600) {
			printf("[OILP] Update check deferred after previous failure\n");
			return;
		}

		wchar_t timestamp[32];
		swprintf_s(timestamp, L"%lld", (long long)now);
		if (!WritePrivateProfileStringW(L"Update", L"LastAttempt", timestamp, path))
			printf("[OILP] Cannot record update attempt (%lu)\n", GetLastError());
		if (FetchRelease()) {
			swprintf_s(version, L"%hs", fetched);
			if (!WritePrivateProfileStringW(L"Update", L"LatestVersion", version, path) ||
				!WritePrivateProfileStringW(L"Update", L"LastCheckTime", timestamp, path))
				printf("[OILP] Cannot save update cache (%lu)\n", GetLastError());
		}
	}

	DWORD WINAPI Worker(void* module) {
		// Other games wait only on their own worker, then reuse the first game's result.
		HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Local\\OILP.MotionSmoothing.UpdateCache");
		const DWORD wait = mutex ? WaitForSingleObject(mutex, 30000) : WAIT_FAILED;
		if (wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED) {
			Check();
			ReleaseMutex(mutex);
		} else {
			printf("[OILP] Cannot acquire update cache lock (%lu)\n", wait);
		}
		if (mutex)
			CloseHandle(mutex);
		FreeLibraryAndExitThread(static_cast<HMODULE>(module), 0);
	}
}

void UpdateChecker::Start(const char* installed) {
	current_version = installed;
	// Hold a DLL reference until the worker has closed its network and cache handles.
	HMODULE module = nullptr;
	if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
			reinterpret_cast<LPCWSTR>(&Worker), &module)) {
		printf("[OILP] Cannot acquire module for update check (%lu)\n", GetLastError());
		return;
	}
	HANDLE thread = CreateThread(nullptr, 0, Worker, module, 0, nullptr);
	if (thread) {
		CloseHandle(thread);
	} else {
		printf("[OILP] Cannot start update check (%lu)\n", GetLastError());
		FreeLibrary(module);
	}
}

const char* UpdateChecker::AvailableVersion() {
	return available.load();
}

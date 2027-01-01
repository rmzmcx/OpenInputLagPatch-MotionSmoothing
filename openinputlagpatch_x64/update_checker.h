#pragma once

namespace UpdateChecker {
	// Called once after the overlay is installed. The version is a DLL string literal.
	void Start(const char* installed);
	const char* AvailableVersion();
}

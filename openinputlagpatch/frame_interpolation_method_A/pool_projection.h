#pragma once

namespace PoolProjection {
	void Install128(bool (*paused)());
	void Install165(bool (*paused)());
	void Project(float t);
	void Restore();
}

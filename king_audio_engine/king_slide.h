#pragma once
/* king_slide.h - Slide interpolation helper */

#include "king_common.h"

// ============================================================================
// Slide interpolation helper
// ============================================================================

struct slide_state {
	std::atomic<bool> active{false};
	std::atomic<float> start_val{0.0f};
	std::atomic<float> end_val{0.0f};
	std::atomic<unsigned long long> start_tick{0};
	std::atomic<unsigned long long> end_tick{0};

	void begin(float from, float to, unsigned int duration_ms) {
		start_val.store(from);
		end_val.store(to);
		start_tick.store(ticks(false));
		end_tick.store(ticks(false) + (unsigned long long)duration_ms);
		active.store(true);
	}

	float update() {
		if (!active.load()) return end_val.load();
		unsigned long long now = ticks(false);
		unsigned long long st = start_tick.load();
		unsigned long long et = end_tick.load();
		if (now >= et) {
			active.store(false);
			return end_val.load();
		}
		float t = (float)(now - st) / (float)(et - st);
		return start_val.load() + (end_val.load() - start_val.load()) * t;
	}

	bool is_active() const { return active.load(); }
};

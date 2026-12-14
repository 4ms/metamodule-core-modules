#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <span>

namespace MetaModule::MRec
{

// Input level meters drawn straight into a graphic display's pixel buffer
// (ARGB8888), plus a bar for the FIFO fill level.
//
// add() runs in the audio thread, the rest in the GUI thread.
class LevelMeters {
public:
	static constexpr unsigned MaxChannels = 16;
	static constexpr float FloorDb = -48.f;

	static constexpr unsigned PublishEvery = 32; // samples

	// Whether the display is on screen (any thread)
	bool is_visible() const {
		return visible.load(std::memory_order_relaxed);
	}

	// Audio thread: one sample per channel (1.0 = full scale) for the first
	// samples.size() channels. Peaks go to the GUI every PublishEvery samples.
	void add_frame(std::span<const float> samples) {
		if (!is_visible())
			return; // nobody is looking: skip the work
		auto n = std::min<size_t>(samples.size(), MaxChannels);
		for (unsigned ch = 0; ch < n; ch++)
			local_peak[ch] = std::max(local_peak[ch], std::fabs(samples[ch]));
		if (++local_count >= PublishEvery)
			publish();
	}

	// Audio thread: send the peaks gathered so far to the GUI
	void publish() {
		for (unsigned ch = 0; ch < MaxChannels; ch++) {
			if (local_peak[ch] > peak_in[ch].load(std::memory_order_relaxed))
				peak_in[ch].store(local_peak[ch], std::memory_order_relaxed);
			local_peak[ch] = 0.f;
		}
		local_count = 0;
	}

	void show(std::span<uint32_t> pixels, unsigned width) {
		visible.store(true, std::memory_order_relaxed);
		buf = pixels;
		w = width;
		h = width ? pixels.size() / width : 0;
		shown_db.fill(FloorDb);
		hold_db.fill(FloorDb);
		hold_until.fill(0);
		clip_until.fill(0);
	}

	void hide() {
		visible.store(false, std::memory_order_relaxed);
		buf = {};
	}

	struct State {
		unsigned channels;	// meters drawn bright, the rest dim
		bool recording;		// red frame
		float buffer_fill;	// 0..1
		bool frames_dropped;
		uint32_t now_ms;
	};

	// Returns false if not shown
	bool draw(State const &st) {
		if (buf.empty() || w < MaxChannels * 2 || h < 8)
			return false;

		float dt = last_ms ? std::min((st.now_ms - last_ms) / 1000.f, 0.5f) : 0.f;
		last_ms = st.now_ms;

		std::fill(buf.begin(), buf.end(), Black);

		constexpr unsigned BarRows = 3;
		unsigned frame = st.recording ? 1 : 0;
		unsigned top = frame + 1;
		unsigned bottom = h - BarRows - 2; // meters end above the FIFO bar
		unsigned meter_h = bottom - top;
		unsigned left = frame + 1;
		unsigned span_w = w - 2 * left;

		for (unsigned ch = 0; ch < MaxChannels; ch++) {
			float peak = peak_in[ch].exchange(0.f, std::memory_order_relaxed);
			float db = peak > 0 ? std::max(20.f * std::log10(peak), FloorDb) : FloorDb;

			// Fast attack, falls 24 dB per second
			shown_db[ch] = std::max(db, shown_db[ch] - 24.f * dt);
			if (db >= hold_db[ch] || st.now_ms > hold_until[ch]) {
				hold_db[ch] = db;
				hold_until[ch] = st.now_ms + 1000;
			}
			if (peak >= 0.999f)
				clip_until[ch] = st.now_ms + 2000;

			unsigned x0 = left + ch * span_w / MaxChannels;
			unsigned x1 = left + (ch + 1) * span_w / MaxChannels - 1; // 1 px gap
			bool active = ch < st.channels;

			unsigned lit = unsigned(height_of(shown_db[ch]) * meter_h);
			for (unsigned y = 0; y < meter_h; y++) {
				unsigned row = bottom - 1 - y;
				float row_db = FloorDb * (1.f - float(y) / meter_h);
				uint32_t c = !active ? DimGrey : y < lit ? color_for(row_db) : Unlit;
				fill_row(row, x0, x1, c);
			}
			if (active && hold_db[ch] > FloorDb) {
				unsigned y = std::min(unsigned(height_of(hold_db[ch]) * meter_h), meter_h - 1);
				fill_row(bottom - 1 - y, x0, x1, White);
			}
			if (active && st.now_ms < clip_until[ch]) {
				fill_row(top, x0, x1, Red);
				fill_row(top + 1, x0, x1, Red);
			}
		}

		// FIFO fill
		unsigned bar_top = h - BarRows - frame;
		unsigned fill_px = unsigned(std::clamp(st.buffer_fill, 0.f, 1.f) * span_w);
		for (unsigned y = bar_top; y < bar_top + BarRows; y++) {
			fill_row(y, left, left + span_w - 1, BarBg);
			if (fill_px)
				fill_row(y, left, left + fill_px - 1, st.frames_dropped ? Orange : Blue);
		}

		if (frame) {
			fill_row(0, 0, w - 1, Red);
			fill_row(h - 1, 0, w - 1, Red);
			for (unsigned y = 0; y < h; y++) {
				buf[y * w] = Red;
				buf[y * w + w - 1] = Red;
			}
		}
		return true;
	}

private:
	static float height_of(float db) {
		return std::clamp((db - FloorDb) / -FloorDb, 0.f, 1.f);
	}

	static uint32_t color_for(float db) {
		return db > -3.f ? Red : db > -12.f ? Yellow : Green;
	}

	void fill_row(unsigned y, unsigned x0, unsigned x1, uint32_t c) {
		if (y >= h)
			return;
		x1 = std::min(x1, w - 1);
		for (unsigned x = x0; x <= x1; x++)
			buf[y * w + x] = c;
	}

	static constexpr uint32_t Black = 0xFF000000;
	static constexpr uint32_t White = 0xFFFFFFFF;
	static constexpr uint32_t Red = 0xFFFF2020;
	static constexpr uint32_t Yellow = 0xFFE0D000;
	static constexpr uint32_t Green = 0xFF20D040;
	static constexpr uint32_t Unlit = 0xFF1A2A1A;
	static constexpr uint32_t DimGrey = 0xFF202020;
	static constexpr uint32_t Blue = 0xFF2060E0;
	static constexpr uint32_t Orange = 0xFFFF8020;
	static constexpr uint32_t BarBg = 0xFF303030;

	std::array<std::atomic<float>, MaxChannels> peak_in{};
	std::atomic<bool> visible{false};
	std::array<float, MaxChannels> local_peak{}; // audio thread only
	unsigned local_count = 0;					 // audio thread only

	std::span<uint32_t> buf;
	unsigned w = 0;
	unsigned h = 0;
	uint32_t last_ms = 0;
	std::array<float, MaxChannels> shown_db{};
	std::array<float, MaxChannels> hold_db{};
	std::array<uint32_t, MaxChannels> hold_until{};
	std::array<uint32_t, MaxChannels> clip_until{};
};

} // namespace MetaModule::MRec

#pragma once
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>

namespace MetaModule::MRec
{

// Byte FIFO of interleaved audio frames, one producer (audio) and one consumer
// (the thread that writes to disk).
//
// Capacity is a power of two and a multiple of ChunkBytes, so a full chunk is
// always contiguous in memory and can go to fwrite() without a copy.
//
// When the FIFO is full, the producer drops frames but keeps count of them, and
// later fills the gap with silent frames before any new frame. The recording
// then keeps its length and the channels never shift against each other.
class FrameFifo {
public:
	static constexpr uint32_t ChunkBytes = 32 * 1024;

	// Max silent frames the producer adds in one push(), to bound the time
	// spent in the audio callback when catching up after an overflow
	static constexpr uint32_t MaxSilentFramesPerPush = 64;

	// Not thread-safe: call only when neither side is using the FIFO.
	// capacity_bytes is rounded up to a power of two, at least 2 chunks.
	bool reset(uint32_t capacity_bytes, uint32_t frame_bytes) {
		uint32_t cap = ChunkBytes * 2;
		while (cap < capacity_bytes)
			cap *= 2;

		if (cap != capacity || !buf) {
			buf.reset(); // free the old buffer first: less memory needed at once
			buf.reset(new (std::nothrow) uint8_t[cap]);
			capacity = buf ? cap : 0;
		}
		mask = capacity - 1;
		frame_size = frame_bytes;
		write_pos.store(0, std::memory_order_relaxed);
		read_pos.store(0, std::memory_order_relaxed);
		w_local = 0;
		published = 0;
		free_cache = capacity;
		pending_silence = 0;
		frames_pushed.store(0, std::memory_order_relaxed);
		frames_dropped.store(0, std::memory_order_relaxed);
		return buf != nullptr;
	}

	uint32_t capacity_bytes() const {
		return capacity;
	}

	uint32_t frame_bytes() const {
		return frame_size;
	}

	////// Producer (audio thread)

	// Returns false if the frame did not fit and was dropped.
	// Called for every audio frame, so it keeps atomic accesses to the minimum:
	// the free space is remembered and the consumer's position is read again
	// only when that runs out, and the counters have only this one writer.
	bool push(uint8_t const *frame) {
		if (free_cache < frame_size * (pending_silence + 1))
			free_cache = capacity - (w_local - read_pos.load(std::memory_order_acquire));

		for (uint32_t n = 0; pending_silence && n < MaxSilentFramesPerPush && free_cache >= frame_size; n++) {
			copy_in(w_local, nullptr);
			w_local += frame_size;
			free_cache -= frame_size;
			pending_silence--;
		}

		bool ok = !pending_silence && free_cache >= frame_size;
		if (ok) {
			copy_in(w_local, frame);
			w_local += frame_size;
			free_cache -= frame_size;
		} else {
			pending_silence++;
			frames_dropped.store(frames_dropped.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
		}

		finish_push();
		return ok;
	}

	// The place for the next frame right in the buffer, for producers that build
	// the frame in place. nullptr if it doesn't fit there in one piece (end of the
	// buffer, no room, silence still to add): then build it elsewhere and push().
	// Call commit_slot() after writing the frame.
	uint8_t *frame_slot() {
		if (pending_silence)
			return nullptr;
		if (free_cache < frame_size)
			free_cache = capacity - (w_local - read_pos.load(std::memory_order_acquire));
		auto start = w_local & mask;
		if (free_cache < frame_size || start + frame_size > capacity)
			return nullptr;
		return &buf[start];
	}

	void commit_slot() {
		w_local += frame_size;
		free_cache -= frame_size;
		finish_push();
	}

	// Makes everything pushed so far visible to the consumer. push() does this
	// only when a chunk is complete (the consumer takes whole chunks while
	// recording), so call it before the consumer takes the rest.
	void publish() {
		write_pos.store(w_local, std::memory_order_release);
	}

	// Frames passed to push(), including the dropped ones
	uint32_t total_frames() const {
		return frames_pushed.load(std::memory_order_relaxed);
	}

	uint32_t dropped_frames() const {
		return frames_dropped.load(std::memory_order_relaxed);
	}

	// Dropped frames not yet replaced by silence
	uint32_t pending_silent_frames() const {
		return pending_silence;
	}

	////// Consumer (disk thread)

	uint32_t bytes_available() const {
		return write_pos.load(std::memory_order_acquire) - read_pos.load(std::memory_order_relaxed);
	}

	// A full chunk, or an empty span if there isn't one yet
	std::span<const uint8_t> peek_chunk() const {
		if (bytes_available() < ChunkBytes)
			return {};
		return {&buf[read_pos.load(std::memory_order_relaxed) & mask], ChunkBytes};
	}

	// Whatever is available, up to the end of the current chunk (to flush when stopping)
	std::span<const uint8_t> peek_partial() const {
		auto r = read_pos.load(std::memory_order_relaxed);
		auto to_chunk_end = ChunkBytes - (r % ChunkBytes);
		return {&buf[r & mask], std::min(bytes_available(), to_chunk_end)};
	}

	void consume(uint32_t bytes) {
		read_pos.store(read_pos.load(std::memory_order_relaxed) + bytes, std::memory_order_release);
	}

	// Fill level, 0..1
	float fill() const {
		return capacity ? float(bytes_available()) / capacity : 0.f;
	}

private:
	void finish_push() {
		// A new chunk complete: let the consumer see it. One barrier per chunk
		// instead of one per frame.
		if (w_local / ChunkBytes != published / ChunkBytes) {
			published = w_local;
			write_pos.store(w_local, std::memory_order_release);
		}
		frames_pushed.store(frames_pushed.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
	}

	void copy_in(uint32_t pos, uint8_t const *src) {
		auto start = pos & mask;
		auto first = std::min(frame_size, capacity - start);
		if (src) {
			std::memcpy(&buf[start], src, first);
			std::memcpy(&buf[0], src + first, frame_size - first);
		} else {
			std::memset(&buf[start], 0, first);
			std::memset(&buf[0], 0, frame_size - first);
		}
	}

	std::unique_ptr<uint8_t[]> buf;
	uint32_t capacity = 0;
	uint32_t mask = 0;
	uint32_t frame_size = 1;

	// Positions count bytes and wrap at 2^32, which the power-of-two capacity divides
	std::atomic<uint32_t> write_pos{0};
	std::atomic<uint32_t> read_pos{0};

	uint32_t pending_silence = 0; // producer only
	uint32_t w_local = 0;		  // producer only: write_pos without the atomic load
	uint32_t published = 0;		  // producer only: w_local as last stored to write_pos
	uint32_t free_cache = 0;	  // producer only: free bytes as of the last look at read_pos
	std::atomic<uint32_t> frames_pushed{0};
	std::atomic<uint32_t> frames_dropped{0};
};

} // namespace MetaModule::MRec

#include "doctest.h"
#include "mrec/disk_writer.hh"
#include "mrec/frame_fifo.hh"
#include "mrec/level_meters.hh"
#include "mrec/wav_file.hh"
#include "wav/dr_wav.h"
#include <filesystem>
#include <fstream>
#include <vector>

using namespace MetaModule::MRec;

namespace
{

// Frame n, byte b: a value that differs between frames and bytes
uint8_t pattern(uint32_t frame, uint32_t byte) {
	return uint8_t(frame * 7 + byte * 13 + (frame >> 8));
}

std::vector<uint8_t> make_frame(uint32_t n, uint32_t frame_bytes) {
	std::vector<uint8_t> f(frame_bytes);
	for (uint32_t b = 0; b < frame_bytes; b++)
		f[b] = pattern(n, b);
	return f;
}

void drain(FrameFifo &fifo, std::vector<uint8_t> &out) {
	fifo.publish(); // the producer has stopped: let the consumer see the last partial chunk
	while (true) {
		auto part = fifo.peek_partial();
		if (part.empty())
			break;
		out.insert(out.end(), part.begin(), part.end());
		fifo.consume(part.size());
	}
}

uint32_t read32(std::vector<uint8_t> const &v, size_t pos) {
	return v[pos] | (v[pos + 1] << 8) | (v[pos + 2] << 16) | (uint32_t(v[pos + 3]) << 24);
}

uint16_t read16(std::vector<uint8_t> const &v, size_t pos) {
	return v[pos] | (v[pos + 1] << 8);
}

std::vector<uint8_t> read_file(std::filesystem::path const &p) {
	std::ifstream f(p, std::ios::binary);
	return {std::istreambuf_iterator<char>(f), {}};
}

struct TempDir {
	std::filesystem::path path;
	TempDir() {
		path = std::filesystem::temp_directory_path() / ("mrec_test_" + std::to_string(rand()));
		std::filesystem::remove_all(path);
	}
	~TempDir() {
		std::filesystem::remove_all(path);
	}
};

} // namespace

TEST_CASE("MRec FrameFifo: frames come out in order across the wrap") {
	constexpr uint32_t frame_bytes = 16 * 3; // does not divide the capacity
	FrameFifo fifo;
	REQUIRE(fifo.reset(64 * 1024, frame_bytes));
	CHECK(fifo.capacity_bytes() == 64 * 1024);

	std::vector<uint8_t> expected, out;
	uint32_t n = 0;
	// Several times the capacity, consuming in whole chunks while recording.
	// Half the frames go through push(), half are built in place.
	for (int round = 0; round < 20; round++) {
		while (expected.size() - out.size() + frame_bytes <= fifo.capacity_bytes() - 1000) {
			auto f = make_frame(n++, frame_bytes);
			if (auto slot = (n & 1) ? fifo.frame_slot() : nullptr) {
				std::copy(f.begin(), f.end(), slot);
				fifo.commit_slot();
			} else
				REQUIRE(fifo.push(f.data()));
			expected.insert(expected.end(), f.begin(), f.end());
		}
		// Published only whole chunks
		// Published only when a chunk is complete: at most one frame past a chunk boundary
		CHECK(fifo.bytes_available() % FrameFifo::ChunkBytes < frame_bytes);
		CHECK(fifo.bytes_available() <= expected.size() - out.size());
		for (auto chunk = fifo.peek_chunk(); !chunk.empty(); chunk = fifo.peek_chunk()) {
			CHECK(chunk.size() == FrameFifo::ChunkBytes);
			out.insert(out.end(), chunk.begin(), chunk.end());
			fifo.consume(chunk.size());
		}
	}
	drain(fifo, out);

	CHECK(fifo.dropped_frames() == 0);
	CHECK(fifo.total_frames() == n);
	CHECK(out == expected);
}

TEST_CASE("MRec FrameFifo: capacity is a power of two of at least two chunks") {
	FrameFifo fifo;
	fifo.reset(1, 6);
	CHECK(fifo.capacity_bytes() == 2 * FrameFifo::ChunkBytes);
	fifo.reset(3 * 1024 * 1024, 6);
	CHECK(fifo.capacity_bytes() == 4 * 1024 * 1024);
}

TEST_CASE("MRec FrameFifo: dropped frames come back as silence in their place") {
	constexpr uint32_t frame_bytes = 6;
	FrameFifo fifo;
	fifo.reset(64 * 1024, frame_bytes);

	std::vector<uint8_t> out;
	uint32_t n = 0;
	auto push = [&] {
		auto f = make_frame(n++, frame_bytes);
		return fifo.push(f.data());
	};

	// Fill until a frame is dropped
	while (push())
		;
	uint32_t first_dropped = n - 1;
	// 99 more frames dropped
	for (int i = 0; i < 99; i++)
		CHECK_FALSE(push());
	CHECK(fifo.dropped_frames() == 100);
	CHECK(fifo.pending_silent_frames() == 100);

	// Make room: the next pushes first add the silent frames (up to
	// MaxSilentFramesPerPush in each), and drop new frames until that's done
	auto chunk = fifo.peek_chunk();
	out.insert(out.end(), chunk.begin(), chunk.end());
	fifo.consume(chunk.size());

	uint32_t pushes_to_catch_up = 0;
	while (fifo.pending_silent_frames() > 0) {
		push();
		pushes_to_catch_up++;
	}
	CHECK(pushes_to_catch_up <= 3);
	for (int i = 0; i < 10; i++)
		CHECK(push());
	drain(fifo, out);

	// Same length as if nothing was dropped
	CHECK(out.size() == size_t(n) * frame_bytes);
	CHECK(fifo.total_frames() == n);

	// Frames before the first drop are intact, and the dropped ones are silent
	for (uint32_t i = 0; i < first_dropped; i++)
		REQUIRE(out[i * frame_bytes + 1] == pattern(i, 1));
	for (uint32_t i = first_dropped; i < first_dropped + fifo.dropped_frames(); i++)
		REQUIRE(out[i * frame_bytes + 1] == 0);
	// The last frames are the newest ones
	uint32_t last = n - 1;
	CHECK(out[last * frame_bytes + 1] == pattern(last, 1));
}

namespace
{

// Reads a WAV file with dr_wav: frames as 24-bit values in the top of int32
std::vector<int32_t> read_with_dr_wav(std::filesystem::path const &p, unsigned &channels) {
	drwav wav;
	if (!drwav_init_file(&wav, p.string().c_str(), nullptr))
		return {};
	channels = wav.channels;
	// dr_wav 0.14.0 (in the SDK) finds the length of a file with an unknown data
	// size by reading to the end, and doesn't go back to the data afterwards
	drwav_seek_to_pcm_frame(&wav, 0);
	std::vector<int32_t> out(wav.totalPCMFrameCount * wav.channels);
	auto n = drwav_read_pcm_frames_s32(&wav, wav.totalPCMFrameCount, out.data());
	out.resize(n * wav.channels);
	drwav_uninit(&wav);
	return out;
}

// 24-bit little-endian sample bytes for a frame of make_frame(), as dr_wav returns them
int32_t expected_s32(std::vector<uint8_t> const &bytes, size_t sample) {
	uint32_t v = bytes[sample * 3] | (bytes[sample * 3 + 1] << 8) | (bytes[sample * 3 + 2] << 16);
	return int32_t(v << 8);
}

} // namespace

TEST_CASE("MRec WavFile: dr_wav writes it, data starts at 32 KB, dr_wav reads it back") {
	TempDir tmp;
	std::filesystem::create_directories(tmp.path);
	auto path = tmp.path / "t.wav";

	constexpr unsigned channels = 16;
	constexpr uint32_t frame_bytes = channels * 3;
	std::vector<uint8_t> data;
	for (uint32_t n = 0; n < 1001; n++) {
		auto f = make_frame(n, frame_bytes);
		data.insert(data.end(), f.begin(), f.end());
	}

	WavFile w;
	REQUIRE(w.open(path.string().c_str(), channels, 48000));

	SUBCASE("Closed file") {
		REQUIRE(w.write(data));
		CHECK(w.data_bytes() == data.size());
		REQUIRE(w.close());

		auto h = read_file(path);
		REQUIRE(h.size() == WavFile::HeaderBytes + data.size()); // even size: no pad byte
		CHECK(std::string(h.begin(), h.begin() + 4) == "RIFF");
		CHECK(read32(h, 4) == h.size() - 8);
		CHECK(std::string(h.begin() + 8, h.begin() + 16) == "WAVEfmt ");
		CHECK(read32(h, 16) == 16);
		CHECK(read16(h, 20) == 1); // PCM: dr_wav doesn't write WAVE_FORMAT_EXTENSIBLE
		CHECK(read16(h, 22) == channels);
		CHECK(read32(h, 24) == 48000);
		CHECK(read16(h, 32) == frame_bytes);
		CHECK(read16(h, 34) == 24);
		CHECK(std::string(h.begin() + 36, h.begin() + 40) == "JUNK");
		CHECK(std::string(h.begin() + WavFile::HeaderBytes - 8, h.begin() + WavFile::HeaderBytes - 4) == "data");
		CHECK(read32(h, WavFile::HeaderBytes - 4) == data.size());
		CHECK(std::equal(data.begin(), data.end(), h.begin() + WavFile::HeaderBytes));

		unsigned ch = 0;
		auto samples = read_with_dr_wav(path, ch);
		CHECK(ch == channels);
		REQUIRE(samples.size() == data.size() / 3);
		for (size_t i = 0; i < samples.size(); i++)
			REQUIRE(samples[i] == expected_s32(data, i));
	}

	SUBCASE("Odd data size: pad byte") {
		REQUIRE(w.write(std::span{data}.first(frame_bytes * 3 + 3)));
		REQUIRE(w.close());
		auto h = read_file(path);
		CHECK(read32(h, WavFile::HeaderBytes - 4) == frame_bytes * 3 + 3);
		CHECK(h.size() == WavFile::HeaderBytes + frame_bytes * 3 + 4);
		CHECK(read32(h, 4) == h.size() - 8);
	}

	SUBCASE("Unclosed file (power loss): unknown size, dr_wav reads what was synced") {
		REQUIRE(w.write(data));
		REQUIRE(w.sync());
		// The file as it is on the card while recording
		auto copy = tmp.path / "copy.wav";
		std::filesystem::copy_file(path, copy);
		auto h = read_file(copy);
		CHECK(read32(h, 4) == WavFile::UnknownSize);
		CHECK(read32(h, WavFile::HeaderBytes - 4) == WavFile::UnknownSize);

		unsigned ch = 0;
		auto samples = read_with_dr_wav(copy, ch);
		CHECK(samples.size() == data.size() / 3);
		w.close();
	}
}

TEST_CASE("MRec DiskWriter: records, names files and splits segments") {
	TempDir tmp;
	constexpr unsigned channels = 3; // odd frame size: 9 bytes
	constexpr uint32_t frame_bytes = channels * 3;

	FrameFifo fifo;
	fifo.reset(256 * 1024, frame_bytes);

	DiskWriter::Config cfg;
	cfg.dir = tmp.path.string();
	cfg.channels = channels;
	cfg.sample_rate = 48000;

	std::vector<uint8_t> expected;
	uint32_t n = 0;
	auto record = [&](DiskWriter &w, uint32_t frames) {
		for (uint32_t i = 0; i < frames; i++) {
			auto f = make_frame(n++, frame_bytes);
			REQUIRE(fifo.push(f.data()));
			expected.insert(expected.end(), f.begin(), f.end());
			if (i % 1000 == 0)
				REQUIRE(w.process(fifo, 4, 0)); // clock stays at 0: no syncs
		}
	};

	SUBCASE("One file") {
		DiskWriter w;
		REQUIRE(w.start(cfg, 0));
		CHECK(w.file_name() == "rec-0001.wav");
		record(w, 50001);
		fifo.publish();
		REQUIRE(w.finish(fifo));

		auto data = read_file(tmp.path / "rec-0001.wav");
		uint32_t data_bytes = 50001 * frame_bytes; // odd: followed by a pad byte
		REQUIRE(data.size() == WavFile::HeaderBytes + data_bytes + 1);
		CHECK(read32(data, 4) == WavFile::HeaderBytes - 8 + data_bytes + 1);
		CHECK(read32(data, WavFile::HeaderBytes - 4) == data_bytes);
		CHECK(std::equal(expected.begin(), expected.end(), data.begin() + WavFile::HeaderBytes));

		// Next recording: next number
		REQUIRE(w.start(cfg, 0));
		CHECK(w.file_name() == "rec-0002.wav");
		w.finish(fifo);

		// A new writer (e.g. after a reboot) continues after the highest number
		DiskWriter w2;
		REQUIRE(w2.start(cfg, 0));
		CHECK(w2.file_name() == "rec-0003.wav");
		w2.finish(fifo);

		// A file in the way of the next number is not overwritten
		{
			std::ofstream(tmp.path / "rec-0004.wav") << "keep me";
		}
		REQUIRE(w2.start(cfg, 0));
		CHECK(w2.file_name() == "rec-0005.wav");
		w2.finish(fifo);
		CHECK(read_file(tmp.path / "rec-0004.wav").size() == 7);
	}

	SUBCASE("Segments end on a frame and a chunk boundary") {
		// The step is lcm(32 KB, 9 bytes) = 288 KB, so the limit is 2 steps
		cfg.max_segment_bytes = 600 * 1024;
		DiskWriter w;
		REQUIRE(w.start(cfg, 0));
		auto limit = w.segment_limit_bytes();
		CHECK(limit % FrameFifo::ChunkBytes == 0);
		CHECK(limit % frame_bytes == 0);
		CHECK(limit <= cfg.max_segment_bytes);

		CHECK(limit == 2 * 294912);
		record(w, 150000); // 1350000 bytes: 3 segments
		fifo.publish();
		REQUIRE(w.finish(fifo));
		CHECK(w.segment_number() == 3);
		CHECK(w.total_bytes() == 150000 * frame_bytes);

		std::vector<uint8_t> joined;
		for (auto name : {"rec-0001.wav", "rec-0001-02.wav", "rec-0001-03.wav"}) {
			auto data = read_file(tmp.path / name);
			REQUIRE(data.size() > WavFile::HeaderBytes);
			auto size = read32(data, WavFile::HeaderBytes - 4);
			CHECK(size % frame_bytes == 0);
			joined.insert(joined.end(), data.begin() + WavFile::HeaderBytes, data.begin() + WavFile::HeaderBytes + size);
		}
		CHECK(joined == expected);
	}

	SUBCASE("Sync every interval") {
		cfg.sync_interval_ms = 100;
		DiskWriter w;
		REQUIRE(w.start(cfg, 0));
		for (uint32_t t = 0; t <= 1000; t += 50)
			w.process(fifo, 1, t);
		CHECK(w.sync_count() == 10);
		CHECK(w.sync_error_count() == 0);
		w.finish(fifo);
	}

	SUBCASE("Missing directory that cannot be created: start fails") {
		cfg.dir = (tmp.path / "no" / "such" / "dir").string();
		DiskWriter w;
		CHECK_FALSE(w.start(cfg, 0));
		CHECK_FALSE(w.is_recording());
	}
}

TEST_CASE("MRec LevelMeters: draws active channels, clip and the recording frame") {
	constexpr unsigned W = 64, H = 40;
	std::vector<uint32_t> px(W * H, 0x12345678);
	LevelMeters m;
	CHECK_FALSE(m.draw({.channels = 2, .recording = false, .buffer_fill = 0, .frames_dropped = false, .now_ms = 1}));
	m.show(px, W);

	std::array<float, 6> frame{1.0f, 0.01f, 0, 0, 0, 1.0f}; // ch0 full scale (clip), ch1 -40 dB, ch5 inactive
	m.add_frame(frame);
	m.publish();
	REQUIRE(m.draw({.channels = 2, .recording = true, .buffer_fill = 0.5f, .frames_dropped = false, .now_ms = 10}));

	auto at = [&](unsigned x, unsigned y) { return px[y * W + x]; };
	constexpr uint32_t Red = 0xFFFF2020, DimGrey = 0xFF202020, Black = 0xFF000000;
	// Recording: red frame
	CHECK(at(0, 0) == Red);
	CHECK(at(W - 1, H / 2) == Red);
	// Channel 0 lit up to the top (clip rows), channel 1 only near the bottom
	unsigned x_ch0 = 3, x_ch1 = 2 + (W - 4) / 16 + 1, x_ch5 = 2 + 5 * (W - 4) / 16 + 1;
	CHECK(at(x_ch0, 2) == Red);
	CHECK(at(x_ch1, 4) != Red);
	CHECK(at(x_ch1, H - 7) != at(x_ch1, 4)); // lit at the bottom, not at the top
	CHECK(at(x_ch5, H / 2) == DimGrey);
	// Nothing left from before
	for (auto p : px)
		REQUIRE(p != 0x12345678u);
	CHECK(at(1, 1) == Black);

	m.hide();
	CHECK_FALSE(m.draw({.channels = 2, .recording = false, .buffer_fill = 0, .frames_dropped = false, .now_ms = 20}));
}

TEST_CASE("MRec DiskWriter: never overwrites, numbering, segments, drain in steps") {
	TempDir tmp;
	std::filesystem::create_directories(tmp.path);
	constexpr unsigned channels = 2;
	constexpr uint32_t frame_bytes = channels * 3;

	FrameFifo fifo;
	fifo.reset(256 * 1024, frame_bytes);

	DiskWriter::Config cfg;
	cfg.dir = tmp.path.string();
	cfg.channels = channels;

	auto touch = [&](std::string const &name) {
		std::ofstream(tmp.path / name) << "keep me";
	};
	auto kept = [&](std::string const &name) {
		return read_file(tmp.path / name).size() == 7;
	};
	auto push_frames = [&](uint32_t frames) {
		for (uint32_t n = 0; n < frames; n++) {
			auto f = make_frame(n, frame_bytes);
			fifo.push(f.data());
		}
		fifo.publish();
	};

	SUBCASE("Names used since the last listing: gives up instead of overwriting, then lists again") {
		DiskWriter w;
		REQUIRE(w.start(cfg, 0));
		CHECK(w.file_name() == "rec-0001.wav");
		w.finish(fifo);

		// Another device filled the next 1000+ numbers meanwhile
		for (unsigned i = 2; i <= 1003; i++) {
			char name[32];
			snprintf(name, sizeof name, "rec-%04u.wav", i);
			touch(name);
		}
		CHECK_FALSE(w.start(cfg, 0));
		CHECK(kept("rec-1001.wav"));

		// The next start lists the directory again
		REQUIRE(w.start(cfg, 0));
		CHECK(w.file_name() == "rec-1004.wav");
		w.finish(fifo);
	}

	SUBCASE("A failed start (no card) lists the directory again next time") {
		auto good_dir = cfg.dir;
		cfg.dir = (tmp.path / "missing" / "dir").string();
		DiskWriter w;
		CHECK_FALSE(w.start(cfg, 0));

		cfg.dir = good_dir;
		touch("rec-0007.wav");
		REQUIRE(w.start(cfg, 0));
		CHECK(w.file_name() == "rec-0008.wav");
		w.finish(fifo);
	}

	SUBCASE("A segment name that exists is skipped") {
		cfg.max_segment_bytes = 98304; // one step for 6-byte frames: lcm(32768, 6)
		DiskWriter w;
		REQUIRE(w.start(cfg, 0));
		CHECK(w.file_name() == "rec-0001.wav");
		touch("rec-0001-02.wav"); // appears while recording
		push_frames(98304 / frame_bytes + 10); // into the second segment
		REQUIRE(w.finish(fifo));
		CHECK(w.file_name() == "rec-0001-03.wav");
		CHECK(kept("rec-0001-02.wav"));
	}

	SUBCASE("drain() writes a bounded amount per call") {
		DiskWriter w;
		REQUIRE(w.start(cfg, 0));
		push_frames(5 * FrameFifo::ChunkBytes / frame_bytes);
		unsigned calls = 1;
		while (!w.drain(fifo, 2))
			calls++;
		CHECK(calls == 3);
		CHECK(w.drain_ok());
		REQUIRE(w.finish(fifo));
		auto data = read_file(tmp.path / w.file_name());
		CHECK(data.size() == WavFile::HeaderBytes + (5 * FrameFifo::ChunkBytes / frame_bytes) * frame_bytes);
	}
}

TEST_CASE("MRec DiskWriter: prepare creates the directory and the next file before recording") {
	TempDir tmp;
	std::filesystem::create_directories(tmp.path);
	auto dir = (tmp.path / "recordings").string();
	auto file = [&](char const *name) { return std::filesystem::path(dir) / name; };

	FrameFifo fifo;
	fifo.reset(256 * 1024, 6);
	DiskWriter::Config cfg;
	cfg.dir = dir;
	cfg.channels = 2;

	SUBCASE("Creates a missing directory and the first file, which start() uses") {
		DiskWriter w;
		CHECK(w.prepare(cfg, 0));
		CHECK(w.has_ready_file());
		CHECK_FALSE(w.is_recording());
		CHECK(std::filesystem::file_size(file("rec-0001.wav")) == WavFile::HeaderBytes);

		std::ofstream(file("rec-0004.wav")) << "x";
		CHECK(w.prepare(cfg, 1000)); // within the check interval: nothing done
		REQUIRE(w.start(cfg, 1000));
		CHECK(w.is_recording());
		CHECK(w.file_name() == "rec-0001.wav");
		std::vector<uint8_t> frame(6, 1);
		REQUIRE(fifo.push(frame.data()));
		fifo.publish();
		REQUIRE(w.finish(fifo));
		CHECK(std::filesystem::file_size(file("rec-0001.wav")) == WavFile::HeaderBytes + 6);

		// Between recordings: the next file right away
		CHECK(w.prepare(cfg, 1500));
		CHECK(w.file_name() == "rec-0002.wav");
	}

	SUBCASE("Lists an existing directory") {
		std::filesystem::create_directories(dir);
		std::ofstream(file("rec-0041.wav")) << "x";
		DiskWriter w;
		CHECK(w.prepare(cfg, 0));
		REQUIRE(w.start(cfg, 0));
		CHECK(w.file_name() == "rec-0042.wav");
		w.finish(fifo);
	}

	SUBCASE("Other channels: the file is made again right away, with the same name") {
		DiskWriter w;
		REQUIRE(w.prepare(cfg, 0));
		cfg.channels = 16;
		CHECK(w.prepare(cfg, 10));
		CHECK(w.file_name() == "rec-0001.wav");
		REQUIRE(w.start(cfg, 20));
		fifo.reset(256 * 1024, 48);
		std::vector<uint8_t> frame(48, 1);
		REQUIRE(fifo.push(frame.data()));
		fifo.publish();
		REQUIRE(w.finish(fifo));
		auto data = read_file(file("rec-0001.wav"));
		CHECK(data[22] == 16); // channels in the fmt chunk
		CHECK_FALSE(std::filesystem::exists(file("rec-0002.wav")));
	}

	SUBCASE("start() with another config than prepared: a new file, the prepared one deleted") {
		DiskWriter w;
		REQUIRE(w.prepare(cfg, 0));
		cfg.channels = 4;
		REQUIRE(w.start(cfg, 0));
		CHECK(w.file_name() == "rec-0001.wav");
		w.finish(fifo);
		CHECK(std::filesystem::exists(file("rec-0001.wav")));
		CHECK_FALSE(std::filesystem::exists(file("rec-0002.wav")));
	}

	SUBCASE("A file no recording used is deleted with the writer") {
		{
			DiskWriter w;
			REQUIRE(w.prepare(cfg, 0));
			CHECK(std::filesystem::exists(file("rec-0001.wav")));
		}
		CHECK_FALSE(std::filesystem::exists(file("rec-0001.wav")));
		CHECK(std::filesystem::is_directory(dir));
	}

	SUBCASE("Only the directory when there are no channels (no buffer)") {
		cfg.channels = 0;
		DiskWriter w;
		CHECK(w.prepare(cfg, 0));
		CHECK_FALSE(w.has_ready_file());
		CHECK(std::filesystem::is_directory(dir));
		CHECK(std::filesystem::is_empty(dir));
	}

	SUBCASE("No card: not prepared, tried again after the interval") {
		cfg.dir = (tmp.path / "missing" / "recordings").string();
		DiskWriter w;
		CHECK_FALSE(w.prepare(cfg, 0));
		std::filesystem::create_directories(tmp.path / "missing");
		CHECK_FALSE(w.prepare(cfg, 1000)); // not yet
		CHECK(w.prepare(cfg, 6000));
		CHECK(std::filesystem::exists(std::filesystem::path(cfg.dir) / "rec-0001.wav"));
	}

	SUBCASE("Empty file left by a power cut while waiting: its name is used again") {
		{
			DiskWriter w;
			REQUIRE(w.prepare(cfg, 0));
			// Power cut: the destructor never runs, so the file stays
			std::filesystem::copy_file(file("rec-0001.wav"), tmp.path / "left.wav");
		}
		std::filesystem::rename(tmp.path / "left.wav", file("rec-0001.wav"));
		REQUIRE(std::filesystem::file_size(file("rec-0001.wav")) == WavFile::HeaderBytes);

		DiskWriter w;
		CHECK(w.prepare(cfg, 0));
		CHECK(w.file_name() == "rec-0001.wav");
		CHECK_FALSE(std::filesystem::exists(file("rec-0002.wav")));
	}

	SUBCASE("A recording of the same size that was closed (real sizes) is kept") {
		std::filesystem::create_directories(dir);
		{
			WavFile f;
			REQUIRE(f.open(file("rec-0003.wav").string().c_str(), 2, 48000));
			REQUIRE(f.close()); // 0 frames, but the sizes are written
		}
		REQUIRE(std::filesystem::file_size(file("rec-0003.wav")) == WavFile::HeaderBytes);
		DiskWriter w;
		CHECK(w.prepare(cfg, 0));
		CHECK(w.file_name() == "rec-0004.wav");
	}

	SUBCASE("start() right after the card is swapped: new file, without waiting for the check") {
		DiskWriter w;
		REQUIRE(w.prepare(cfg, 0));
		std::filesystem::remove_all(dir);
		REQUIRE(w.start(cfg, 1000)); // within the check interval
		CHECK(w.is_recording());
		CHECK(std::filesystem::exists(file("rec-0001.wav")));
		w.finish(fifo);
	}

	SUBCASE("File gone (card swapped): directory and file made again at the next check") {
		DiskWriter w;
		REQUIRE(w.prepare(cfg, 0));
		std::filesystem::remove_all(dir);
		CHECK(w.prepare(cfg, 1000)); // still counts as prepared until the check
		CHECK(w.prepare(cfg, 5000));
		CHECK(std::filesystem::exists(file("rec-0001.wav")));
		REQUIRE(w.start(cfg, 5000));
		w.finish(fifo);
		CHECK(std::filesystem::file_size(file("rec-0001.wav")) == WavFile::HeaderBytes);
	}
}

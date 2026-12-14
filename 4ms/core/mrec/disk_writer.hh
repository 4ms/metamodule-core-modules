#pragma once
#include "mrec/frame_fifo.hh"
#include "mrec/wav_file.hh"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <numeric>
#include <optional>
#include <string>

// newlib (MetaModule firmware) has no dirent.h of its own. Elsewhere (simulator,
// VCV) <dirent.h> may resolve to the SDK's, whose struct dirent doesn't match the
// host's, so the directory is listed with std::filesystem there.
#if defined(__NEWLIB__)
#include "filesystem/dirent.h"
#include <sys/stat.h>
#else
#include <filesystem>
#endif

namespace MetaModule::MRec
{

// Moves audio from the FrameFifo into WAV files. Runs in the disk thread.
//
// Each recording gets a new file (rec-0001.wav, rec-0002.wav...): overwriting
// a large file costs seconds of card time. A recording longer than one WAV
// file can hold continues in segments (rec-0001-02.wav...) without a gap.
//
// Between recordings prepare() creates the next file with its header, so that
// starting to record costs nothing on the card (see prepare()).
class DiskWriter {
public:
	struct Config {
		std::string dir;
		unsigned channels = 2;
		unsigned sample_rate = 48000;
		uint32_t max_segment_bytes = WavFile::MaxDataBytes;
		uint32_t sync_interval_ms = 2000;

		bool operator==(Config const &) const = default;
	};

	// A prepared file that no recording used is deleted
	~DiskWriter() {
		discard_ready_file();
	}

	// Starts a recording: in the file prepare() made for this config, or else
	// in a new one
	bool start(Config const &config, uint32_t now_ms) {
		// The last check may be up to CheckIntervalMs old (card swapped since)
		if (file_ready && config == cfg && !ready_file_ok())
			drop_stale_file();
		if (!(file_ready && config == cfg)) {
			discard_ready_file();
			finish_file();
			if (!prepare_dir(config.dir) || !open_next(config))
				return false;
		}
		file_ready = false;
		last_sync_ms = now_ms;
		syncs = 0;
		sync_errors = 0;
		drain_error = false;
		return true;
	}

	// Between recordings: creates dir if needed and the next file with its
	// header, so the first write of a recording doesn't pay for mkdir, creating
	// the file or (the first time after the card is mounted) FatFS searching
	// the FAT for a free cluster: up to hundreds of ms on some cards, with the
	// M4 waiting for the card. A file made for another config (channels, rate)
	// is replaced. config.channels == 0: only the directory.
	//
	// Every CheckIntervalMs it checks that the file's handle is still good, to
	// prepare again after the card is removed or swapped. On MetaModule that
	// is an fsync() with nothing to write: FatFS only checks that the volume
	// is still the one the file was opened on, without touching the card.
	// After a failure it tries again every CheckIntervalMs.
	// Returns true when prepared.
	bool prepare(Config const &config, uint32_t now_ms) {
		if (file_ready && config != cfg)
			discard_ready_file(); // made again right away below

		bool due = !checked_once || now_ms - last_check_ms >= CheckIntervalMs;
		bool prepared = file_ready || (config.channels == 0 && is_dir_prepared(config.dir));
		if (prepared) {
			if (!due || !file_ready)
				return true;
			last_check_ms = now_ms;
			if (ready_file_ok())
				return true;
			drop_stale_file();
		} else if (last_failed && !due)
			return false;

		finish_file();
		prepared = prepare_dir(config.dir) && (config.channels == 0 || open_next(config));
		file_ready = prepared && config.channels != 0;
		last_failed = !prepared;
		checked_once = true;
		last_check_ms = now_ms;
		return prepared;
	}

	bool has_ready_file() const {
		return file_ready;
	}

	// Closes and deletes the file prepare() made, if no recording used it
	void discard_ready_file() {
		if (!file_ready)
			return;
		file_ready = false;
		if (file.close())
			std::remove(path_for(1).c_str());
		next_index = std::min(next_index, file_index); // use its name next time
	}

	bool is_recording() const {
		return file.is_open() && !file_ready;
	}

	// Header only, sizes still "unknown": what prepare() leaves when the power
	// is cut while waiting (the usual way a Eurorack system is switched off)
	static bool is_empty_recording(std::string const &path) {
		auto f = fopen(path.c_str(), "rb");
		if (!f)
			return false;
		std::array<uint8_t, 8> head{};
		bool empty = fseek(f, 0, SEEK_END) == 0 && ftell(f) == long(WavFile::HeaderBytes) &&
					 fseek(f, 0, SEEK_SET) == 0 && fread(head.data(), 1, head.size(), f) == head.size() &&
					 std::equal(head.begin(), head.end(), EmptyHead.begin());
		fclose(f);
		return empty;
	}

	// Writes up to max_chunks full chunks. Returns false on a disk error.
	bool process(FrameFifo &fifo, unsigned max_chunks, uint32_t now_ms) {
		for (unsigned i = 0; i < max_chunks; i++) {
			auto chunk = fifo.peek_chunk();
			if (chunk.empty())
				break;
			if (!write(chunk))
				return false;
			fifo.consume(chunk.size());
		}

		if (now_ms - last_sync_ms >= cfg.sync_interval_ms) {
			last_sync_ms = now_ms;
			syncs++;
			if (!file.sync())
				sync_errors++;
		}
		return true;
	}

	// Writes up to max_parts chunks (or the last partial one) of what is left in
	// the FIFO, so the caller can spread the end of a recording over several calls.
	// Returns true when the FIFO is empty. A write error is kept in drain_ok().
	bool drain(FrameFifo &fifo, unsigned max_parts) {
		for (unsigned i = 0; i < max_parts; i++) {
			auto part = fifo.peek_partial();
			if (part.empty())
				return true;
			if (!write(part))
				drain_error = true;
			fifo.consume(part.size());
		}
		return fifo.peek_partial().empty();
	}

	bool drain_ok() const {
		return !drain_error;
	}

	// Writes everything left in the FIFO and closes the file
	bool finish(FrameFifo &fifo) {
		while (!drain(fifo, 64))
			;
		return finish_file() && drain_ok();
	}

	// Closes the file without writing what is left in the FIFO
	bool finish_file() {
		if (file_ready)
			return true; // not a recording: see discard_ready_file()
		return file.close();
	}

	std::string const &file_name() const {
		return name;
	}

	// N of rec-N.wav
	unsigned index() const {
		return file_index;
	}

	unsigned segment_number() const {
		return segment;
	}

	uint32_t segment_limit_bytes() const {
		return segment_limit;
	}

	// Bytes written in all segments of the recording
	uint64_t total_bytes() const {
		return bytes_before_segment + file.data_bytes();
	}

	unsigned sync_count() const {
		return syncs;
	}

	unsigned sync_error_count() const {
		return sync_errors;
	}

	// Highest N of rec-N*.wav in dir (0 if none), or nullopt if dir can't be opened
	static std::optional<unsigned> find_last_index(std::string const &dir) {
		unsigned last = 0;
		auto check = [&last](std::string_view fname) {
			if (fname.starts_with("rec-")) {
				auto n = strtoul(fname.data() + 4, nullptr, 10);
				if (n < MaxIndex) // ignore absurd numbers, they would wrap the counter
					last = std::max<unsigned>(last, n);
			}
		};
#if defined(__NEWLIB__)
		auto d = opendir(dir.c_str());
		if (!d)
			return std::nullopt;
		while (auto entry = readdir(d))
			check(entry->d_name);
		closedir(d);
#else
		std::error_code ec;
		std::filesystem::directory_iterator it{dir, ec};
		if (ec)
			return std::nullopt;
		for (auto const &entry : it)
			check(entry.path().filename().string());
#endif
		return last;
	}

private:
	bool is_dir_prepared(std::string const &dir) const {
		return next_index != 0 && dir == prepared_dir;
	}

	// Lists dir, or creates it if it can't be opened, unless that was done
	// already. Returns false if dir can't be used (no card).
	bool prepare_dir(std::string const &dir) {
		if (is_dir_prepared(dir))
			return true;
		auto last = find_last_index(dir);
		if (!last) {
			make_dir(dir);
			last = find_last_index(dir);
		}
		if (!last) {
			next_index = 0; // no card: try again later
			return false;
		}
		next_index = *last + 1;
		prepared_dir = dir;

		// An empty file left by prepare() before a power cut: use its name
		// again instead of leaving it, and one more, behind
		if (*last > 0) {
			auto path = path_in(dir, name_for(*last, 1));
			if (is_empty_recording(path) && std::remove(path.c_str()) == 0)
				next_index = *last;
		}
		return true;
	}

	// The handle of the prepared file no longer works (card removed or
	// swapped): forget the file, it may be on another card
	void drop_stale_file() {
		file.close(); // fails: nothing more is written
		file_ready = false;
		next_index = 0; // list the directory again
	}

	// Opens the first segment of the next free rec-N.wav (dir prepared)
	bool open_next(Config const &config) {
		cfg = config;
		frame_bytes = cfg.channels * WavFile::BytesPerSample;

		// Segments end on a frame and on a chunk boundary, so the next segment
		// starts with a whole frame and its chunks stay 32 KB aligned
		uint32_t step = std::lcm(FrameFifo::ChunkBytes, frame_bytes);
		segment_limit = std::min(cfg.max_segment_bytes, WavFile::MaxDataBytes) / step * step;
		if (segment_limit == 0)
			segment_limit = step;

		// Never overwrite a recording, also if the directory could not be listed
		file_index = next_index++;
		for (unsigned tries = 0; tries < MaxNameTries && exists(path_for(1)); tries++)
			file_index = next_index++;
		if (exists(path_for(1))) {
			next_index = 0; // list the directory again next time
			return false;
		}
		segment = 1;
		bytes_before_segment = 0;
		if (!open_segment()) {
			// e.g. no card: list the directory again next time, it may be another card
			next_index = 0;
			return false;
		}
		return true;
	}

	// The file prepare() made is still on the card that is mounted
	bool ready_file_ok() {
#if defined(__NEWLIB__)
		return file.sync(); // nothing to write: no card access, see prepare()
#else
		// A host keeps a deleted file's handle working: check the name
		std::error_code ec;
		return std::filesystem::exists(path_for(1), ec);
#endif
	}

	bool write(std::span<const uint8_t> data) {
		if (file.data_bytes() + data.size() > segment_limit) {
			bytes_before_segment += file.data_bytes();
			if (!file.close())
				return false;
			segment++;
			if (!open_segment())
				return false;
		}
		return file.write(data);
	}

	static std::string name_for(unsigned index, unsigned seg) {
		char fname[32];
		if (seg == 1)
			snprintf(fname, sizeof fname, "rec-%04u.wav", index);
		else
			snprintf(fname, sizeof fname, "rec-%04u-%02u.wav", index, seg);
		return fname;
	}

	std::string name_for(unsigned seg) const {
		return name_for(file_index, seg);
	}

	static std::string path_in(std::string const &dir, std::string const &name) {
		return dir.ends_with('/') ? dir + name : dir + "/" + name;
	}

	std::string path_for(unsigned seg) const {
		return path_in(cfg.dir, name_for(seg));
	}

	// One level, like mkdir: a missing parent (no card) is an error
	static void make_dir(std::string const &dir) {
#if defined(__NEWLIB__)
		mkdir(dir.c_str(), 0777);
#else
		std::error_code ec;
		std::filesystem::create_directory(dir, ec);
#endif
	}

	static bool exists(std::string const &path) {
		if (auto f = fopen(path.c_str(), "rb")) {
			fclose(f);
			return true;
		}
		return false;
	}

	bool open_segment() {
		// A segment of the same number left from elsewhere: skip its name
		for (unsigned tries = 0; segment > 1 && tries < MaxNameTries && exists(path_for(segment)); tries++)
			segment++;
		name = name_for(segment);
		auto path = path_for(segment);
		if (file.open(path.c_str(), cfg.channels, cfg.sample_rate))
			return true;
		std::remove(path.c_str()); // created, but without a whole header
		return false;
	}

	static constexpr std::array<uint8_t, 8> EmptyHead{'R', 'I', 'F', 'F', 0xFF, 0xFF, 0xFF, 0xFF};
	static constexpr unsigned MaxNameTries = 1000;
	static constexpr uint32_t CheckIntervalMs = 5000;
	static constexpr unsigned long MaxIndex = 1000000;

	Config cfg;
	WavFile file;
	std::string name;
	uint32_t frame_bytes = 0;
	uint32_t segment_limit = 0;
	unsigned next_index = 0;
	std::string prepared_dir;
	bool file_ready = false; // file is open, made by prepare(), no recording in it yet
	bool checked_once = false;
	bool last_failed = false; // the last prepare() failed: retry after CheckIntervalMs
	uint32_t last_check_ms = 0;
	unsigned file_index = 0;
	unsigned segment = 1;
	uint64_t bytes_before_segment = 0;
	uint32_t last_sync_ms = 0;
	unsigned syncs = 0;
	unsigned sync_errors = 0;
	bool drain_error = false;
};

} // namespace MetaModule::MRec

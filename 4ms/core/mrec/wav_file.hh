#pragma once
#include "wav/dr_wav.h"
#include <array>
#include <cstdint>
#include <cstdio>
#include <span>
#if defined(_WIN32)
#include <io.h> // _commit (VCV on Windows)
#else
#include <unistd.h>
#endif

namespace MetaModule::MRec
{

// A WAV file being recorded: 24-bit PCM, any number of channels. dr_wav writes
// the format: this class only sets it up for recording to the SD Card.
//
// - A JUNK chunk pads the header so the audio data starts 32 KB into the file.
//   Writes of 32 KB chunks then never cross a cluster (32 KB or larger on the
//   cards we use), so each is one disk write.
// - dr_wav writes to our FILE*, so sync() can fsync() it.
// - Until close(), the RIFF and data sizes say "unknown" (0xFFFFFFFF), as
//   streaming writers do. Rewriting them while recording would need a seek back
//   to the end of the file afterwards, which on FAT32 walks the whole cluster
//   chain. A file left unclosed (power loss, card removed) still has all data
//   up to the last sync(), and readers that accept an unknown size, dr_wav
//   among them, read it to the end of the file.
//
// Not copyable or movable: dr_wav keeps pointers to this object.
class WavFile {
public:
	static constexpr uint32_t HeaderBytes = 32 * 1024;
	static constexpr uint32_t BytesPerSample = 3;
	static constexpr uint32_t UnknownSize = 0xFFFFFFFF;

	// Largest data size that still fits in a FAT32 file and the 32-bit RIFF size
	static constexpr uint32_t MaxDataBytes = 0xFFFFFFFFu - HeaderBytes - 1;

	WavFile() = default;
	WavFile(WavFile const &) = delete;
	WavFile &operator=(WavFile const &) = delete;

	~WavFile() {
		close();
	}

	bool open(char const *path, unsigned num_channels, unsigned sample_rate) {
		close();
		f = fopen(path, "wb");
		if (!f)
			return false;
		setvbuf(f, nullptr, _IONBF, 0);
		write_error = false;

		drwav_data_format format{};
		format.container = drwav_container_riff;
		format.format = DR_WAVE_FORMAT_PCM;
		format.channels = num_channels;
		format.sampleRate = sample_rate;
		format.bitsPerSample = BytesPerSample * 8;

		// dr_wav keeps this pointer until drwav_uninit()
		junk = {};
		junk.type = drwav_metadata_type_unknown;
		junk.data.unknown.id[0] = 'J';
		junk.data.unknown.id[1] = 'U';
		junk.data.unknown.id[2] = 'N';
		junk.data.unknown.id[3] = 'K';
		junk.data.unknown.chunkLocation = drwav_metadata_location_top_level;
		junk.data.unknown.dataSizeInBytes = JunkBytes;
		junk.data.unknown.pData = const_cast<uint8_t *>(Zeros.data());

		wav_open = drwav_init_write_with_metadata(&wav, &format, on_write, on_seek, this, nullptr, &junk, 1);
		bool ok = wav_open && !write_error && wav.dataChunkDataPos == HeaderBytes && mark_size_unknown() && sync();
		if (!ok)
			abandon();
		return ok;
	}

	bool is_open() const {
		return f != nullptr;
	}

	uint32_t data_bytes() const {
		return wav_open ? uint32_t(wav.dataChunkDataSize) : last_data_bytes;
	}

	bool write(std::span<const uint8_t> data) {
		if (!wav_open)
			return false;
		return drwav_write_raw(&wav, data.size(), data.data()) == data.size() && !write_error;
	}

	// Makes the data written so far survive a power loss
	bool sync() {
		if (!f)
			return false;
		bool ok = fflush(f) == 0;
#if defined(_WIN32)
		ok = _commit(_fileno(f)) == 0 && ok;
#else
		ok = fsync(fileno(f)) == 0 && ok;
#endif
		return ok;
	}

	// dr_wav writes the pad byte and the real sizes
	bool close() {
		if (!f)
			return true;
		bool ok = true;
		if (wav_open) {
			last_data_bytes = uint32_t(wav.dataChunkDataSize);
			ok = drwav_uninit(&wav) == DRWAV_SUCCESS && !write_error;
			wav_open = false;
		}
		ok = fclose(f) == 0 && ok;
		f = nullptr;
		return ok;
	}

private:
	// RIFF header (12) + fmt chunk (8 + 16) + JUNK header (8) + data header (8)
	static constexpr uint32_t JunkBytes = HeaderBytes - 12 - 24 - 8 - 8;
	static constexpr std::array<uint8_t, JunkBytes> Zeros{};

	static size_t on_write(void *user, void const *data, size_t bytes) {
		auto self = static_cast<WavFile *>(user);
		auto n = fwrite(data, 1, bytes, self->f);
		if (n != bytes)
			self->write_error = true;
		return n;
	}

	static drwav_bool32 on_seek(void *user, int offset, drwav_seek_origin origin) {
		auto self = static_cast<WavFile *>(user);
		return fseek(self->f, offset, origin == drwav_seek_origin_start ? SEEK_SET : SEEK_CUR) == 0;
	}

	// The sizes dr_wav wrote at the start are for an empty file
	bool mark_size_unknown() {
		uint32_t unknown = UnknownSize;
		bool ok = fseek(f, 4, SEEK_SET) == 0 && fwrite(&unknown, 4, 1, f) == 1;
		ok = ok && fseek(f, HeaderBytes - 4, SEEK_SET) == 0 && fwrite(&unknown, 4, 1, f) == 1;
		ok = ok && fseek(f, HeaderBytes, SEEK_SET) == 0;
		return ok;
	}

	void abandon() {
		if (wav_open) {
			// Without onWrite, drwav_uninit() writes nothing more, but then it
			// frees pMetadata, which is ours
			wav.onWrite = nullptr;
			wav.pMetadata = nullptr;
			drwav_uninit(&wav);
			wav_open = false;
		}
		fclose(f);
		f = nullptr;
	}

	FILE *f = nullptr;
	drwav wav{};
	drwav_metadata junk{};
	bool wav_open = false;
	bool write_error = false;
	uint32_t last_data_bytes = 0;
};

} // namespace MetaModule::MRec

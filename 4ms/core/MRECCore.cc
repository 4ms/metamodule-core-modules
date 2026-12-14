#include "CoreModules/SmartCoreProcessor.hh"
#include "CoreModules/async_thread.hh"
#include "CoreModules/register_module.hh"
#include "info/MREC_info.hh"
#include "mrec/disk_writer.hh"
#include "mrec/frame_fifo.hh"
#include "mrec/level_meters.hh"
#include "system/time.hh"
#include "util/edge_detector.hh"
#include "util/schmitt_trigger.hh"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <utility>

namespace MetaModule
{

// Proof of concept of a multitrack recorder: records up to 16 inputs into one
// 24-bit WAV file on the SD Card.
//
// The audio thread puts frames into a FrameFifo, and the async (disk) thread
// writes them out in 32 KB chunks.
class MRECCore : public SmartCoreProcessor<MRECInfo> {
	using enum MRECInfo::Elem;

	// Who changes what:
	//   Armed -> Capturing, Capturing -> Stopping, Error -> Stopping: audio thread (button, gate)
	//   Armed <-> Configuring, Capturing -> Error, Stopping -> Armed: disk thread
	enum class State : uint8_t { Armed, Configuring, Capturing, Stopping, Error };
	enum class Message : uint8_t { None, NoMemory, NoBuffer, CannotOpen, WriteError, CloseError };

public:
	static constexpr unsigned MaxChannels = 16;

	MRECCore() {
		disk_thread.start([this]() { async_process(); });
	}

	~MRECCore() {
		// Stopping the async task doesn't wait for a call that is running on the
		// other core, which can take milliseconds here (writing a chunk): wait
		// for it before touching the file
		shutting_down.store(true);
		disk_thread.stop();
		while (disk_busy.load())
			;

		// Module removed while recording: keep what was recorded
		auto s = state.load();
		if (s == State::Capturing || s == State::Stopping) {
			fifo.publish(); // audio is stopped, so this thread may act as the producer
			finish_recording();
		}
	}

	void update() override {
		bool pressed = rec_button.update(getState<RecordButton>() == MomentaryButton::State_t::PRESSED);
		rec_gate.process(getInput<RecGateIn>().value_or(0.f));

		// The button toggles, the gate records while it is high
		if (pressed)
			toggle_recording();
		if (rec_gate.just_went_high())
			request_start();
		if (rec_gate.just_went_low())
			request_stop();
		if (start_pending)
			try_start();

		// Relaxed: the transitions after which audio touches the FIFO (Armed ->
		// Capturing) are made here with compare_exchange, which orders them
		auto s = state.load(std::memory_order_relaxed);

		// Inputs are needed only to record, or for the meters if they are on
		// screen (to set levels before recording). Otherwise nothing to do.
		// Only the channels in use (armed_channels follows the Channels alt param).
		bool capturing = s == State::Capturing;
		if (capturing || meters.is_visible()) {
			unsigned n = armed_channel_count();
			auto in = read_inputs(n);
			meters.add_frame(std::span{in}.first(n));
			if (capturing)
				capture_frame(in, n);
		}

		// Lights and the gate out only when something changes (and for blinking)
		if (s != shown_state || (s == State::Error && (++blink_count & 0x3FF) == 0)) {
			shown_state = s;
			update_lights(s);
		} else if (s == State::Capturing && fifo.dropped_frames() && !shown_dropped) {
			shown_dropped = true;
			update_lights(s);
		}
	}

	void update_lights(State s) {
		setOutput<RecOut>(s == State::Capturing ? 5.f : 0.f);
		if (s != State::Capturing)
			shown_dropped = false;

		switch (s) {
			case State::Capturing:
				setLED<RecordButton>(fifo.dropped_frames() ? Orange : Red);
				break;
			case State::Stopping:
				setLED<RecordButton>(Yellow);
				break;
			case State::Error:
				setLED<RecordButton>(blink() ? Red : Off);
				break;
			default:
				setLED<RecordButton>(Off);
				break;
		}
	}

	void set_samplerate(float sr) override {
		sample_rate.store(sr, std::memory_order_relaxed);
	}

	size_t get_display_text(int display_id, std::span<char> text) override {
		if (display_id == display_idx<StatusDisplay>)
			return status_text(text);
		if (display_id == display_idx<FileDisplay>)
			return file_text(text);
		return 0;
	}

	void show_graphic_display(int display_id, std::span<uint32_t> pixels, unsigned width, lv_obj_t *) override {
		if (display_id == display_idx<MetersDisplay>)
			meters.show(pixels, width);
	}

	bool draw_graphic_display(int display_id) override {
		if (display_id != display_idx<MetersDisplay>)
			return false;
		auto s = state.load(std::memory_order_acquire);
		auto ch_idx = std::min<unsigned>(getState<ChannelsAltParam>(), ChannelChoices.size() - 1);
		return meters.draw({
			.channels = ChannelChoices[ch_idx],
			.recording = s == State::Capturing,
			.buffer_fill = s == State::Capturing ? fifo.fill() : 0.f,
			.frames_dropped = fifo.dropped_frames() > 0,
			.now_ms = System::get_ticks(),
		});
	}

	void hide_graphic_display(int display_id) override {
		if (display_id == display_idx<MetersDisplay>)
			meters.hide();
	}

private:
	void toggle_recording() {
		auto s = state.load(std::memory_order_acquire);
		if (start_pending || s == State::Capturing || s == State::Error)
			request_stop(); // also cancels a start not made yet, or clears an error
		else
			request_start();
	}

	// Starts as soon as possible (see try_start). After an error: clears it first.
	void request_start() {
		auto s = state.load(std::memory_order_acquire);
		if (s == State::Capturing)
			return;
		if (s == State::Error)
			state.compare_exchange_strong(s, State::Stopping);
		start_pending = true;
	}

	void request_stop() {
		start_pending = false;
		auto s = state.load(std::memory_order_acquire);
		if (s == State::Capturing || s == State::Error) {
			fifo.publish(); // everything recorded so far, also the last partial chunk
			state.compare_exchange_strong(s, State::Stopping);
		}
	}

	unsigned armed_channel_count() const {
		return armed_channels.load(std::memory_order_relaxed);
	}

	// Starts when the disk thread has the FIFO ready (not right after the
	// module is created, while it resizes the FIFO or saves the previous file)
	void try_start() {
		// Acquire: pairs with the release in configure_fifo(), so armed_channels
		// is the one set for this FIFO (0 when there is no buffer)
		if (state.load(std::memory_order_acquire) != State::Armed || armed_channel_count() == 0)
			return;
		auto s = State::Armed;
		if (state.compare_exchange_strong(s, State::Capturing)) {
			start_pending = false;
			message = Message::None;
			last_dropped = 0;
			sync_failed = false;
		}
	}

	// The first n inputs, scaled so 5V is full scale (1.0), as in the WAV player
	std::array<float, MaxChannels> read_inputs(unsigned n) {
		std::array<float, MaxChannels> in; // only the first n are used
		[&]<size_t... I>(std::index_sequence<I...>) {
			((I < n ? (in[I] = getInput<static_cast<MRECInfo::Elem>(static_cast<unsigned>(In1) + I)>().value_or(0.f) *
							   (1.f / 5.f))
					: 0.f),
			 ...);
		}(std::make_index_sequence<MaxChannels>{});
		return in;
	}

	void capture_frame(std::array<float, MaxChannels> const &in, unsigned n) {
		// Straight into the FIFO, unless the frame would wrap around its end
		if (auto slot = fifo.frame_slot()) {
			to_24bit(in, n, slot);
			fifo.commit_slot();
		} else {
			std::array<uint8_t, MaxChannels * 3> frame;
			to_24bit(in, n, frame.data());
			fifo.push(frame.data());
		}
	}

	// Clamp and convert with a plain float-to-int conversion (rounds toward
	// zero): std::lrint is a library call for each sample here
	// __restrict: out (bytes) could alias anything, which stops the vectorizer
	static void to_24bit(std::array<float, MaxChannels> const &in_arr, unsigned n, uint8_t *__restrict out) {
		float const *__restrict in = in_arr.data();
		for (unsigned ch = 0; ch < n; ch++) {
			auto v = std::clamp(in[ch] * 8388607.f, -8388607.f, 8388607.f);
			auto s = static_cast<int32_t>(v);
			out[ch * 3 + 0] = s & 0xFF;
			out[ch * 3 + 1] = (s >> 8) & 0xFF;
			out[ch * 3 + 2] = (s >> 16) & 0xFF;
		}
	}

	// Runs in the async thread
	void async_process() {
		// For the destructor: it waits while this runs
		disk_busy.store(true);
		if (!shutting_down.load())
			disk_step();
		disk_busy.store(false);
	}

	void disk_step() {
		auto now = System::get_ticks();

		switch (state.load(std::memory_order_acquire)) {
			case State::Armed:
				configure_fifo();
				prepare_file(now);
				break;

			case State::Capturing:
				if (!writer.is_recording() && !start_file(now)) {
					fail(Message::CannotOpen);
					break;
				}
				max_fill_bytes = std::max(max_fill_bytes, fifo.bytes_available());
				window_fill_bytes = std::max(window_fill_bytes, fifo.bytes_available());
				if (now - last_report_ms >= ReportIntervalMs) {
					last_report_ms = now;
					printf("MREC: rec-%04u at %u s, %u MB written, max buffer %u KB in the last %u s, %u dropped\n",
						   unsigned(file_index),
						   unsigned(fifo.total_frames() / std::lround(sample_rate.load(std::memory_order_relaxed))),
						   unsigned(writer.total_bytes() >> 20),
						   unsigned(window_fill_bytes / 1024),
						   unsigned(ReportIntervalMs / 1000),
						   unsigned(fifo.dropped_frames()));
					window_fill_bytes = 0;
				}
				if (!writer.process(fifo, MaxChunksPerCall, now))
					fail(Message::WriteError);
				if (writer.sync_error_count())
					sync_failed = true;
				file_segment = writer.segment_number();
				break;

			case State::Stopping:
				// What is left in the FIFO goes out over several calls, like while
				// recording, so other modules' async tasks keep running meanwhile
				if (!stop_step(now))
					break;
				// Empty the FIFO for the next recording, also after an error
				fifo.reset(fifo.capacity_bytes(), fifo.frame_bytes());
				state.store(State::Armed, std::memory_order_release);
				break;

			case State::Configuring:
			case State::Error:
				break;
		}
	}

	// Creates the directory and the next file before recording starts, see DiskWriter::prepare()
	void prepare_file(uint32_t now) {
		bool was_ready = writer.has_ready_file();
		if (writer.prepare(file_config(), now) && writer.has_ready_file() && !was_ready)
			printf("MREC: %s/%s ready in %u ms, %u ch\n",
				   RecordingDir,
				   writer.file_name().c_str(),
				   unsigned(System::get_ticks() - now),
				   armed_channel_count());
	}

	MRec::DiskWriter::Config file_config() const {
		MRec::DiskWriter::Config cfg;
		cfg.dir = RecordingDir;
		cfg.channels = armed_channel_count();
		cfg.sample_rate = std::lround(sample_rate.load(std::memory_order_relaxed));
		return cfg;
	}

	bool start_file(uint32_t now) {
		if (!writer.start(file_config(), now))
			return false;
		file_index = writer.index();
		last_report_ms = now;
		window_fill_bytes = 0;
		return true;
	}

	// Creates the file if recording stopped before the disk thread got to it (but
	// not after an error). Returns false if there is nothing to write.
	bool open_late_file(uint32_t now) {
		if (writer.is_recording())
			return true;
		if (message != Message::None || fifo.bytes_available() == 0)
			return false;
		if (!start_file(now)) {
			message = Message::CannotOpen;
			return false;
		}
		return true;
	}

	// One step of stopping: returns true when the file is closed (or there was none)
	bool stop_step(uint32_t now) {
		if (!open_late_file(now))
			return true;
		if (!writer.drain(fifo, MaxChunksPerCall))
			return false;
		close_file();
		return true;
	}

	// All at once, for the destructor
	void finish_recording() {
		if (!open_late_file(System::get_ticks()))
			return;
		while (!writer.drain(fifo, MaxChunksPerCall))
			;
		close_file();
	}

	void close_file() {
		bool ok = writer.finish_file() && writer.drain_ok();
		if (!ok)
			message = Message::CloseError;
		if (writer.sync_error_count())
			sync_failed = true;
		last_dropped = fifo.dropped_frames();
		printf("MREC: rec-%04u closed, %u ch, %u frames, %u dropped, max buffer %u/%u KB, %u syncs (%u failed)%s\n",
			   unsigned(file_index),
			   armed_channel_count(),
			   unsigned(fifo.total_frames()),
			   unsigned(fifo.dropped_frames()),
			   unsigned(max_fill_bytes / 1024),
			   unsigned(fifo.capacity_bytes() / 1024),
			   writer.sync_count(),
			   writer.sync_error_count(),
			   message == Message::CloseError ? ", close error" : "");
		max_fill_bytes = 0;
	}

	void configure_fifo() {
		unsigned channels = ChannelChoices[std::min<unsigned>(getState<ChannelsAltParam>(), ChannelChoices.size() - 1)];
		uint32_t bytes =
			BufferMBChoices[std::min<unsigned>(getState<BufferSizeAltParam>(), BufferMBChoices.size() - 1)] * 1024 * 1024;

		// What was asked for, not what we got: after a fallback, don't retry
		// the failed size on every call
		if (channels == configured_channels && bytes == configured_bytes)
			return;

		auto s = State::Armed;
		if (!state.compare_exchange_strong(s, State::Configuring))
			return; // recording just started

		configured_channels = channels;
		configured_bytes = bytes;
		if (fifo.reset(bytes, channels * 3)) {
			armed_channels.store(channels, std::memory_order_relaxed);
			message = Message::None;
		} else if (fifo.reset(BufferMBChoices[0] * 1024 * 1024, channels * 3)) {
			// Not enough memory: fall back to the smallest buffer
			armed_channels.store(channels, std::memory_order_relaxed);
			message = Message::NoMemory;
		} else {
			armed_channels.store(0, std::memory_order_relaxed); // no buffer: recording can't start
			message = Message::NoBuffer;
		}
		state.store(State::Armed, std::memory_order_release);
	}

	void fail(Message m) {
		printf("MREC: rec-%04u stopped: %s\n", unsigned(file_index), m == Message::CannotOpen ? "cannot create file" : "write error");
		writer.finish_file();
		message = m;
		auto s = State::Capturing;
		state.compare_exchange_strong(s, State::Error);
	}

	bool blink() {
		return (System::get_ticks() / 250) & 1;
	}

	size_t status_text(std::span<char> text) {
		auto s = state.load(std::memory_order_acquire);
		float sr = sample_rate.load(std::memory_order_relaxed);
		unsigned secs = sr > 0 ? unsigned(fifo.total_frames() / sr) : 0;
		int n = 0;

		switch (s) {
			case State::Capturing:
				n = snprintf(text.data(),
							 text.size(),
							 "REC %u:%02u buf %u%%",
							 secs / 60,
							 secs % 60,
							 unsigned(fifo.fill() * 100.f));
				break;
			case State::Stopping:
				n = snprintf(text.data(), text.size(), "Saving...");
				break;
			case State::Error:
				n = snprintf(text.data(), text.size(), "%s", message_text());
				break;
			default:
				if (message != Message::None)
					n = snprintf(text.data(), text.size(), "%s", message_text());
				else
					n = snprintf(text.data(), text.size(), "Ready, %u ch", armed_channel_count());
				break;
		}
		return std::clamp<int>(n, 0, text.size());
	}

	size_t file_text(std::span<char> text) {
		int n = 0;
		if (file_index == 0)
			n = snprintf(text.data(), text.size(), "%s", RecordingDir);
		else if (auto dropped = shown_dropped_frames())
			n = snprintf(text.data(), text.size(), "rec-%04u: %u frames lost", unsigned(file_index), unsigned(dropped));
		else if (sync_failed)
			n = snprintf(text.data(), text.size(), "rec-%04u: sync failed", unsigned(file_index));
		else if (file_segment > 1)
			n = snprintf(text.data(), text.size(), "rec-%04u-%02u.wav", unsigned(file_index), unsigned(file_segment));
		else
			n = snprintf(text.data(), text.size(), "rec-%04u.wav", unsigned(file_index));
		return std::clamp<int>(n, 0, text.size());
	}

	// While recording the live count, afterwards the count of the last recording
	uint32_t shown_dropped_frames() const {
		return state.load(std::memory_order_relaxed) == State::Capturing ? fifo.dropped_frames() : last_dropped.load();
	}

	char const *message_text() const {
		switch (message) {
			case Message::NoMemory:
				return "Low memory: 1MB buffer";
			case Message::NoBuffer:
				return "No memory for a buffer";
			case Message::CannotOpen:
				return "Can't create file";
			case Message::WriteError:
				return "Disk write error";
			case Message::CloseError:
				return "Error saving file";
			default:
				return "";
		}
	}

	// newlib: MetaModule firmware. Elsewhere (simulator, VCV) the host's stdio
	// does not know the MetaModule volumes, so use the working directory.
#if defined(__NEWLIB__)
	static constexpr char const *RecordingDir = "sdc:/recordings";
#else
	static constexpr char const *RecordingDir = "recordings";
#endif
	static constexpr unsigned MaxChunksPerCall = 8;
	static constexpr uint32_t ReportIntervalMs = 30000; // POC: progress on the console
	static constexpr std::array<unsigned, 5> ChannelChoices{1, 2, 4, 8, 16};
	static constexpr std::array<unsigned, 4> BufferMBChoices{1, 2, 4, 8};

	static constexpr std::array<float, 3> Red = {1.f, 0.f, 0.f};
	static constexpr std::array<float, 3> Orange = {1.f, 0.5f, 0.1f};
	static constexpr std::array<float, 3> Yellow = {0.9f, 0.8f, 0.f};
	static constexpr std::array<float, 3> Off = {0.f, 0.f, 0.f};

	std::atomic<State> state{State::Armed};
	std::atomic<Message> message{Message::None};
	std::atomic<unsigned> file_index{0};
	std::atomic<unsigned> file_segment{1};

	// Changed by the disk thread only in Configuring (published by the release
	// store of Armed), also read by audio for the meters: relaxed atomic
	std::atomic<unsigned> armed_channels{0};
	bool start_pending = false; // audio thread only
	std::atomic<bool> disk_busy{false};		// the async task is running
	std::atomic<bool> shutting_down{false}; // destructor started
	std::atomic<uint32_t> last_dropped{0};	// of the last recording, for the display
	std::atomic<bool> sync_failed{false};	// an fsync failed in this recording
	unsigned configured_channels = 0;		// disk thread only: what configure_fifo was asked for
	uint32_t configured_bytes = 0;			// disk thread only
	State shown_state = State::Configuring; // audio thread only: lights last set for this state
	bool shown_dropped = false;				// audio thread only
	unsigned blink_count = 0;				// audio thread only
	uint32_t max_fill_bytes = 0;	// disk thread only
	uint32_t window_fill_bytes = 0; // disk thread only
	uint32_t last_report_ms = 0;	// disk thread only

	std::atomic<float> sample_rate{48000.f}; // set by the audio side, read by the disk thread

	MRec::FrameFifo fifo;
	MRec::LevelMeters meters;
	MRec::DiskWriter writer;

	RisingEdgeDetector rec_button;
	cpputil::SchmittTrigger rec_gate{0.2f, 0.5f};

	AsyncThread disk_thread{this};

	static inline bool was_registered = register_module<MRECCore, MRECInfo>("4msCompany");
};

} // namespace MetaModule

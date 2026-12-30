// DATV-TX for OBS - transport stream muxer with a paced, constant-rate sender
// SPDX-License-Identifier: GPL-3.0-or-later
//
// OBS's encoded picture and sound go in as they come; a sender thread sends 188-byte packets at exactly the channel
// rate, 7 to a UDP datagram, filling gaps with null packets. Each PCR is the packet's own ideal send time, so the
// receiver's clock follows the PC's clock exactly (DATV-TX measures +-19 ns). PAT, PMT, SDT and PCR-only packets
// go in the place of null packets, so they cost nothing when there is padding.
#pragma once

#include "eit.hpp"

#include <atomic>
#include <ctime>
#include <memory>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace datvtx {

constexpr uint8_t kStreamTypeH264 = 0x1B, kStreamTypeHevc = 0x24, kStreamTypeAv1 = 0x06;   // AV1: private data, as FFmpeg

int av1_obu_type_at(const uint8_t *p, size_t len, size_t at);
size_t av1_obu_end(const uint8_t *p, size_t len, size_t at);
bool av1_has_obu(const uint8_t *p, size_t len, int type);

struct MuxConfig {
	double bps = 440000;               // channel TS rate, bit/s
	int video_pid = 256, audio_pid = 257, pmt_pid = 4095;
	int service_id = 1, ts_id = 4095, network_id = 1;
	std::string service_name = "DATV", provider = "DATV-TX";
	uint8_t video_type = kStreamTypeH264;
	bool has_audio = true;
	int audio_rate = 48000, audio_channels = 2;
	int pcr_ms = 20, pat_ms = 100, sdt_ms = 1000;
	int guide_ms = 1000;               // programme guide and time, how often
	int delay_ms = 1000;               // how far the stream runs ahead of the decoder
};

struct MuxStats {
	uint64_t packets = 0, nulls = 0, pcrs = 0;
	uint64_t guide = 0;                // guide (EIT/TDT) packets sent
	uint64_t dropped = 0, drop_events = 0;   // pictures dropped because the channel was overfull
	uint64_t late = 0;                 // PES that started after their decode time (too much data for the channel)
	double queue_ms = 0;               // data waiting, in ms of channel time
	double video_kbps = 0, audio_kbps = 0;
	double seconds = 0;
};

class TsMux {
public:
	using Sink = std::function<void(const uint8_t *data, size_t len)>;

	TsMux() = default;
	~TsMux() { stop(); }
	TsMux(const TsMux &) = delete;
	TsMux &operator=(const TsMux &) = delete;

	void start(const MuxConfig &cfg, Sink sink);
	void stop();
	bool running() const { return running_; }

	/// One encoded picture (Annex B). Times are system time in microseconds (OBS's sys_dts_usec). header = the
	/// encoder's parameter sets, put in front of every keyframe.
	void push_video(const uint8_t *data, size_t len, int64_t pts_us, int64_t dts_us, bool keyframe, const uint8_t *header,
			size_t header_len);
	/// One raw AAC frame (no ADTS), system time in microseconds.
	void push_audio(const uint8_t *data, size_t len, int64_t pts_us);

	/// Lip sync: sound later (+) or earlier (-) than the picture, ms. Takes effect at once.
	void set_audio_offset_ms(int ms) { audio_offset_ms_ = ms; }
	/// Programme guide entry (UTF-8); both blank = no guide. Can change while running.
	void set_guide(const std::string &title, const std::string &text);
	/// For tests: the UTC clock the guide uses.
	std::function<time_t()> utc_clock = [] { return time(nullptr); };

	MuxStats stats();

	/// For tests: build the next n packets as if at times t0_ns + k * packet time (no thread, no sleeping).
	void build_for_test(uint64_t t0_ns, int n, std::vector<uint8_t> &out);
	void configure_for_test(const MuxConfig &cfg) { cfg_ = cfg; init_tables(); }

	static uint32_t crc32(const uint8_t *p, size_t n);

private:
	struct Pes {
		std::vector<uint8_t> data;
		size_t off = 0;
		int64_t dts90 = 0;    // decode time, 90 kHz (not wrapped)
		int pid = 0;
	};

	void run();
	void build_packet(uint64_t t_ns, uint8_t *p);
	void init_tables();
	void table_packet(uint8_t *p, int pid, const std::vector<uint8_t> &section, uint8_t &cc);
	void flush_audio_locked();
	int64_t to90(int64_t us) const { return (us + (int64_t)cfg_.delay_ms * 1000) * 9 / 100; }

	MuxConfig cfg_;
	Sink sink_;
	std::thread thread_;
	std::atomic<bool> running_{false};
	std::atomic<int> audio_offset_ms_{0};

	std::mutex m_;
	std::deque<Pes> video_q_, audio_q_;
	size_t queued_bytes_ = 0;
	bool dropping_ = false;
	uint64_t n_dropped_ = 0, n_drop_events_ = 0;

	// sound waiting to fill a PES (several AAC frames per PES: one frame each would waste most of a packet)
	std::vector<uint8_t> audio_acc_;
	int64_t audio_acc_pts_us_ = 0;
	int audio_acc_frames_ = 0;

	std::vector<uint8_t> pat_, pmt_, sdt_, sdt_pf_;   // sdt_pf_: marked as having a guide
	std::unique_ptr<Guide> guide_;
	std::deque<TsPacket> guide_q_;
	std::atomic<bool> guide_on_{false};
	uint64_t next_guide_ns_ = 0, n_guide_ = 0;
	std::string guide_title_, guide_text_;
	uint8_t cc_pat_ = 0, cc_pmt_ = 0, cc_sdt_ = 0, cc_video_ = 0, cc_audio_ = 0;
	uint64_t next_pat_ns_ = 0, next_sdt_ns_ = 0, next_pcr_ns_ = 0;
	int pending_pmt_ = 0;   // PMT goes right after each PAT

	// statistics
	uint64_t n_packets_ = 0, n_nulls_ = 0, n_pcrs_ = 0, n_late_ = 0;
	uint64_t video_bytes_ = 0, audio_bytes_ = 0;
	uint64_t t0_ns_ = 0;
};

} // namespace datvtx

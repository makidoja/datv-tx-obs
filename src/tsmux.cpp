// DATV-TX for OBS - transport stream muxer with a paced, constant-rate sender
// SPDX-License-Identifier: GPL-3.0-or-later
#include "tsmux.hpp"

#include <util/platform.h>
#include <util/threading.h>

#include <algorithm>
#include <cstring>

namespace datvtx {

static const int kAacRates[] = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350};

uint32_t TsMux::crc32(const uint8_t *p, size_t n)
{
	uint32_t c = 0xFFFFFFFFu;
	for (size_t i = 0; i < n; i++) {
		c ^= (uint32_t)p[i] << 24;
		for (int k = 0; k < 8; k++)
			c = (c & 0x80000000u) ? (c << 1) ^ 0x04C11DB7u : (c << 1);
	}
	return c;
}

static void put_crc(std::vector<uint8_t> &s)
{
	uint32_t c = TsMux::crc32(s.data(), s.size());
	s.push_back((uint8_t)(c >> 24));
	s.push_back((uint8_t)(c >> 16));
	s.push_back((uint8_t)(c >> 8));
	s.push_back((uint8_t)c);
}

/// Sets the section_length (bytes 1-2) once the section is complete except for its CRC.
static void set_len(std::vector<uint8_t> &s)
{
	size_t len = s.size() - 3 + 4;  // after the length field, including the CRC
	s[1] = (uint8_t)((s[1] & 0xF0) | ((len >> 8) & 0x0F));
	s[2] = (uint8_t)(len & 0xFF);
}

void TsMux::init_tables()
{
	// PAT
	pat_ = {0x00, 0xB0, 0x00, (uint8_t)(cfg_.ts_id >> 8), (uint8_t)cfg_.ts_id, 0xC1, 0x00, 0x00,
		(uint8_t)(cfg_.service_id >> 8), (uint8_t)cfg_.service_id, (uint8_t)(0xE0 | (cfg_.pmt_pid >> 8)), (uint8_t)cfg_.pmt_pid};
	set_len(pat_);
	put_crc(pat_);

	// PMT: PCR on the video PID
	pmt_ = {0x02, 0xB0, 0x00, (uint8_t)(cfg_.service_id >> 8), (uint8_t)cfg_.service_id, 0xC1, 0x00, 0x00,
		(uint8_t)(0xE0 | (cfg_.video_pid >> 8)), (uint8_t)cfg_.video_pid, 0xF0, 0x00};
	pmt_.insert(pmt_.end(), {cfg_.video_type, (uint8_t)(0xE0 | (cfg_.video_pid >> 8)), (uint8_t)cfg_.video_pid, 0xF0, 0x00});
	if (cfg_.has_audio)
		pmt_.insert(pmt_.end(), {0x0F, (uint8_t)(0xE0 | (cfg_.audio_pid >> 8)), (uint8_t)cfg_.audio_pid, 0xF0, 0x00});
	set_len(pmt_);
	put_crc(pmt_);

	// SDT (actual): service descriptor with the provider and the callsign
	std::string prov = cfg_.provider.substr(0, 40), name = cfg_.service_name.substr(0, 40);
	std::vector<uint8_t> desc = {0x48, 0, 0x01, (uint8_t)prov.size()};
	desc.insert(desc.end(), prov.begin(), prov.end());
	desc.push_back((uint8_t)name.size());
	desc.insert(desc.end(), name.begin(), name.end());
	desc[1] = (uint8_t)(desc.size() - 2);
	sdt_ = {0x42, 0xF0, 0x00, (uint8_t)(cfg_.ts_id >> 8), (uint8_t)cfg_.ts_id, 0xC1, 0x00, 0x00,
		(uint8_t)(cfg_.network_id >> 8), (uint8_t)cfg_.network_id, 0xFF,
		(uint8_t)(cfg_.service_id >> 8), (uint8_t)cfg_.service_id, 0xFC,
		(uint8_t)(0x80 | ((desc.size() >> 8) & 0x0F)), (uint8_t)desc.size()};   // running, not scrambled
	sdt_.insert(sdt_.end(), desc.begin(), desc.end());
	set_len(sdt_);
	sdt_pf_ = sdt_;
	sdt_pf_[13] |= 0x01;   // EIT_present_following_flag
	put_crc(sdt_);
	put_crc(sdt_pf_);

	// the guide keeps its title and text across a restart
	std::lock_guard<std::mutex> l(m_);
	guide_ = std::make_unique<Guide>(cfg_.service_id, cfg_.ts_id, cfg_.network_id);
	guide_->set(guide_title_, guide_text_);
	guide_q_.clear();
	next_guide_ns_ = 0;
	guide_on_ = guide_->active();
}

void TsMux::set_guide(const std::string &title, const std::string &text)
{
	std::lock_guard<std::mutex> l(m_);
	guide_title_ = title;
	guide_text_ = text;
	if (guide_ && guide_->set(title, text)) {
		guide_q_.clear();      // the new text goes out next
		next_guide_ns_ = 0;
	}
	guide_on_ = guide_ && guide_->active();
}

void TsMux::table_packet(uint8_t *p, int pid, const std::vector<uint8_t> &section, uint8_t &cc)
{
	p[0] = 0x47;
	p[1] = (uint8_t)(0x40 | (pid >> 8));
	p[2] = (uint8_t)pid;
	p[3] = (uint8_t)(0x10 | (cc & 0x0F));
	cc = (uint8_t)((cc + 1) & 0x0F);
	p[4] = 0;  // pointer field
	size_t n = std::min(section.size(), (size_t)183);
	memcpy(p + 5, section.data(), n);
	memset(p + 5 + n, 0xFF, 183 - n);
}

static void write_ts90(uint8_t *b, uint8_t prefix, int64_t t)
{
	uint64_t v = (uint64_t)t & 0x1FFFFFFFFull;
	b[0] = (uint8_t)((prefix << 4) | (((v >> 30) & 7) << 1) | 1);
	b[1] = (uint8_t)(v >> 22);
	b[2] = (uint8_t)((((v >> 15) & 0x7F) << 1) | 1);
	b[3] = (uint8_t)(v >> 7);
	b[4] = (uint8_t)(((v & 0x7F) << 1) | 1);
}

// ------------------------------------------------------------------ input

// ---- AV1 OBUs (low-overhead format: header, optional extension, leb128 size)

static bool av1_obu_at(const uint8_t *p, size_t len, size_t at, int &type, size_t &end)
{
	if (at >= len)
		return false;
	uint8_t h = p[at];
	type = (h >> 3) & 15;
	size_t j = at + 1 + ((h >> 2) & 1);
	if (!(h & 2)) {   // no size field: the OBU runs to the end
		end = len;
		return j <= len;
	}
	uint64_t size = 0;
	for (int n = 0; n < 8; n++) {
		if (j >= len)
			return false;
		uint8_t b = p[j++];
		size |= (uint64_t)(b & 0x7F) << (7 * n);
		if (!(b & 0x80))
			break;
	}
	if (j + size > len)
		return false;
	end = j + (size_t)size;
	return true;
}

int av1_obu_type_at(const uint8_t *p, size_t len, size_t at)
{
	int t;
	size_t e;
	return av1_obu_at(p, len, at, t, e) ? t : -1;
}

size_t av1_obu_end(const uint8_t *p, size_t len, size_t at)
{
	int t;
	size_t e;
	return av1_obu_at(p, len, at, t, e) ? e : len;
}

bool av1_has_obu(const uint8_t *p, size_t len, int type)
{
	size_t at = 0;
	int t;
	size_t e;
	while (av1_obu_at(p, len, at, t, e)) {
		if (t == type)
			return true;
		at = e;
	}
	return false;
}

void TsMux::push_video(const uint8_t *data, size_t len, int64_t pts_us, int64_t dts_us, bool keyframe, const uint8_t *header,
		       size_t header_len)
{
	{
		// Too much waiting to be sent in time (the encoder is over the channel): drop pictures until the queue has
		// drained and a keyframe comes, rather than send everything late (a receiver discards late pictures).
		std::lock_guard<std::mutex> l(m_);
		double q_ms = cfg_.bps > 0 ? queued_bytes_ * 8.0 * 1000.0 / cfg_.bps : 0;
		double limit = cfg_.delay_ms * 0.9;
		if (dropping_ || q_ms > limit) {
			if (keyframe && q_ms <= limit * 0.5) {
				dropping_ = false;
			} else {
				if (!dropping_)
					n_drop_events_++;
				dropping_ = true;
				n_dropped_++;
				return;
			}
		}
	}
	Pes pes;
	pes.pid = cfg_.video_pid;
	pes.dts90 = to90(dts_us);
	int64_t pts90 = to90(pts_us);
	auto &d = pes.data;
	d.reserve(len + header_len + 32);
	d.insert(d.end(), {0x00, 0x00, 0x01, 0xE0, 0x00, 0x00, 0x84, 0xC0, 0x0A});   // length 0: unbounded (video)
	d.resize(d.size() + 10);
	write_ts90(&d[9], 3, pts90);
	write_ts90(&d[14], 1, pes.dts90);
	if (cfg_.video_type == kStreamTypeAv1) {
		// AV1 the way FFmpeg's TS muxer carries it (what DATV-TX sends and DATV-OT / OpenTuner decode):
		// one temporal unit per PES in low-overhead OBUs, a temporal delimiter first, the sequence header on keyframes
		bool has_td = av1_obu_type_at(data, len, 0) == 2;
		if (!has_td)
			d.insert(d.end(), {0x12, 0x00});
		size_t at = 0;
		if (has_td)   // keep the encoder's delimiter first
			at = av1_obu_end(data, len, 0);
		d.insert(d.end(), data, data + at);
		if (keyframe && header && header_len && !av1_has_obu(data, len, 1)) {
			size_t skip = (header[0] & 0x80) ? 4 : 0;   // av1C box: marker byte, then 3 bytes, then the OBUs
			if (header_len > skip)
				d.insert(d.end(), header + skip, header + header_len);
		}
		d.insert(d.end(), data + at, data + len);
	} else {
		// access unit delimiter, then the parameter sets on keyframes
		if (cfg_.video_type == kStreamTypeH264)
			d.insert(d.end(), {0x00, 0x00, 0x00, 0x01, 0x09, 0xF0});
		else
			d.insert(d.end(), {0x00, 0x00, 0x00, 0x01, 0x46, 0x01, 0x50});
		if (keyframe && header && header_len)
			d.insert(d.end(), header, header + header_len);
		d.insert(d.end(), data, data + len);
	}

	std::lock_guard<std::mutex> l(m_);
	video_bytes_ += len;
	queued_bytes_ += d.size();
	video_q_.push_back(std::move(pes));
}

void TsMux::push_audio(const uint8_t *data, size_t len, int64_t pts_us)
{
	if (!cfg_.has_audio || len == 0 || len > 8000)
		return;
	int sri = 3;
	for (int i = 0; i < 13; i++)
		if (kAacRates[i] == cfg_.audio_rate)
			sri = i;
	size_t fl = len + 7;
	uint8_t adts[7] = {0xFF, 0xF1, (uint8_t)((1 << 6) | (sri << 2) | ((cfg_.audio_channels >> 2) & 1)),
			   (uint8_t)(((cfg_.audio_channels & 3) << 6) | ((fl >> 11) & 3)), (uint8_t)((fl >> 3) & 0xFF),
			   (uint8_t)(((fl & 7) << 5) | 0x1F), 0xFC};   // AAC LC, no CRC

	std::lock_guard<std::mutex> l(m_);
	if (audio_acc_.empty())
		audio_acc_pts_us_ = pts_us + (int64_t)audio_offset_ms_ * 1000;
	audio_acc_.insert(audio_acc_.end(), adts, adts + 7);
	audio_acc_.insert(audio_acc_.end(), data, data + len);
	audio_acc_frames_++;
	audio_bytes_ += len;
	// several frames per PES: about 5 packets' worth, or 200 ms, whichever comes first
	int64_t held_us = pts_us + (int64_t)audio_offset_ms_ * 1000 - audio_acc_pts_us_;
	if (audio_acc_.size() >= 5 * 184 - 14 || held_us >= 200000)
		flush_audio_locked();
}

void TsMux::flush_audio_locked()
{
	if (audio_acc_.empty())
		return;
	Pes pes;
	pes.pid = cfg_.audio_pid;
	pes.dts90 = to90(audio_acc_pts_us_);
	size_t plen = 3 + 5 + audio_acc_.size();
	auto &d = pes.data;
	d = {0x00, 0x00, 0x01, 0xC0, (uint8_t)(plen > 0xFFFF ? 0 : plen >> 8), (uint8_t)(plen > 0xFFFF ? 0 : plen), 0x84, 0x80, 0x05};
	d.resize(d.size() + 5);
	write_ts90(&d[9], 2, pes.dts90);
	d.insert(d.end(), audio_acc_.begin(), audio_acc_.end());
	queued_bytes_ += d.size();
	audio_q_.push_back(std::move(pes));
	audio_acc_.clear();
	audio_acc_frames_ = 0;
}

// ------------------------------------------------------------------ output

void TsMux::build_packet(uint64_t t_ns, uint8_t *p)
{
	const uint64_t pat_ns = (uint64_t)cfg_.pat_ms * 1000000ull, sdt_ns = (uint64_t)cfg_.sdt_ms * 1000000ull,
		       pcr_ns = (uint64_t)cfg_.pcr_ms * 1000000ull;
	n_packets_++;

	// tables first (they are small and rare)
	if (pending_pmt_) {
		pending_pmt_ = 0;
		table_packet(p, cfg_.pmt_pid, pmt_, cc_pmt_);
		return;
	}
	if (t_ns >= next_pat_ns_) {
		next_pat_ns_ = t_ns + pat_ns;
		pending_pmt_ = 1;
		table_packet(p, 0, pat_, cc_pat_);
		return;
	}
	if (t_ns >= next_sdt_ns_) {
		next_sdt_ns_ = t_ns + sdt_ns;
		table_packet(p, 0x11, guide_on_ ? sdt_pf_ : sdt_, cc_sdt_);
		return;
	}

	bool pcr_due = t_ns >= next_pcr_ns_;
	const uint64_t pcr27 = t_ns * 27 / 1000;   // the packet's own ideal time: an exact PCR
	auto write_pcr = [&](uint8_t *a) {
		uint64_t base = (pcr27 / 300) & 0x1FFFFFFFFull, ext = pcr27 % 300;
		a[0] = (uint8_t)(base >> 25);
		a[1] = (uint8_t)(base >> 17);
		a[2] = (uint8_t)(base >> 9);
		a[3] = (uint8_t)(base >> 1);
		a[4] = (uint8_t)(((base & 1) << 7) | 0x7E | ((ext >> 8) & 1));
		a[5] = (uint8_t)ext;
	};

	std::lock_guard<std::mutex> l(m_);
	// the stream whose next PES is due first
	std::deque<Pes> *q = nullptr;
	if (!video_q_.empty() && (audio_q_.empty() || video_q_.front().dts90 <= audio_q_.front().dts90))
		q = &video_q_;
	else if (!audio_q_.empty())
		q = &audio_q_;

	if (q && pcr_due && q == &audio_q_) {
		// the PCR has to go on the video PID: a PCR-only packet first
		q = nullptr;
	}
	if (q) {
		Pes &e = q->front();
		bool start = e.off == 0;
		if (start && (int64_t)(t_ns * 9 / 100000) > e.dts90)
			n_late_++;   // its decode time has passed already
		uint8_t &cc = e.pid == cfg_.video_pid ? cc_video_ : cc_audio_;
		p[0] = 0x47;
		p[1] = (uint8_t)((start ? 0x40 : 0) | (e.pid >> 8));
		p[2] = (uint8_t)e.pid;
		size_t left = e.data.size() - e.off;
		size_t af = 0;   // adaptation field bytes incl. its length byte
		if (pcr_due)
			af = 8;
		size_t room = 184 - af;
		if (left < room) {
			af = 184 - left;
			room = left;
		}
		p[3] = (uint8_t)((af ? 0x30 : 0x10) | (cc & 0x0F));
		cc = (uint8_t)((cc + 1) & 0x0F);
		if (af) {
			p[4] = (uint8_t)(af - 1);
			if (af > 1) {
				uint8_t flags = 0;
				size_t fill_from = 6;
				if (pcr_due) {
					flags |= 0x10;
					write_pcr(p + 6);
					fill_from = 12;
				}
				p[5] = flags;
				if (4 + af > fill_from)
					memset(p + fill_from, 0xFF, 4 + af - fill_from);
			}
		}
		memcpy(p + 4 + af, e.data.data() + e.off, room);
		e.off += room;
		if (pcr_due) {
			next_pcr_ns_ = t_ns + pcr_ns;
			n_pcrs_++;
		}
		if (e.off >= e.data.size()) {
			queued_bytes_ -= e.data.size();
			q->pop_front();
		}
		return;
	}
	if (pcr_due) {
		// PCR only, in the place of a null packet (no payload: the continuity counter stays)
		p[0] = 0x47;
		p[1] = (uint8_t)(cfg_.video_pid >> 8);
		p[2] = (uint8_t)cfg_.video_pid;
		// no payload: the continuity counter repeats the last one sent (cc_video_ holds the next one)
		p[3] = (uint8_t)(0x20 | ((cc_video_ + 15) & 0x0F));
		p[4] = 183;
		p[5] = 0x10;
		write_pcr(p + 6);
		memset(p + 12, 0xFF, 188 - 12);
		next_pcr_ns_ = t_ns + pcr_ns;
		n_pcrs_++;
		return;
	}
	// the guide goes in the place of null packets, so the rate stays the same
	if (guide_on_ && guide_q_.empty() && t_ns >= next_guide_ns_ && guide_) {
		next_guide_ns_ = t_ns + (uint64_t)cfg_.guide_ms * 1000000ull;
		for (auto &g : guide_->packets(utc_clock()))
			guide_q_.push_back(g);
	}
	if (!guide_q_.empty()) {
		memcpy(p, guide_q_.front().data(), 188);
		guide_q_.pop_front();
		n_guide_++;
		return;
	}
	// null packet
	p[0] = 0x47;
	p[1] = 0x1F;
	p[2] = 0xFF;
	p[3] = 0x10;
	memset(p + 4, 0xFF, 184);
	n_nulls_++;
}

void TsMux::start(const MuxConfig &cfg, Sink sink)
{
	stop();
	cfg_ = cfg;
	sink_ = std::move(sink);
	init_tables();
	{
		std::lock_guard<std::mutex> l(m_);
		video_q_.clear();
		audio_q_.clear();
		audio_acc_.clear();
		queued_bytes_ = 0;
		n_packets_ = n_nulls_ = n_pcrs_ = n_late_ = video_bytes_ = audio_bytes_ = n_guide_ = n_dropped_ = n_drop_events_ = 0;
		dropping_ = false;
	}
	t0_ns_ = os_gettime_ns();
	next_pat_ns_ = next_sdt_ns_ = next_pcr_ns_ = 0;
	running_ = true;
	thread_ = std::thread([this] { run(); });
}

void TsMux::stop()
{
	running_ = false;
	if (thread_.joinable())
		thread_.join();
}

void TsMux::run()
{
	os_set_thread_name("datvtx-mux");
	const double pkt_ns = 188.0 * 8.0 * 1e9 / cfg_.bps;
	uint64_t n = 0;
	uint8_t buf[7 * 188];
	while (running_) {
		uint64_t target = t0_ns_ + (uint64_t)((double)(n + 7) * pkt_ns);
		uint64_t now = os_gettime_ns();
		if (now + 1000000000ull < target) {
			os_sleep_ms(10);   // a clock jump: never sleep for long
			continue;
		}
		if (now < target)
			os_sleepto_ns(target);
		else if (now > target + 500000000ull) {
			// more than half a second behind (the PC stalled): skip ahead rather than send a burst
			n = (uint64_t)((double)(now - t0_ns_) / pkt_ns);
			continue;
		}
		for (int i = 0; i < 7; i++)
			build_packet(t0_ns_ + (uint64_t)((double)(n + i) * pkt_ns), buf + i * 188);
		n += 7;
		if (sink_)
			sink_(buf, sizeof(buf));
	}
}

MuxStats TsMux::stats()
{
	MuxStats s;
	std::lock_guard<std::mutex> l(m_);
	s.packets = n_packets_;
	s.nulls = n_nulls_;
	s.pcrs = n_pcrs_;
	s.late = n_late_;
	s.guide = n_guide_;
	s.dropped = n_dropped_;
	s.drop_events = n_drop_events_;
	s.queue_ms = cfg_.bps > 0 ? queued_bytes_ * 8.0 * 1000.0 / cfg_.bps : 0;
	s.seconds = t0_ns_ ? (os_gettime_ns() - t0_ns_) / 1e9 : 0;
	if (s.seconds > 0.5) {
		s.video_kbps = video_bytes_ * 8.0 / 1000.0 / s.seconds;
		s.audio_kbps = audio_bytes_ * 8.0 / 1000.0 / s.seconds;
	}
	return s;
}

void TsMux::build_for_test(uint64_t t0_ns, int n, std::vector<uint8_t> &out)
{
	const double pkt_ns = 188.0 * 8.0 * 1e9 / cfg_.bps;
	t0_ns_ = t0_ns;
	size_t at = out.size();
	out.resize(at + (size_t)n * 188);
	for (int i = 0; i < n; i++)
		build_packet(t0_ns + (uint64_t)((double)i * pkt_ns), out.data() + at + (size_t)i * 188);
}

} // namespace datvtx

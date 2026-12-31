// DATV-TX for OBS - self test of the parts that don't need OBS: muxer, MQTT packets, radio commands, rates.
// Builds with g++ alone (libobs functions are stubbed below). Run by CI on Linux.
// SPDX-License-Identifier: GPL-3.0-or-later
#include "config.hpp"
#include "eit.hpp"
#include "guidevars.hpp"
#include "qo100.hpp"
#include "mqtt.hpp"
#include "radio.hpp"
#include "tsmux.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <thread>

// ---- libobs stubs
extern "C" {
uint64_t os_gettime_ns(void)
{
	return (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
bool os_sleepto_ns(uint64_t t)
{
	uint64_t n = os_gettime_ns();
	if (t <= n)
		return false;
	std::this_thread::sleep_for(std::chrono::nanoseconds(t - n));
	return true;
}
void os_sleep_ms(uint32_t ms)
{
	std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}
void os_set_thread_name(const char *) {}
}
struct obs_data {
	std::map<std::string, std::string> v;
};
extern "C" {
bool obs_data_has_user_value(obs_data_t *d, const char *n)
{
	return d->v.count(n) > 0;
}
const char *obs_data_get_string(obs_data_t *d, const char *n)
{
	return d->v[n].c_str();
}
long long obs_data_get_int(obs_data_t *d, const char *n)
{
	return atoll(d->v[n].c_str());
}
double obs_data_get_double(obs_data_t *d, const char *n)
{
	return atof(d->v[n].c_str());
}
bool obs_data_get_bool(obs_data_t *d, const char *n)
{
	return d->v[n] == "1";
}
void obs_data_set_string(obs_data_t *d, const char *n, const char *s)
{
	d->v[n] = s;
}
void obs_data_set_int(obs_data_t *d, const char *n, long long x)
{
	d->v[n] = std::to_string(x);
}
void obs_data_set_double(obs_data_t *d, const char *n, double x)
{
	char b[64];
	snprintf(b, sizeof(b), "%.17g", x);
	d->v[n] = b;
}
void obs_data_set_bool(obs_data_t *d, const char *n, bool x)
{
	d->v[n] = x ? "1" : "0";
}
}

using namespace datvtx;

static int fails = 0, passes = 0;
#define CHECK(cond, ...)                          \
	do {                                      \
		if (cond) {                       \
			passes++;                 \
		} else {                          \
			fails++;                  \
			printf("FAIL %s: ", #cond); \
			printf(__VA_ARGS__);      \
			printf("\n");             \
		}                                 \
	} while (0)

static int pid_of(const uint8_t *p)
{
	return ((p[1] & 0x1F) << 8) | p[2];
}
static bool has_pcr(const uint8_t *p)
{
	return (p[3] & 0x20) && p[4] >= 7 && (p[5] & 0x10);
}
static uint64_t pcr_of(const uint8_t *p)
{
	uint64_t base = ((uint64_t)p[6] << 25) | ((uint64_t)p[7] << 17) | ((uint64_t)p[8] << 9) | ((uint64_t)p[9] << 1) | (p[10] >> 7);
	uint64_t ext = ((uint64_t)(p[10] & 1) << 8) | p[11];
	return base * 300 + ext;
}

static void test_rates()
{
	Config c;
	c.dvbs2 = true;
	c.constel = "qpsk";
	c.sr_ks = 333;
	c.fec = "2/3";
	double ts = ts_bitrate_k(c);
	CHECK(ts > 400 && ts < 460, "QPSK 333 2/3 = %.3f kbit/s", ts);
	CHECK(std::fabs(ts * 1000 - std::floor(ts * 1000)) < 1e-6, "floored to the bit/s: %.4f", ts);
	double v = video_budget_k(c, ts, 30);
	CHECK(v > 300 && v < ts, "video budget %.0f of %.1f", v, ts);
	c.dvbs2 = false;
	c.fec = "1/2";
	double s1 = ts_bitrate_k(c);
	double want = std::floor(2 * 333.0 * 188 / 204 * 0.5 * 1000) / 1000;
	CHECK(std::fabs(s1 - want) < 0.002, "DVB-S QPSK 333 1/2 = %.3f, want %.3f", s1, want);
	c.sr_ks = 33;
	CHECK(is_narrow(c), "33 KS is narrow");
	CHECK(mux_delay_ms(c, ts_bitrate_k(c)) >= 2000, "narrow gets a long mux delay");
	printf("rates: S2 QPSK 333 2/3 %.3f kbit/s, video %.0f\n", ts, v);
}

static void test_config_roundtrip()
{
	Config a;
	a.callsign = "M0CKE";
	a.sr_ks = 125;
	a.fec = "3/4";
	a.freq_mhz = 2405.5;
	a.pilots = true;
	a.radio = RadioType::UdpOnly;
	obs_data d;
	a.save(&d);
	Config b;
	b.load(&d);
	CHECK(b.callsign == "M0CKE" && b.sr_ks == 125 && b.fec == "3/4" && b.pilots && b.radio == RadioType::UdpOnly &&
		      std::fabs(b.freq_mhz - 2405.5) < 1e-9,
	      "settings survive save and load");
}

static void test_mux()
{
	MuxConfig m;
	m.bps = 440000;
	m.delay_ms = 1000;
	TsMux mux;
	mux.configure_for_test(m);
	// a keyframe and some sound, in the queue before the packets are built
	std::vector<uint8_t> frame(6000, 0x55);
	const uint8_t hdr[] = {0, 0, 0, 1, 0x67, 0x42, 0, 0x1e, 0, 0, 0, 1, 0x68, 0xce};
	uint64_t t0 = 1000000000ull;
	mux.push_video(frame.data(), frame.size(), (int64_t)(t0 / 1000), (int64_t)(t0 / 1000), true, hdr, sizeof(hdr));
	std::vector<uint8_t> aac(100, 0x21);
	for (int i = 0; i < 20; i++)
		mux.push_audio(aac.data(), aac.size(), (int64_t)(t0 / 1000) + i * 21333);

	std::vector<uint8_t> ts;
	int n = (int)(440000 / 8 / 188);   // 1 s of channel
	mux.build_for_test(t0, n, ts);
	CHECK(ts.size() == (size_t)n * 188, "size");
	int bad = 0, pat = 0, pmt = 0, sdt = 0, vid = 0, aud = 0, nul = 0, pcrs = 0;
	uint64_t last_pcr = 0, max_gap = 0;
	int last_pcr_i = -1;
	double pkt_s = 188.0 * 8 / 440000;
	double worst_err_ns = 0;
	std::map<int, int> cc;
	int cc_bad = 0;
	for (int i = 0; i < n; i++) {
		const uint8_t *p = &ts[(size_t)i * 188];
		if (p[0] != 0x47)
			bad++;
		int pid = pid_of(p);
		if (pid == 0)
			pat++;
		else if (pid == m.pmt_pid)
			pmt++;
		else if (pid == 0x11)
			sdt++;
		else if (pid == 0x1FFF)
			nul++;
		else if (pid == m.audio_pid)
			aud++;
		if (pid == m.video_pid && (p[3] & 0x10))
			vid++;
		if (pid != 0x1FFF) {   // continuity counter: +1 with a payload, the same without (ISO 13818-1 2.4.3.3)
			int c = p[3] & 0x0F;
			bool payload = p[3] & 0x10;
			if (cc.count(pid) && c != (payload ? ((cc[pid] + 1) & 15) : cc[pid]))
				cc_bad++;
			cc[pid] = c;
		}
		if (has_pcr(p)) {
			uint64_t pcr = pcr_of(p);
			// PCR must match the packet's place in the stream: 27 MHz clock against the channel rate
			double ideal = (double)(t0 + (uint64_t)(i * pkt_s * 1e9)) * 27.0 / 1000.0;
			double err = std::fabs((double)pcr - std::fmod(ideal, 8589934592.0 * 300)) / 27.0 * 1000.0;
			if (err > worst_err_ns)
				worst_err_ns = err;
			if (last_pcr_i >= 0) {
				uint64_t gap = pcr - last_pcr;
				if (gap > max_gap)
					max_gap = gap;
				double want = (i - last_pcr_i) * pkt_s * 27e6;
				CHECK(std::fabs((double)gap - want) < 30, "PCR step %llu vs %.0f", (unsigned long long)gap, want);
			}
			last_pcr = pcr;
			last_pcr_i = i;
			pcrs++;
		}
	}
	CHECK(bad == 0, "%d packets without 0x47", bad);
	CHECK(pat >= 9 && pmt >= 9, "PAT %d PMT %d in 1 s (every 100 ms)", pat, pmt);
	CHECK(sdt >= 1, "SDT %d", sdt);
	CHECK(vid >= 32, "video packets %d (6000 bytes)", vid);
	CHECK(aud >= 10, "audio packets %d", aud);
	CHECK(pcrs >= 45, "PCRs %d in 1 s (every 20 ms)", pcrs);
	CHECK(max_gap <= 27000ull * 21, "PCR gap %.1f ms", max_gap / 27000.0);
	CHECK(worst_err_ns < 40, "PCR error %.1f ns", worst_err_ns);
	CHECK(cc_bad == 0, "%d continuity errors", cc_bad);
	CHECK(nul > 0, "padding %d", nul);

	// PAT CRC
	for (int i = 0; i < n; i++) {
		const uint8_t *p = &ts[(size_t)i * 188];
		if (pid_of(p) == 0 && (p[1] & 0x40)) {
			const uint8_t *sec = p + 5 + p[4];
			int len = ((sec[1] & 0x0F) << 8) | sec[2];
			CHECK(TsMux::crc32(sec, (size_t)len + 3) == 0, "PAT CRC");
			break;
		}
	}
	// the first video PES: start code, stream E0, PTS = (t0 + delay) in 90 kHz, AUD first, then the header
	for (int i = 0; i < n; i++) {
		const uint8_t *p = &ts[(size_t)i * 188];
		if (pid_of(p) == m.video_pid && (p[1] & 0x40)) {
			const uint8_t *pl = (p[3] & 0x20) ? p + 5 + p[4] : p + 4;
			CHECK(pl[0] == 0 && pl[1] == 0 && pl[2] == 1 && pl[3] == 0xE0, "video PES start");
			const uint8_t *ph = pl + 9;
			int64_t pts = ((int64_t)(ph[0] & 0x0E) << 29) | ((int64_t)ph[1] << 22) | ((int64_t)(ph[2] & 0xFE) << 14) |
				      ((int64_t)ph[3] << 7) | (ph[4] >> 1);
			int64_t want = (int64_t)((t0 / 1000 + 1000000) * 9 / 100) & ((1ll << 33) - 1);
			CHECK(pts == want, "video PTS %lld want %lld", (long long)pts, (long long)want);
			const uint8_t *es = pl + 9 + pl[8];
			CHECK(es[0] == 0 && es[1] == 0 && es[2] == 0 && es[3] == 1 && es[4] == 0x09, "AUD first");
			CHECK(memcmp(es + 6, hdr, sizeof(hdr)) == 0, "SPS/PPS after the AUD on a keyframe");
			break;
		}
	}
	printf("mux: %d packets, PAT %d, SDT %d, video %d, audio %d, PCR %d (worst %.1f ns), padding %d\n", n, pat, sdt, vid, aud,
	       pcrs, worst_err_ns, nul);
}

static std::vector<uint8_t> first_video_es(const std::vector<uint8_t> &ts, int vpid)
{
	std::vector<uint8_t> es;
	bool in = false;
	for (size_t i = 0; i + 188 <= ts.size(); i += 188) {
		const uint8_t *p = &ts[i];
		if (pid_of(p) != vpid || !(p[3] & 0x10))
			continue;
		if (p[1] & 0x40) {
			if (in)
				break;
			in = true;
		}
		if (!in)
			continue;
		size_t o = (p[3] & 0x20) ? 5 + p[4] : 4;
		es.insert(es.end(), p + o, p + 188);
	}
	if (es.size() > 9)
		es.erase(es.begin(), es.begin() + 9 + es[8]);
	return es;
}

static void test_av1()
{
	// OBU helpers
	const uint8_t td[] = {0x12, 0x00};
	const uint8_t seq[] = {0x0A, 0x03, 0x00, 0x00, 0x00};
	const uint8_t frame[] = {0x32, 0x04, 1, 2, 3, 4};   // OBU_FRAME
	std::vector<uint8_t> pkt(frame, frame + sizeof(frame));
	CHECK(av1_obu_type_at(pkt.data(), pkt.size(), 0) == 6, "frame OBU type");
	CHECK(!av1_has_obu(pkt.data(), pkt.size(), 1), "no sequence header in a plain frame");

	for (int variant = 0; variant < 3; variant++) {
		MuxConfig m;
		m.bps = 440000;
		m.video_type = kStreamTypeAv1;
		TsMux mux;
		mux.configure_for_test(m);
		std::vector<uint8_t> data, hdr;
		if (variant == 1)   // encoder sends its own delimiter
			data.insert(data.end(), td, td + 2);
		data.insert(data.end(), frame, frame + sizeof(frame));
		if (variant == 2) {   // header as an av1C box
			hdr = {0x81, 0x00, 0x0C, 0x00};
		}
		hdr.insert(hdr.end(), seq, seq + sizeof(seq));
		uint64_t t0 = 1000000000ull;
		mux.push_video(data.data(), data.size(), (int64_t)(t0 / 1000), (int64_t)(t0 / 1000), true, hdr.data(), hdr.size());
		std::vector<uint8_t> ts;
		mux.build_for_test(t0, 50, ts);
		auto es = first_video_es(ts, m.video_pid);
		std::vector<uint8_t> want(td, td + 2);
		want.insert(want.end(), seq, seq + sizeof(seq));
		want.insert(want.end(), frame, frame + sizeof(frame));
		CHECK(es.size() >= want.size() && memcmp(es.data(), want.data(), want.size()) == 0,
		      "AV1 variant %d: delimiter, sequence header, frame", variant);
		// PMT: private data stream type, no descriptors (FFmpeg's form)
		for (size_t i = 0; i + 188 <= ts.size(); i += 188) {
			const uint8_t *p = &ts[i];
			if (pid_of(p) == m.pmt_pid && (p[1] & 0x40)) {
				const uint8_t *sec = p + 5 + p[4];
				int pil = ((sec[10] & 0x0F) << 8) | sec[11];
				const uint8_t *es0 = sec + 12 + pil;
				CHECK(es0[0] == 0x06 && (((es0[3] & 0x0F) << 8) | es0[4]) == 0, "AV1 PMT entry 0x06, no descriptors");
				break;
			}
		}
	}
	// a keyframe that already has its sequence header gets no second one
	{
		MuxConfig m;
		m.video_type = kStreamTypeAv1;
		TsMux mux;
		mux.configure_for_test(m);
		std::vector<uint8_t> data(td, td + 2);
		data.insert(data.end(), seq, seq + sizeof(seq));
		data.insert(data.end(), frame, frame + sizeof(frame));
		mux.push_video(data.data(), data.size(), 1000000, 1000000, true, seq, sizeof(seq));
		std::vector<uint8_t> ts;
		mux.build_for_test(1000000000ull, 50, ts);
		auto es = first_video_es(ts, m.video_pid);
		CHECK(es.size() == data.size() && memcmp(es.data(), data.data(), data.size()) == 0,
		      "no repeated sequence header");
	}
}

static std::vector<std::vector<uint8_t>> sections_on(const std::vector<uint8_t> &ts, int pid)
{
	std::vector<std::vector<uint8_t>> out;
	std::vector<uint8_t> cur;
	for (size_t i = 0; i + 188 <= ts.size(); i += 188) {
		const uint8_t *p = &ts[i];
		if (pid_of(p) != pid)
			continue;
		if (p[1] & 0x40) {
			if (!cur.empty())
				out.push_back(cur);
			cur.assign(p + 5 + p[4], p + 188);
		} else if (!cur.empty()) {
			cur.insert(cur.end(), p + 4, p + 188);
		}
	}
	if (!cur.empty())
		out.push_back(cur);
	std::vector<std::vector<uint8_t>> whole;
	for (auto &c : out) {   // trim to the section length; a section cut off at the end is dropped
		size_t len = ((c[1] & 0x0F) << 8 | c[2]) + 3;
		if (c.size() >= len) {
			c.resize(len);
			whole.push_back(c);
		}
	}
	return whole;
}

static void test_guide()
{
	// helpers
	CHECK(Guide::clean("  a\r\nb\tc  ", 80) == "a\nb c", "clean");
	auto t = Guide::dvb_text("Grüße", 240);
	CHECK(t[0] == 0x15 && t.size() == 1 + strlen("Grüße"), "UTF-8 marked 0x15");
	CHECK(Guide::fit("aé", 2) == 1, "never half a character");
	auto dt = Guide::dvb_time(1798545600);   // 2026-12-29 12:00:00 UTC
	CHECK(((dt[0] << 8) | dt[1]) == 61403 && dt[2] == 0x12 && dt[3] == 0 && dt[4] == 0, "MJD %d", (dt[0] << 8) | dt[1]);

	for (int longtext = 0; longtext < 2; longtext++) {
		MuxConfig m;
		m.bps = 440000;
		TsMux mux;
		mux.utc_clock = [] { return (time_t)1798545600 + 7 * 60; };
		mux.configure_for_test(m);
		std::string text = longtext ? std::string("Merry Christmas from M0CKE - ") + std::string(700, 'x') + " Grüße" : "Testing from OBS";
		mux.set_guide("M0CKE Xmas special", text);
		std::vector<uint8_t> ts;
		mux.build_for_test(1000000000ull, 300, ts);   // about 1 s
		auto eit = sections_on(ts, 0x12);
		auto tdt = sections_on(ts, 0x14);
		CHECK(eit.size() >= 2, "EIT sections %zu", eit.size());
		bool crc_ok = true;
		for (auto &e : eit)
			crc_ok = crc_ok && TsMux::crc32(e.data(), e.size()) == 0;
		CHECK(crc_ok, "EIT CRCs");
		CHECK(!tdt.empty() && tdt[0][0] == 0x70 && tdt[0][5] == 0x12 && tdt[0][6] == 0x07, "TDT 12:07");
		if (!eit.empty()) {
			auto &e = eit[0];
			CHECK(e[0] == 0x4E && e[6] == 0, "EIT present section");
			// event start = the 15-minute block (12:00), the title in the short event descriptor
			CHECK(e[18] == 0x12 && e[19] == 0x00, "event starts 12:00");
			std::string all(e.begin(), e.end());
			CHECK(all.find("M0CKE Xmas special") != std::string::npos, "title in the EIT");
			if (longtext) {
				CHECK(all.find("Gr\xc3\xbc\xc3\x9f" "e") != std::string::npos, "long text carried, UTF-8 end");
				int ext = 0;
				for (size_t k = 0; k + 1 < all.size(); k++)
					if ((uint8_t)all[k] == 0x4E && k > 26)
						ext++;
				CHECK(ext >= 3, "extended event descriptors %d", ext);
			} else {
				CHECK(all.find("Testing from OBS") != std::string::npos, "text in the short event");
			}
		}
		auto sdt = sections_on(ts, 0x11);
		CHECK(!sdt.empty() && (sdt[0][13] & 1) && TsMux::crc32(sdt[0].data(), sdt[0].size()) == 0, "SDT marked, CRC");
		// the rate is unchanged: guide packets take null places
		CHECK(ts.size() == 300 * 188, "same number of packets");
	}
	// no guide: no EIT, SDT not marked
	MuxConfig m;
	TsMux mux;
	mux.configure_for_test(m);
	std::vector<uint8_t> ts;
	mux.build_for_test(1000000000ull, 300, ts);
	auto sdt = sections_on(ts, 0x11);
	CHECK(sections_on(ts, 0x12).empty() && !sdt.empty() && !(sdt[0][13] & 1), "no guide: nothing");
}

static void test_qo100()
{
	using namespace qo100;
	std::string t = "66=+1.0; 125=+0.5; 250=0; 333=0; 500=-0.8";
	CHECK(level_target_for(t, 33, -1) == 1.0 && level_target_for(t, 125, -1) == 0.5 && level_target_for(t, 333, -1) == 0 &&
		      level_target_for(t, 500, -1) == -0.8 && level_target_for(t, 1000, -1) == -1,
	      "level targets by symbol rate");
	CHECK(level_step_db(-3.0, -1.0) == 1.0 && level_step_db(-1.1, -1.0) == 0 && level_step_db(0.4, -1.0) == -1.0 &&
		      level_step_db(-1.5, -1.0) == 0.5,
	      "LEVEL steps");
	CHECK(level_state(-0.5) == LevelState::Over && level_state(-0.7) == LevelState::Warn && level_state(-1.0) == LevelState::Ok,
	      "beacon level colours");
	// a synthetic spectrum: noise 10000, beacon flat at 40000, a 333 KS signal 1 dB under the beacon at 10497.75
	std::vector<uint16_t> d(1836, 10000);
	auto bin = [&](double mhz) { return (int)std::lround((mhz - kStartMHz) / kSpanMHz * (d.size() - 1)); };
	for (int i = bin(10490.75); i <= bin(10492.25); i++)
		d[i] = 40000;
	for (int i = bin(10497.75 - 0.2); i <= bin(10497.75 + 0.2); i++)
		d[i] = (uint16_t)(40000 - kUnitsPerDb);
	auto l = measure(d, 10497.75, 333);
	CHECK(std::fabs(l.dbb + 1.0) < 0.05, "dBb %.2f (want -1.0)", l.dbb);
	CHECK(std::isnan(measure(d, 10495.0, 333).dbb), "nothing on an empty channel");
	auto sl = channel_slots();
	int narrow = 0;
	for (auto &x : sl)
		narrow += x.row == -1;
	CHECK(sl.size() > 50 && narrow == 7, "channel plan %zu slots", sl.size());
}

static void test_guidevars()
{
	GuideContext c;
	c.cfg.callsign = "m0cke";
	c.cfg.freq_mhz = 2408.25;
	c.cfg.sr_ks = 333;
	c.cfg.fec = "2/3";
	c.codec = "H.265";
	c.dbb = -1.04;
	c.started = 1798545600;
	time_t now = 1798545600 + 3725;
	std::string r = expand_guide("%CALL% %down% MHz %PROFILE% %CODEC% %DBB% %UPTIME% %UTC% %NOPE% 100%", c, now);
	CHECK(r == "M0CKE 10497.750 MHz 333KS QPSK 2/3 H.265 -1.0 dBb 01:02 13:02 UTC %NOPE% 100%", "expand: %s", r.c_str());
}

static void test_full_channel()
{
	// An encoder exactly at the video budget, 30 fps, with sound and the guide, for 30 s:
	// everything has to fit, so the queue stays small and nothing is late or dropped.
	struct Case {
		int sr;
		const char *fec;
		int audio;
	};
	for (Case k : {Case{333, "2/3", 24}, Case{125, "2/3", 24}, Case{250, "1/2", 32}, Case{1500, "3/4", 64}}) {
		Config c;
		c.sr_ks = k.sr;
		c.fec = k.fec;
		c.audio_kbps = k.audio;
		double ts = ts_bitrate_k(c);
		double fps = 30;
		double vk = video_budget_k(c, ts, fps);
		TableTiming tt = table_timing(c, ts);
		MuxConfig m;
		m.bps = ts * 1000;
		m.pcr_ms = tt.pcr_ms;
		m.pat_ms = tt.pat_ms;
		m.sdt_ms = tt.sdt_ms;
		m.guide_ms = tt.guide_ms;
		m.delay_ms = mux_delay_ms(c, ts);
		TsMux mux;
		mux.utc_clock = [] { return (time_t)1798545600; };
		mux.configure_for_test(m);
		mux.set_guide("M0CKE", "Testing the channel budget");
		uint64_t t0 = 2000000000ull;
		double pkt_ns = 188 * 8 * 1e9 / m.bps;
		uint64_t built = 0;
		std::vector<uint8_t> ts_out;
		double max_q = 0;
		int64_t us0 = (int64_t)(t0 / 1000);
		double frame_bytes = vk * 1000 / 8 / fps, audio_frame = k.audio * 1000 / 8.0 * 1024 / 48000;
		int next_audio = 0;
		for (int f = 0; f < 30 * 30; f++) {
			int64_t t_us = us0 + (int64_t)(f * 1e6 / fps);
			// keyframes 3x the size every 5 s, the others smaller so the average is the budget
			bool key = f % 150 == 0;
			double size = key ? frame_bytes * 3 : frame_bytes * (150 - 3) / 149.0;
			std::vector<uint8_t> pic((size_t)size, 0x11);
			mux.push_video(pic.data(), pic.size(), t_us, t_us, key, nullptr, 0);
			while (next_audio * 1024.0 / 48000 * 1e6 <= f * 1e6 / fps) {
				std::vector<uint8_t> a((size_t)audio_frame, 0x22);
				mux.push_audio(a.data(), a.size(), us0 + (int64_t)(next_audio * 1024.0 / 48000 * 1e6));
				next_audio++;
			}
			uint64_t until = (uint64_t)((f + 1) * 1e9 / fps / pkt_ns);
			if (until > built) {
				ts_out.clear();
				mux.build_for_test(t0 + (uint64_t)(built * pkt_ns), (int)(until - built), ts_out);
				built = until;
			}
			max_q = std::max(max_q, mux.stats().queue_ms);
		}
		auto st = mux.stats();
		CHECK(st.dropped == 0 && max_q < m.delay_ms * 0.9, "%d KS %s: budget %.0f of %.1f kbit/s, queue max %.0f ms (delay %d), dropped %llu",
		      k.sr, k.fec, vk, ts, max_q, m.delay_ms, (unsigned long long)st.dropped);
		printf("budget: %d KS %s -> video %.0f of %.1f kbit/s, queue max %.0f ms of %d, padding %.1f %%\n", k.sr, k.fec, vk, ts,
		       max_q, m.delay_ms, 100.0 * st.nulls / std::max<uint64_t>(1, st.packets));
	}
	// overfull: the queue passes the delay, pictures are dropped until it has drained and a keyframe comes
	MuxConfig m;
	m.bps = 300000;
	m.delay_ms = 1000;
	TsMux mux;
	mux.configure_for_test(m);
	std::vector<uint8_t> big(20000, 0x33);
	for (int i = 0; i < 4; i++)
		mux.push_video(big.data(), big.size(), 1000000 + i * 40000, 1000000 + i * 40000, i == 0, nullptr, 0);
	CHECK(mux.stats().dropped >= 1, "overfull: dropped %llu", (unsigned long long)mux.stats().dropped);
	mux.push_video(big.data(), 100, 1200000, 1200000, false, nullptr, 0);
	uint64_t d1 = mux.stats().dropped;
	std::vector<uint8_t> out;
	mux.build_for_test(1000000000ull, 1000, out);   // drain
	mux.push_video(big.data(), 100, 1300000, 1300000, false, nullptr, 0);
	CHECK(mux.stats().dropped == d1 + 1, "still dropping until a keyframe");
	mux.push_video(big.data(), 100, 1340000, 1340000, true, nullptr, 0);
	CHECK(mux.stats().dropped == d1 + 1, "keyframe after draining: sending again");
}

static void test_helper_radio()
{
	Config c;
	c.sr_ks = 333;
	c.fec = "2/3";
	c.pilots = true;
	auto a = HelperRadio::mod_args(c);
	std::string all;
	for (auto &x : a)
		all += x + " ";
	CHECK(all == "--sr 333000 --standard dvbs2 --const qpsk --fec 2/3 --rolloff 0.2 --pilots ", "modulator args: %s", all.c_str());
	CHECK(std::string(HelperRadio::kind(RadioType::Muntjac)) == "muntjac" && uses_helper(RadioType::LimeSdr) &&
		      !uses_helper(RadioType::PlutoF5oeo),
	      "helper radios");
	// with the real modulator (when built): its own bitrate, and a clean "not found" without a radio
	const char *dir = getenv("DATVTX_HELPER_DIR");
	if (!dir)
		return;
	HelperRadio::helper_dir = dir;
	c.pilots = false;
	for (auto t : {RadioType::LimeSdr, RadioType::HackRf}) {
		HelperRadio r(t);
		std::string log;
		r.log = [&](const std::string &s) { log += s + "\n"; };
		std::string err;
		bool ok = r.open(c, err);
		CHECK(!ok && std::fabs(r.exact_ts_k() - 440.310) < 0.001, "%s: bitrate %.3f, error \"%s\"", r.name().c_str(), r.exact_ts_k(),
		      err.c_str());
		printf("helper %s: %s\n", r.name().c_str(), err.c_str());
	}
	Config m = c;
	m.radio = RadioType::Muntjac;
	m.device = "/dev/nonexistent";
	HelperRadio mj(RadioType::Muntjac);
	std::string err;
	CHECK(!mj.open(m, err) && !err.empty(), "Muntjac without a Muntjac: %s", err.c_str());
	printf("helper Muntjac: %s\n", err.c_str());
}

static void test_optimise()
{
	double last_video = 0;
	for (int sr : {35, 66, 125, 250, 333, 500, 1000, 1500, 2000, 4000}) {
		for (const char *codec : {"h264", "hevc"}) {
			Config c;
			c.sr_ks = sr;
			c.fec = sr >= 1000 ? "3/4" : "2/3";
			auto o = optimise(c, 30, codec);
			Config with = c;
			with.sound = o.sound;
			with.audio_kbps = o.audio_kbps;
			double ts = ts_bitrate_k(c);
			CHECK(o.video_k > 0 && o.video_k < ts && o.fps >= 5 && o.fps <= 30 && o.width >= 160, "%s", o.why.c_str());
			if (std::string(codec) == "hevc") {
				CHECK(o.video_k >= last_video, "budget rises with the symbol rate");
				last_video = o.video_k;
			}
			printf("optimise %-4s ts %6.1f  %s\n", codec, ts, o.why.c_str());
		}
	}
	Config c;
	c.sr_ks = 66;
	CHECK(!optimise(c, 30, "hevc").sound, "66 KS: no sound");
	c.sr_ks = 333;
	c.sound = false;
	double off = video_budget_k(c, ts_bitrate_k(c), 15);
	c.sound = true;
	c.audio_kbps = 24;
	CHECK(off > video_budget_k(c, ts_bitrate_k(c), 15) + 24, "sound off frees its bits");
}

static void test_mqtt()
{
	auto c = Mqtt::connect_packet("datvtx-obs", 30);
	CHECK(c.size() > 12 && c[0] == 0x10 && memcmp(&c[4], "MQTT", 4) == 0 && c[8] == 4, "CONNECT 3.1.1");
	auto p = Mqtt::publish_packet("cmd/pluto/M0CKE/tx/mute", "1");
	int type = 0;
	std::string topic, payload;
	size_t used = 0;
	int r = Mqtt::parse(p.data(), p.size(), type, topic, payload, used);
	CHECK(r > 0 && type == 3 && topic == "cmd/pluto/M0CKE/tx/mute" && payload == "1" && used == p.size(), "PUBLISH round trip");
	CHECK(Mqtt::parse(p.data(), p.size() - 1, type, topic, payload, used) == 0, "half a packet waits for more");
	std::string big(300, 'x');
	auto pb = Mqtt::publish_packet("t", big);
	CHECK(pb[1] & 0x80, "two-byte remaining length");
	r = Mqtt::parse(pb.data(), pb.size(), type, topic, payload, used);
	CHECK(r > 0 && payload == big, "long PUBLISH round trip");
	auto s = Mqtt::subscribe_packet(1, "dt/#");
	CHECK(s[0] == 0x82, "SUBSCRIBE");
}

static void test_commands()
{
	Config c;
	c.host = "192.168.2.1";
	c.freq_mhz = 2403.25;
	c.sr_ks = 333;
	c.fec = "2/3";
	c.gain_db = -5;
	c.gain_limit_db = -10;
	c.rolloff = 0.15;
	auto cmds = F5oeoRadio::commands(c);
	std::map<std::string, std::string> m(cmds.begin(), cmds.end());
	CHECK(cmds.front().first == "tx/mute" && cmds.front().second == "1", "starts muted");
	CHECK(m["tx/frequency"] == "2403.25e6", "frequency %s", m["tx/frequency"].c_str());
	CHECK(m["tx/dvbs2/sr"] == "333000", "sr %s", m["tx/dvbs2/sr"].c_str());
	CHECK(m["tx/gain"] == "-10", "gain held at the limit: %s", m["tx/gain"].c_str());
	CHECK(m["tx/dvbs2/tssourceaddress"] == "192.168.2.1:8282", "ts source %s", m["tx/dvbs2/tssourceaddress"].c_str());
	CHECK(m["tx/dvbs2/firfilter"] == "1", "roll-off 0.15");
	CHECK(m["tx/stream/mode"] == "dvbs2-ts", "mode");
	c.dvbs2 = false;
	CHECK(F5oeoRadio::commands(c)[6].second == "dvbs", "DVB-S mode");
}

static void test_live()
{
	// the real sender thread for 2 s: the rate it sends at must be the channel rate
	MuxConfig m;
	m.bps = 250000;
	TsMux mux;
	size_t bytes = 0;
	int datagrams = 0;
	mux.start(m, [&](const uint8_t *, size_t n) {
		bytes += n;
		datagrams++;
	});
	std::this_thread::sleep_for(std::chrono::milliseconds(2000));
	auto st = mux.stats();
	mux.stop();
	double rate = bytes * 8.0 / st.seconds;
	CHECK(std::fabs(rate - m.bps) / m.bps < 0.02, "sent at %.0f bit/s, want %.0f", rate, m.bps);
	CHECK(bytes == (size_t)datagrams * 7 * 188, "7 packets per datagram");
	printf("live: %.0f bit/s over %.2f s, %d datagrams\n", rate, st.seconds, datagrams);
}

int main()
{
	test_rates();
	test_config_roundtrip();
	test_mux();
	test_full_channel();
	test_av1();
	test_guide();
	test_qo100();
	test_guidevars();
	test_optimise();
	test_helper_radio();
	test_mqtt();
	test_commands();
	test_live();
	printf("%d passed, %d failed\n", passes, fails);
	return fails ? 1 : 0;
}

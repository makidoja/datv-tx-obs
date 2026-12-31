// DATV-TX for OBS - settings and DVB rate calculations
// SPDX-License-Identifier: GPL-3.0-or-later
#include "config.hpp"

#include <obs-module.h>

#include <algorithm>
#include <cmath>
#include <map>

namespace datvtx {

static std::string str(obs_data_t *d, const char *k, const std::string &def)
{
	if (!obs_data_has_user_value(d, k))
		return def;
	const char *v = obs_data_get_string(d, k);
	return v ? v : def;
}
static int num(obs_data_t *d, const char *k, int def)
{
	return obs_data_has_user_value(d, k) ? (int)obs_data_get_int(d, k) : def;
}
static double dbl(obs_data_t *d, const char *k, double def)
{
	return obs_data_has_user_value(d, k) ? obs_data_get_double(d, k) : def;
}
static bool flag(obs_data_t *d, const char *k, bool def)
{
	return obs_data_has_user_value(d, k) ? obs_data_get_bool(d, k) : def;
}

void Config::load(obs_data_t *d)
{
	Config def;
	callsign = str(d, "callsign", def.callsign);
	provider = str(d, "provider", def.provider);
	radio = (RadioType)std::clamp(num(d, "radio", (int)def.radio), 0, kRadioTypes - 1);
	device = str(d, "device", def.device);
	hackrf_amp = flag(d, "hackrf_amp", def.hackrf_amp);
	lime_calibrate = flag(d, "lime_calibrate", def.lime_calibrate);
	mod_port = std::clamp(num(d, "mod_port", def.mod_port), 1024, 65535);
	host = str(d, "host", def.host);
	udp_port = num(d, "udp_port", def.udp_port);
	mqtt_port = num(d, "mqtt_port", def.mqtt_port);
	cmd_root = str(d, "cmd_root", def.cmd_root);
	freq_mhz = dbl(d, "freq_mhz", def.freq_mhz);
	dvbs2 = flag(d, "dvbs2", def.dvbs2);
	constel = str(d, "constel", def.constel);
	sr_ks = std::clamp(num(d, "sr_ks", def.sr_ks), 25, 4000);
	fec = str(d, "fec", def.fec);
	pilots = flag(d, "pilots", def.pilots);
	short_frames = flag(d, "short_frames", def.short_frames);
	rolloff = dbl(d, "rolloff", def.rolloff);
	gain_db = dbl(d, "gain_db", def.gain_db);
	gain_limit_db = dbl(d, "gain_limit_db", def.gain_limit_db);
	video_encoder = str(d, "video_encoder", def.video_encoder);
	width = std::clamp(num(d, "width", def.width), 64, 3840);
	height = std::clamp(num(d, "height", def.height), 64, 2160);
	fps_divisor = std::clamp(num(d, "fps_divisor", def.fps_divisor), 1, 10);
	keyint_s = std::clamp(num(d, "keyint_s", def.keyint_s), 1, 20);
	audio_kbps = std::clamp(num(d, "audio_kbps", def.audio_kbps), 16, 320);
	mux_delay_ms = std::clamp(num(d, "mux_delay_ms", def.mux_delay_ms), 0, 20000);
	lip_sync_ms = std::clamp(num(d, "lip_sync_ms", def.lip_sync_ms), -500, 500);
	spectrum = flag(d, "spectrum", def.spectrum);
	level_targets = str(d, "level_targets", def.level_targets);
	level_default_dbb = dbl(d, "level_default_dbb", def.level_default_dbb);
	auto_backoff = flag(d, "auto_backoff", def.auto_backoff);
	guide_title = str(d, "guide_title", def.guide_title);
	guide_text = str(d, "guide_text", def.guide_text);
	video_pid = num(d, "video_pid", def.video_pid);
	audio_pid = num(d, "audio_pid", def.audio_pid);
	pmt_pid = num(d, "pmt_pid", def.pmt_pid);
	service_id = num(d, "service_id", def.service_id);
	ts_id = num(d, "ts_id", def.ts_id);
	network_id = num(d, "network_id", def.network_id);
	if (!dvbs2)
		constel = "qpsk";
}

void Config::save(obs_data_t *d) const
{
	obs_data_set_string(d, "callsign", callsign.c_str());
	obs_data_set_string(d, "provider", provider.c_str());
	obs_data_set_int(d, "radio", (int)radio);
	obs_data_set_string(d, "device", device.c_str());
	obs_data_set_bool(d, "hackrf_amp", hackrf_amp);
	obs_data_set_bool(d, "lime_calibrate", lime_calibrate);
	obs_data_set_int(d, "mod_port", mod_port);
	obs_data_set_string(d, "host", host.c_str());
	obs_data_set_int(d, "udp_port", udp_port);
	obs_data_set_int(d, "mqtt_port", mqtt_port);
	obs_data_set_string(d, "cmd_root", cmd_root.c_str());
	obs_data_set_double(d, "freq_mhz", freq_mhz);
	obs_data_set_bool(d, "dvbs2", dvbs2);
	obs_data_set_string(d, "constel", constel.c_str());
	obs_data_set_int(d, "sr_ks", sr_ks);
	obs_data_set_string(d, "fec", fec.c_str());
	obs_data_set_bool(d, "pilots", pilots);
	obs_data_set_bool(d, "short_frames", short_frames);
	obs_data_set_double(d, "rolloff", rolloff);
	obs_data_set_double(d, "gain_db", gain_db);
	obs_data_set_double(d, "gain_limit_db", gain_limit_db);
	obs_data_set_string(d, "video_encoder", video_encoder.c_str());
	obs_data_set_int(d, "width", width);
	obs_data_set_int(d, "height", height);
	obs_data_set_int(d, "fps_divisor", fps_divisor);
	obs_data_set_int(d, "keyint_s", keyint_s);
	obs_data_set_int(d, "audio_kbps", audio_kbps);
	obs_data_set_bool(d, "sound", sound);
	obs_data_set_bool(d, "auto_optimise", auto_optimise);
	obs_data_set_int(d, "mux_delay_ms", mux_delay_ms);
	obs_data_set_int(d, "lip_sync_ms", lip_sync_ms);
	obs_data_set_bool(d, "spectrum", spectrum);
	obs_data_set_string(d, "level_targets", level_targets.c_str());
	obs_data_set_double(d, "level_default_dbb", level_default_dbb);
	obs_data_set_bool(d, "auto_backoff", auto_backoff);
	obs_data_set_string(d, "guide_title", guide_title.c_str());
	obs_data_set_string(d, "guide_text", guide_text.c_str());
	obs_data_set_int(d, "video_pid", video_pid);
	obs_data_set_int(d, "audio_pid", audio_pid);
	obs_data_set_int(d, "pmt_pid", pmt_pid);
	obs_data_set_int(d, "service_id", service_id);
	obs_data_set_int(d, "ts_id", ts_id);
	obs_data_set_int(d, "network_id", network_id);
}

// ------------------------------------------------------------------ rates

static int bits_per_symbol(const std::string &c)
{
	if (c == "8psk")
		return 3;
	if (c == "16apsk")
		return 4;
	if (c == "32apsk")
		return 5;
	return 2;
}

static double fec_value(const std::string &f)
{
	auto s = f.find('/');
	if (s == std::string::npos)
		return 0.5;
	double a = atof(f.substr(0, s).c_str()), b = atof(f.substr(s + 1).c_str());
	return b > 0 ? a / b : 0.5;
}

// DVB-S2 corrections (x 1/10000), as DATV-NotSoEasy / DATV-TX
static int ts_correction(const std::string &c, const std::string &f)
{
	static const std::map<std::string, std::map<std::string, int>> t = {
		{"qpsk", {{"1/4", 9895}, {"1/3", 9935}, {"2/5", 9970}, {"1/2", 9978}, {"3/5", 9994}, {"2/3", 10010},
			  {"3/4", 10009}, {"4/5", 10014}, {"5/6", 10021}, {"8/9", 10028}, {"9/10", 10030}}},
		{"8psk", {{"3/5", 9980}, {"2/3", 9988}, {"3/4", 9995}, {"5/6", 10005}, {"8/9", 10015}, {"9/10", 10016}}},
		{"16apsk", {{"2/3", 9980}, {"3/4", 9981}, {"5/6", 9992}, {"8/9", 10001}, {"9/10", 10002}}},
		{"32apsk", {{"3/4", 9967}, {"5/6", 9977}, {"8/9", 9987}, {"9/10", 9988}}},
	};
	auto a = t.find(c);
	if (a == t.end())
		return 10000;
	auto b = a->second.find(f);
	return b == a->second.end() ? 10000 : b->second;
}

double ts_bitrate_k(const Config &c)
{
	double ts = bits_per_symbol(c.constel) * c.sr_ks * 188.0 / 204.0 * fec_value(c.fec);
	if (c.dvbs2) {
		ts = ts * 1075.0 / 1000.0;
		ts = ts * ts_correction(c.constel, c.fec) / 10000.0;
		if (c.short_frames)
			ts = ts * 9484.0 / 10000.0;
		if (c.pilots)
			ts = ts * 9766.0 / 10000.0;
	}
	return std::floor(ts * 1000.0) / 1000.0;   // to the bit/s (DATV-TX: exact PCR timing)
}

bool is_narrow(const Config &c)
{
	return c.sr_ks <= 35;
}

const std::vector<std::pair<int, int>> &picture_sizes()
{
	static const std::vector<std::pair<int, int>> s = {{1920, 1080}, {1280, 720}, {1024, 576}, {960, 540}, {768, 432},
							    {640, 360},   {480, 270},  {320, 180}, {160, 90}};
	return s;
}

Optimised optimise(const Config &in, double obs_fps, const std::string &codec)
{
	Config c = in;
	int sr = c.sr_ks;
	if (obs_fps <= 0)
		obs_fps = 30;
	Optimised o;
	// what a narrow channel can carry: few pictures a second, little or no sound, rare keyframes
	double want_fps;
	if (sr <= 35) {
		want_fps = 5, o.sound = false, o.audio_kbps = 16, o.keyint_s = 10;
	} else if (sr <= 66) {
		want_fps = 7.5, o.sound = false, o.audio_kbps = 16, o.keyint_s = 10;
	} else if (sr <= 125) {
		want_fps = 10, o.sound = true, o.audio_kbps = 16, o.keyint_s = 8;
	} else if (sr <= 250) {
		want_fps = 15, o.sound = true, o.audio_kbps = 24, o.keyint_s = 5;
	} else if (sr <= 333) {
		want_fps = 15, o.sound = true, o.audio_kbps = 24, o.keyint_s = 5;
	} else if (sr <= 500) {
		want_fps = 15, o.sound = true, o.audio_kbps = 32, o.keyint_s = 4;
	} else if (sr <= 1000) {
		want_fps = 25, o.sound = true, o.audio_kbps = 48, o.keyint_s = 3;
	} else if (sr <= 2000) {
		want_fps = 30, o.sound = true, o.audio_kbps = 64, o.keyint_s = 2;
	} else {
		want_fps = 30, o.sound = true, o.audio_kbps = 96, o.keyint_s = 2;
	}
	// a whole divisor of OBS's rate, as close to the wish as it goes (1 to 6)
	int best = 1;
	for (int d = 1; d <= 6; d++)
		if (std::fabs(obs_fps / d - want_fps) < std::fabs(obs_fps / best - want_fps))
			best = d;
	o.fps_divisor = best;
	o.fps = obs_fps / best;
	c.sound = o.sound;
	c.audio_kbps = o.audio_kbps;
	c.fps_divisor = best;
	double ts = ts_bitrate_k(c);
	o.video_k = video_budget_k(c, ts, o.fps);
	// the largest picture the bits can paint: bits per pixel each codec needs for a clean low-rate picture
	double bpp = codec == "av1" ? 0.035 : codec == "hevc" ? 0.04 : 0.07;
	double pixels = o.video_k * 1000 / (o.fps * bpp);
	o.width = 160, o.height = 90;
	for (auto &s : picture_sizes()) {
		if (s.first * (double)s.second <= pixels) {
			o.width = s.first, o.height = s.second;
			break;
		}
	}
	char b[200];
	snprintf(b, sizeof(b), "%d KS: %d x %d at %.4g fps, %s, keyframe every %d s, video %.0f kbit/s", sr, o.width, o.height, o.fps,
		 o.sound ? (std::to_string(o.audio_kbps) + " kbit/s sound").c_str() : "no sound", o.keyint_s, o.video_k);
	o.why = b;
	return o;
}

TableTiming table_timing(const Config &c, double ts_k)
{
	if (is_narrow(c))
		return {100, 2000, 5000, 10000};   // DG7NDV's narrow-band settings
	// PAT+PMT are 2 packets each time: every 100 ms costs 30 kbit/s, too much for a slow channel
	int pat = ts_k < 300 ? 500 : ts_k < 1000 ? 250 : 100;
	int sdt = ts_k < 300 ? 2000 : 1000;
	return {20, pat, sdt, 1000};
}

double channel_overhead_k(const Config &c, double ts_k, double fps)
{
	const double pkt = 188 * 8 / 1000.0;   // kbit per packet
	const double hdr = 188.0 / 184.0;      // TS header on every payload byte
	TableTiming t = table_timing(c, ts_k);
	double tables = 2 * pkt * 1000.0 / t.pat_ms + pkt * 1000.0 / t.sdt_ms + 4 * pkt * 1000.0 / t.guide_ms;
	// PCR: 8 bytes in a video packet, or a whole packet when no video is waiting (allow a quarter of them)
	double pcrs = 1000.0 / t.pcr_ms;
	double pcr = pcrs * (0.75 * 8 * 8 / 1000.0 + 0.25 * pkt);
	// sound: AAC + ADTS (7 bytes per 1024 samples at 48 kHz), PES of about 920 bytes or 200 ms each:
	// 14 header bytes and half a packet of stuffing per PES
	double adts = 47.0 * 7 * 8 / 1000.0;
	double audio_pes = std::max(5.0, c.audio_kbps * 1000.0 / 8 / 920);
	double audio = c.sound ? (c.audio_kbps + adts) * hdr + audio_pes * (14 + 92) * 8 / 1000.0 : 0;
	// video: per picture a PES header with PTS and DTS (19), an access unit delimiter (7) and half a packet of stuffing (92)
	double per_pic = (fps > 0 ? fps : 30) * (19 + 7 + 92) * 8 / 1000.0 * hdr;
	return tables + pcr + audio + per_pic;
}

double video_budget_k(const Config &c, double ts_k, double fps)
{
	double left = ts_k - channel_overhead_k(c, ts_k, fps);
	double v = left / (188.0 / 184.0) * 0.95;
	return std::max(10.0, std::floor(v));
}

int mux_delay_ms(const Config &c, double ts_k)
{
	if (c.mux_delay_ms > 0)
		return c.mux_delay_ms;
	// room to send a full picture ahead of its time: a keyframe can be several times an average frame
	if (ts_k < 60)
		return 4000;
	if (ts_k < 250)
		return 2000;
	if (ts_k < 800)
		return 1200;
	return 800;
}

std::vector<std::string> fec_list(bool dvbs2, const std::string &constel)
{
	if (!dvbs2)
		return {"1/2", "2/3", "3/4", "5/6", "7/8"};
	if (constel == "8psk")
		return {"3/5", "2/3", "3/4", "5/6", "8/9", "9/10"};
	if (constel == "16apsk")
		return {"2/3", "3/4", "4/5", "5/6", "8/9", "9/10"};
	if (constel == "32apsk")
		return {"3/4", "4/5", "5/6", "8/9", "9/10"};
	return {"1/4", "1/3", "2/5", "1/2", "3/5", "2/3", "3/4", "4/5", "5/6", "8/9", "9/10"};
}

std::vector<int> symbol_rates()
{
	return {33, 66, 125, 250, 333, 500, 1000, 1500, 2000};
}

} // namespace datvtx

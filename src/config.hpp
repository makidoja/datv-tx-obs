// DATV-TX for OBS - settings and DVB rate calculations
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <string>
#include <vector>

struct obs_data;
typedef struct obs_data obs_data_t;

namespace datvtx {

enum class RadioType { PlutoF5oeo = 0, UdpOnly = 1, LimeSdr = 2, HackRf = 3, Muntjac = 4, PlutoStd = 5 };
constexpr int kRadioTypes = 6;
/// Radios driven through the modulator helper (datvtx_mod, as in DATV-TX)
inline bool uses_helper(RadioType r)
{
	return r == RadioType::LimeSdr || r == RadioType::HackRf || r == RadioType::Muntjac || r == RadioType::PlutoStd;
}

struct Config {
	// station
	std::string callsign = "M0ABC";
	std::string provider = "DATV-TX";

	// radio
	RadioType radio = RadioType::PlutoF5oeo;
	std::string device;                // Muntjac serial port (blank = find it), standard Pluto: IP or "usb"
	bool hackrf_amp = false;           // HackRF: the +14 dB amplifier
	bool lime_calibrate = true;        // LimeSDR: calibrate at START
	int mod_port = 9601;               // UDP port the modulator helper listens on (127.0.0.1)
	std::string host = "192.168.2.1";  // Pluto (F5OEO) or the UDP receiver
	int udp_port = 8282;
	int mqtt_port = 1883;
	std::string cmd_root;              // blank = cmd/pluto/<callsign the Pluto announces>

	// transmission
	double freq_mhz = 2403.25;
	bool dvbs2 = true;
	std::string constel = "qpsk";      // qpsk 8psk 16apsk 32apsk
	int sr_ks = 333;
	std::string fec = "2/3";
	bool pilots = false;
	bool short_frames = false;
	double rolloff = 0.20;
	double gain_db = -20.0;
	double gain_limit_db = 0.0;

	// encoding
	std::string video_encoder;         // OBS encoder id, blank = x264
	int width = 960, height = 540;
	int fps_divisor = 1;               // OBS frame rate divided by this
	int keyint_s = 5;
	int audio_kbps = 32;
	bool sound = true;                 // off: no sound in the stream at all (more room for the picture)
	bool auto_optimise = true;         // best picture settings whenever the symbol rate changes
	int mux_delay_ms = 0;              // 0 = automatic
	int lip_sync_ms = 0;               // + delays the sound

	// transport stream
	// QO-100 and the guide
	bool spectrum = true;              // BATC wideband spectrum in the dock
	std::string level_targets = "66=+1.0; 125=+0.5; 250=0; 333=0; 500=-0.8";   // LEVEL: dBb by symbol rate
	double level_default_dbb = -1.0;   // above the highest entry
	bool auto_backoff = false;         // turn the power down while over the beacon
	std::string guide_title = "%CALL%";
	std::string guide_text;

	int video_pid = 256, audio_pid = 257, pmt_pid = 4095, service_id = 1, ts_id = 4095, network_id = 1;

	void load(obs_data_t *d);
	void save(obs_data_t *d) const;
};

// --- rates (the same calculation as DATV-TX)

/// Useful TS bitrate of the channel, kbit/s.
double ts_bitrate_k(const Config &c);
/// Video bitrate to ask of the encoder, kbit/s: what is left after the sound and the stream's own overhead, with room
/// to spare (this muxer sends tables and PCR in padding, so the overhead is small).
/// The best picture and sound settings for a channel (from 35 KS up to 4000 KS and beyond).
struct Optimised {
	int width, height;      // picture size
	int fps_divisor;        // OBS frame rate divided by this
	double fps;             // the frame rate that gives
	bool sound;
	int audio_kbps;
	int keyint_s;
	double video_k;         // the video budget with these
	std::string why;        // one line for the log
};
/// codec: "h264", "hevc" or "av1"; obs_fps: OBS's own frame rate.
Optimised optimise(const Config &c, double obs_fps, const std::string &codec);
/// The picture sizes the dock offers, largest first.
const std::vector<std::pair<int, int>> &picture_sizes();

/// How often the muxer sends its tables and PCR, for a configuration and channel rate (ms).
struct TableTiming {
	int pcr_ms, pat_ms, sdt_ms, guide_ms;
};
TableTiming table_timing(const Config &c, double ts_k);
/// Everything in the channel that isn't video, at a frame rate (kbit/s): tables, PCR, guide, sound with its
/// headers, and the per-picture PES/AUD headers and part-filled last packet.
double channel_overhead_k(const Config &c, double ts_k, double fps);
/// The video encoder's bitrate: what's left of the channel after the overhead, less 5 % for the encoder's wander.
double video_budget_k(const Config &c, double ts_k, double fps = 30);
/// Mux delay: how long ahead of the decoder the stream runs (room to send a full picture), ms.
int mux_delay_ms(const Config &c, double ts_k);
/// 35 KS and below: a narrow signal (DG7NDV's settings: PCR every 100 ms, tables less often).
bool is_narrow(const Config &c);

std::vector<std::string> fec_list(bool dvbs2, const std::string &constel);
std::vector<int> symbol_rates();

} // namespace datvtx

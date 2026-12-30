// DATV-TX for OBS - the transmitter: OBS encoders -> muxer -> radio
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "config.hpp"
#include "net.hpp"
#include "radio.hpp"
#include "tsmux.hpp"

#include <obs.h>

#include <atomic>
#include <ctime>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace datvtx {

class Engine {
public:
	static Engine &get();

	/// Called on OBS's UI thread to run something there (set by the dock).
	std::function<void(std::function<void()>)> post_ui = [](std::function<void()> f) { f(); };
	/// Log lines for the dock (any thread).
	std::function<void(const std::string &)> on_log;
	/// State changed (any thread).
	std::function<void()> on_state;

	enum class State { Stopped, Starting, Running, Stopping };
	State state() const { return state_; }
	bool ptt() const { return ptt_; }
	bool supports_ptt() const { return supports_ptt_; }

	/// START: connects to the radio (on a worker thread), then starts OBS's encoders and the muxer.
	void start(const Config &c);
	void stop();
	void set_ptt(bool on);
	void set_gain(double db);
	void set_frequency(double mhz);
	void set_lip_sync_ms(int ms) { mux_.set_audio_offset_ms(ms); }
	void set_guide(const std::string &title, const std::string &text) { mux_.set_guide(title, text); }
	/// H.264 / H.265 / AV1 of what is running (or chosen)
	std::string codec_label() const { return codec_label_; }
	double fps() const { return fps_; }
	time_t started() const { return started_; }
	time_t ptt_since() const { return ptt_since_; }
	int pcr_ms() const { return pcr_ms_; }

	MuxStats stats() { return mux_.stats(); }
	double ts_k() const { return ts_k_; }
	double video_k() const { return video_k_; }
	std::string encoder_name() const { return encoder_name_; }

	void log(const std::string &s);

	// from the OBS output
	void on_packet(obs_output_t *out, struct encoder_packet *pkt);
	void on_output_stopped(int code);

	static void register_output();

	/// H.264 and H.265 video encoders OBS offers: (id, display name).
	static std::vector<std::pair<std::string, std::string>> video_encoders();

private:
	void start_obs(const Config &c);
	void release_obs();
	void set_state(State s);

	std::atomic<State> state_{State::Stopped};
	std::atomic<bool> ptt_{false}, supports_ptt_{false};
	std::unique_ptr<Radio> radio_;
	std::mutex radio_m_;
	TsMux mux_;
	UdpSender udp_;
	obs_output_t *output_ = nullptr;
	obs_encoder_t *venc_ = nullptr, *aenc_ = nullptr;
	std::vector<uint8_t> vheader_;
	bool vheader_done_ = false;
	double ts_k_ = 0, video_k_ = 0;
	std::string encoder_name_, codec_label_;
	double fps_ = 0;
	time_t started_ = 0, ptt_since_ = 0;
	int pcr_ms_ = 20;
};

} // namespace datvtx

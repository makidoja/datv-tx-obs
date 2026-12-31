// DATV-TX for OBS - the transmitter: OBS encoders -> muxer -> radio
// SPDX-License-Identifier: GPL-3.0-or-later
#include "engine.hpp"

#include <obs-module.h>
#include <plugin-support.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <thread>

namespace datvtx {

Engine &Engine::get()
{
	static Engine e;
	return e;
}

void Engine::log(const std::string &s)
{
	obs_log(LOG_INFO, "%s", s.c_str());
	if (on_log)
		on_log(s);
}

void Engine::set_state(State s)
{
	state_ = s;
	if (on_state)
		on_state();
}

// ------------------------------------------------------------------ the OBS output

static const char *out_name(void *)
{
	return "DATV-TX";
}
static void *out_create(obs_data_t *, obs_output_t *o)
{
	return o;
}
static void out_destroy(void *) {}
static bool out_start(void *p)
{
	auto o = (obs_output_t *)p;
	if (!obs_output_can_begin_data_capture(o, 0))
		return false;
	if (!obs_output_initialize_encoders(o, 0))
		return false;
	return obs_output_begin_data_capture(o, 0);
}
static void out_stop(void *p, uint64_t)
{
	obs_output_end_data_capture((obs_output_t *)p);
}
static void out_packet(void *p, struct encoder_packet *pkt)
{
	if (pkt)
		Engine::get().on_packet((obs_output_t *)p, pkt);
}

void Engine::register_output()
{
	static obs_output_info info = {};
	info.id = "datvtx_output";
	info.flags = OBS_OUTPUT_AV | OBS_OUTPUT_ENCODED;
	info.encoded_video_codecs = "h264;hevc;av1";
	info.encoded_audio_codecs = "aac";
	info.get_name = out_name;
	info.create = out_create;
	info.destroy = out_destroy;
	info.start = out_start;
	info.stop = out_stop;
	info.encoded_packet = out_packet;
	obs_register_output(&info);
	// the same without sound (the stream carries video only)
	static obs_output_info vinfo = info;
	vinfo.id = "datvtx_output_video";
	vinfo.flags = OBS_OUTPUT_VIDEO | OBS_OUTPUT_ENCODED;
	vinfo.encoded_audio_codecs = nullptr;
	obs_register_output(&vinfo);
}

std::vector<std::pair<std::string, std::string>> Engine::video_encoders()
{
	std::vector<std::pair<std::string, std::string>> v;
	const char *id = nullptr;
	for (size_t i = 0; obs_enum_encoder_types(i, &id); i++) {
		if (obs_get_encoder_type(id) != OBS_ENCODER_VIDEO)
			continue;
		uint32_t caps = obs_get_encoder_caps(id);
		if (caps & (OBS_ENCODER_CAP_DEPRECATED | OBS_ENCODER_CAP_INTERNAL))
			continue;
		const char *codec = obs_get_encoder_codec(id);
		if (!codec || (strcmp(codec, "h264") != 0 && strcmp(codec, "hevc") != 0 && strcmp(codec, "av1") != 0))
			continue;
		const char *name = obs_encoder_get_display_name(id);
		const char *tag = strcmp(codec, "hevc") == 0 ? "H.265  " : strcmp(codec, "av1") == 0 ? "AV1    " : "H.264  ";
		std::string label = std::string(tag) + (name ? name : id);
		v.emplace_back(id, label);
	}
	return v;
}

void Engine::on_packet(obs_output_t *out, struct encoder_packet *pkt)
{
	if (pkt->type == OBS_ENCODER_VIDEO) {
		if (!vheader_done_) {
			vheader_done_ = true;
			uint8_t *h = nullptr;
			size_t n = 0;
			obs_encoder_t *enc = obs_output_get_video_encoder(out);
			if (enc && obs_encoder_get_extra_data(enc, &h, &n) && h && n)
				vheader_.assign(h, h + n);
		}
		int64_t off_us = pkt->timebase_den ? (pkt->pts - pkt->dts) * 1000000ll * pkt->timebase_num / pkt->timebase_den : 0;
		mux_.push_video(pkt->data, pkt->size, pkt->sys_dts_usec + off_us, pkt->sys_dts_usec, pkt->keyframe,
				vheader_.empty() ? nullptr : vheader_.data(), vheader_.size());
	} else if (pkt->type == OBS_ENCODER_AUDIO) {
		mux_.push_audio(pkt->data, pkt->size, pkt->sys_dts_usec);
	}
}

void Engine::on_output_stopped(int code)
{
	if (code != OBS_OUTPUT_SUCCESS && state_ == State::Running) {
		log("OBS stopped the output (code " + std::to_string(code) + ").");
		stop();
	}
}

static void output_stopped(void *, calldata_t *cd)
{
	int code = (int)calldata_int(cd, "code");
	auto &e = Engine::get();
	e.post_ui([code] { Engine::get().on_output_stopped(code); });
}

// ------------------------------------------------------------------ start / stop

void Engine::start(const Config &c)
{
	if (state_ != State::Stopped)
		return;
	set_state(State::Starting);
	ts_k_ = ts_bitrate_k(c);
	std::thread([this, c] {
		auto radio = Radio::create(c.radio);
		radio->log = [this](const std::string &s) { log(s); };
		std::string err;
		bool ok = radio->open(c, err);
		post_ui([this, c, ok, err, r = radio.release()]() mutable {
			std::unique_ptr<Radio> rp(r);
			if (!ok) {
				log("START failed: " + err);
				set_state(State::Stopped);
				return;
			}
			{
				std::lock_guard<std::mutex> l(radio_m_);
				radio_ = std::move(rp);
				supports_ptt_ = radio_->supports_ptt();
				if (radio_->exact_ts_k() > 0)
					ts_k_ = radio_->exact_ts_k();   // the modulator's own rate (LimeSDR, HackRF, Muntjac...)
			}
			{
				struct obs_video_info ovi;
				double fps = obs_get_video_info(&ovi) && ovi.fps_den ? (double)ovi.fps_num / ovi.fps_den / std::max(1, c.fps_divisor) : 30;
				video_k_ = video_budget_k(c, ts_k_, fps);
			}
			start_obs(c);
		});
	}).detach();
}

void Engine::start_obs(const Config &c)
{
	{
		struct obs_video_info ovi;
		fps_ = obs_get_video_info(&ovi) && ovi.fps_den ? (double)ovi.fps_num / ovi.fps_den / std::max(1, c.fps_divisor) : 0;
	}
	std::string id = c.video_encoder.empty() ? "obs_x264" : c.video_encoder;
	const char *codec = obs_get_encoder_codec(id.c_str());
	if (!codec) {
		log("The video encoder \"" + id + "\" isn't available: using x264.");
		id = "obs_x264";
		codec = "h264";
	}
	bool hevc = strcmp(codec, "hevc") == 0;
	bool av1 = strcmp(codec, "av1") == 0;
	codec_label_ = av1 ? "AV1" : hevc ? "H.265" : "H.264";
	const char *dn = obs_encoder_get_display_name(id.c_str());
	encoder_name_ = dn ? dn : id;

	// the encoders
	obs_data_t *vs = obs_data_create();
	obs_data_set_int(vs, "bitrate", (int)video_k_);
	obs_data_set_string(vs, "rate_control", "CBR");
	obs_data_set_int(vs, "keyint_sec", c.keyint_s);
	obs_data_set_int(vs, "bf", 0);
	if (id == "ffmpeg_svt_av1") {
		// SVT-AV1's CBR overshoots by up to ~70 % on busy pictures and overfills the channel. Capped CRF does not:
		// CRF 30 with a ceiling (mbr) at 93 % of the video budget, a short hierarchy for low delay (as DATV-TX).
		obs_data_set_string(vs, "rate_control", "CQP");
		obs_data_set_int(vs, "cqp", 30);
		obs_data_set_int(vs, "preset", 9);
		char opts[160];
		snprintf(opts, sizeof(opts), "svtav1-params=tune=0:hierarchical-levels=3:mbr=%d",
			 (int)std::max(10.0, std::floor(video_k_ * 0.93)));
		obs_data_set_string(vs, "ffmpeg_opts", opts);
	} else if (id == "ffmpeg_aom_av1") {
		obs_data_set_int(vs, "preset", 8);   // cpu-used 8: the fastest realtime setting
	}
	venc_ = obs_video_encoder_create(id.c_str(), "DATV-TX video", vs, nullptr);
	obs_data_release(vs);
	if (c.sound) {
		obs_data_t *as = obs_data_create();
		obs_data_set_int(as, "bitrate", c.audio_kbps);
		aenc_ = obs_audio_encoder_create("ffmpeg_aac", "DATV-TX audio", as, 0, nullptr);
		obs_data_release(as);
	}
	if (!venc_ || (c.sound && !aenc_)) {
		log("START failed: OBS couldn't create the encoders.");
		release_obs();
		stop();
		return;
	}
	// Scale on the GPU, as OBS's own outputs do (AdvancedOutput: scaled size + GPU scale type). Without a GPU scale
	// type, encoders fed from the GPU (NVENC, AMF, QuickSync) ignore the scaled size and encode OBS's whole canvas.
	obs_encoder_set_scaled_size(venc_, (uint32_t)c.width, (uint32_t)c.height);
	obs_encoder_set_gpu_scale_type(venc_, OBS_SCALE_BICUBIC);
	{
		struct obs_video_info ovi;
		if (obs_get_video_info(&ovi)) {
			if ((int)ovi.output_width < c.width || (int)ovi.output_height < c.height)
				log("Note: the picture size " + std::to_string(c.width) + " x " + std::to_string(c.height) +
				    " is larger than OBS's output (" + std::to_string(ovi.output_width) + " x " +
				    std::to_string(ovi.output_height) + ", Settings - Video): it's scaled up, which costs bits for nothing.");
		}
	}
	if (c.fps_divisor > 1)
		obs_encoder_set_frame_rate_divisor(venc_, (uint32_t)c.fps_divisor);
	obs_encoder_set_video(venc_, obs_get_video());
	if (aenc_)
		obs_encoder_set_audio(aenc_, obs_get_audio());

	// the muxer, sending to the radio
	MuxConfig m;
	m.bps = ts_k_ * 1000.0;
	m.video_pid = c.video_pid;
	m.audio_pid = c.audio_pid;
	m.pmt_pid = c.pmt_pid;
	m.service_id = c.service_id;
	m.ts_id = c.ts_id;
	m.network_id = c.network_id;
	m.service_name = c.callsign;
	m.provider = c.provider;
	m.video_type = av1 ? kStreamTypeAv1 : hevc ? kStreamTypeHevc : kStreamTypeH264;
	m.has_audio = c.sound;
	audio_t *audio = obs_get_audio();
	m.audio_rate = (int)audio_output_get_sample_rate(audio);
	m.audio_channels = (int)audio_output_get_channels(audio);
	bool narrow = is_narrow(c);
	TableTiming tt = table_timing(c, ts_k_);
	m.pcr_ms = tt.pcr_ms;
	m.guide_ms = tt.guide_ms;
	m.pat_ms = tt.pat_ms;
	m.sdt_ms = tt.sdt_ms;
	pcr_ms_ = m.pcr_ms;
	m.delay_ms = mux_delay_ms(c, ts_k_);
	std::string err;
	Radio *radio;
	{
		std::lock_guard<std::mutex> l(radio_m_);
		radio = radio_.get();
	}
	if (!udp_.open(radio->ts_host, radio->ts_port, err)) {
		log("START failed: " + err);
		release_obs();
		stop();
		return;
	}
	mux_.start(m, [this](const uint8_t *d, size_t n) { udp_.send(d, n); });

	vheader_.clear();
	vheader_done_ = false;
	output_ = obs_output_create(c.sound ? "datvtx_output" : "datvtx_output_video", "DATV-TX", nullptr, nullptr);
	obs_output_set_video_encoder(output_, venc_);
	if (aenc_)
		obs_output_set_audio_encoder(output_, aenc_, 0);
	signal_handler_connect(obs_output_get_signal_handler(output_), "stop", output_stopped, nullptr);
	if (!obs_output_start(output_)) {
		const char *e = obs_output_get_last_error(output_);
		log(std::string("START failed: OBS couldn't start the encoders") + (e ? std::string(": ") + e : std::string(".")));
		stop();
		return;
	}
	char line[256];
	std::string snd = c.sound ? std::to_string(c.audio_kbps) + " kbit/s sound" : std::string("no sound");
	snprintf(line, sizeof(line), "On: %s, %u x %u at %.4g fps, video %d kbit/s, %s, channel %.1f kbit/s, mux delay %d ms.",
		 encoder_name_.c_str(), (unsigned)c.width, (unsigned)c.height, fps_, (int)video_k_, snd.c_str(), ts_k_, m.delay_ms);
	log(line);
	if (narrow)
		log("Narrow signal: PCR every 100 ms, tables every 2-5 s (DG7NDV's settings).");
	started_ = time(nullptr);
	ptt_since_ = 0;
	set_state(State::Running);
}

void Engine::release_obs()
{
	if (output_) {
		signal_handler_disconnect(obs_output_get_signal_handler(output_), "stop", output_stopped, nullptr);
		if (obs_output_active(output_))
			obs_output_force_stop(output_);
		obs_output_release(output_);
		output_ = nullptr;
	}
	if (venc_)
		obs_encoder_release(venc_);
	if (aenc_)
		obs_encoder_release(aenc_);
	venc_ = aenc_ = nullptr;
}

void Engine::stop()
{
	if (state_ == State::Stopped || state_ == State::Stopping)
		return;
	set_state(State::Stopping);
	ptt_ = false;
	ptt_since_ = 0;
	started_ = 0;
	std::unique_ptr<Radio> radio;
	{
		std::lock_guard<std::mutex> l(radio_m_);
		radio = std::move(radio_);
	}
	if (radio)
		radio->close();   // muted first, then the stream stops
	release_obs();
	auto s = mux_.stats();
	mux_.stop();
	udp_.close();
	if (s.packets) {
		char line[200];
		snprintf(line, sizeof(line), "Stopped after %.0f s: %llu packets, %.0f %% padding, %llu late.", s.seconds,
			 (unsigned long long)s.packets, s.packets ? 100.0 * s.nulls / s.packets : 0.0, (unsigned long long)s.late);
		log(line);
	} else {
		log("Stopped.");
	}
	set_state(State::Stopped);
}

void Engine::set_ptt(bool on)
{
	std::lock_guard<std::mutex> l(radio_m_);
	if (!radio_ || state_ != State::Running || !radio_->supports_ptt())
		return;
	radio_->set_ptt(on);
	ptt_ = on;
	ptt_since_ = on ? time(nullptr) : 0;
	log(on ? "PTT ON." : "PTT OFF.");
	if (on_state)
		on_state();
}

void Engine::set_gain(double db)
{
	std::lock_guard<std::mutex> l(radio_m_);
	if (radio_)
		radio_->set_gain(db);
}

void Engine::set_frequency(double mhz)
{
	std::lock_guard<std::mutex> l(radio_m_);
	if (radio_)
		radio_->set_frequency(mhz);
}

} // namespace datvtx

// DATV-TX for OBS - the radios
// SPDX-License-Identifier: GPL-3.0-or-later
#include "radio.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <thread>

namespace datvtx {

std::string fmt(double v, int decimals)
{
	char b[64];
	snprintf(b, sizeof(b), "%.*f", decimals, v);
	std::string s = b;
	// no locale: always a point
	std::replace(s.begin(), s.end(), ',', '.');
	if (s.find('.') != std::string::npos) {
		while (!s.empty() && s.back() == '0')
			s.pop_back();
		if (!s.empty() && s.back() == '.')
			s.pop_back();
	}
	return s;
}

std::unique_ptr<Radio> Radio::create(RadioType t)
{
	if (t == RadioType::UdpOnly)
		return std::make_unique<UdpRadio>();
	return std::make_unique<F5oeoRadio>();
}

// ------------------------------------------------------------------ F5OEO

std::vector<std::pair<std::string, std::string>> F5oeoRadio::commands(const Config &c)
{
	double gain = std::min(c.gain_db, c.gain_limit_db);
	return {
		{"tx/mute", "1"},
		{"tx/dvbs2/tssourceaddress", c.host + ":" + std::to_string(c.udp_port)},
		{"tx/gain", fmt(gain, 2)},
		{"tx/frequency", fmt(c.freq_mhz, 6) + "e6"},
		{"tx/dvbs2/sr", std::to_string(c.sr_ks * 1000)},
		{"tx/nco", "0"},
		{"tx/stream/mode", c.dvbs2 ? "dvbs2-ts" : "dvbs"},
		{"tx/dvbs2/fec", c.fec},
		{"tx/dvbs2/constel", c.dvbs2 ? c.constel : "qpsk"},
		{"tx/dvbs2/pilots", c.pilots ? "1" : "0"},
		{"tx/dvbs2/frame", c.short_frames ? "short" : "long"},
		{"tx/dvbs2/fecmode", "fixed"},
		{"tx/dvbs2/agcgain", "-100"},
		{"tx/dvbs2/gainvariable", "0"},
		{"tx/dvbs2/digitalgain", "0"},
		{"tx/dvbs2/tssourcemode", "0"},
		{"tx/dvbs2/firfilter", c.rolloff < 0.175 ? "1" : "0"},
	};
}

std::string F5oeoRadio::root()
{
	std::lock_guard<std::mutex> l(m_);
	if (!cfg_root_.empty())
		return cfg_root_;
	return "cmd/pluto/" + (heard_call_.empty() ? my_call_ : heard_call_);
}

void F5oeoRadio::cmd(const std::string &sub, const std::string &value)
{
	mqtt_.publish(root() + "/" + sub, value);
}

bool F5oeoRadio::open(const Config &c, std::string &err)
{
	ts_host = c.host;
	ts_port = c.udp_port;
	limit_db_ = c.gain_limit_db;
	{
		std::lock_guard<std::mutex> l(m_);
		my_call_ = c.callsign;
		cfg_root_ = c.cmd_root;
		while (!cfg_root_.empty() && cfg_root_.back() == '/')
			cfg_root_.pop_back();
		heard_call_.clear();
	}
	// the Pluto announces itself as dt/pluto/<callsign>/...: commands go to that callsign
	mqtt_.on_message([this](const std::string &topic, const std::string &) {
		const std::string pre = "dt/pluto/";
		if (topic.compare(0, pre.size(), pre) != 0)
			return;
		auto end = topic.find('/', pre.size());
		if (end == std::string::npos)
			return;
		std::lock_guard<std::mutex> l(m_);
		if (heard_call_.empty())
			heard_call_ = topic.substr(pre.size(), end - pre.size());
	});
	if (!mqtt_.connect(c.host, c.mqtt_port, "datvtx-obs", err)) {
		err = "Pluto " + c.host + ": " + err + " (is it the F5OEO firmware, and switched on?)";
		return false;
	}
	mqtt_.subscribe("dt/#");
	for (int i = 0; i < 40; i++) {   // up to 4 s for the Pluto's first status message
		{
			std::lock_guard<std::mutex> l(m_);
			if (!heard_call_.empty() || !cfg_root_.empty())
				break;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
	}
	{
		std::lock_guard<std::mutex> l(m_);
		if (cfg_root_.empty() && heard_call_.empty())
			log("The Pluto sent no status over MQTT, so its callsign is unknown: sending commands to cmd/pluto/" + my_call_ + ".");
		else if (cfg_root_.empty() && heard_call_ != my_call_)
			log("This Pluto answers to \"" + heard_call_ + "\": sending commands to cmd/pluto/" + heard_call_ + ".");
	}
	for (auto &kv : commands(c))
		cmd(kv.first, kv.second);
	log("Pluto set up: " + std::string(c.dvbs2 ? "DVB-S2 " : "DVB-S ") + c.constel + " " + std::to_string(c.sr_ks) + " KS FEC " + c.fec + ", " +
	    fmt(c.freq_mhz, 3) + " MHz, muted");
	return true;
}

void F5oeoRadio::set_ptt(bool on)
{
	cmd("tx/mute", on ? "0" : "1");
}

void F5oeoRadio::set_gain(double db)
{
	cmd("tx/gain", fmt(std::min(db, limit_db_), 2));
}

void F5oeoRadio::set_frequency(double mhz)
{
	cmd("tx/frequency", fmt(mhz, 6) + "e6");
}

void F5oeoRadio::close()
{
	if (mqtt_.connected()) {
		cmd("tx/mute", "1");
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
		log("Pluto muted.");
	}
	mqtt_.close();
}

// ------------------------------------------------------------------ UDP only

bool UdpRadio::open(const Config &c, std::string &err)
{
	(void)err;
	ts_host = c.host;
	ts_port = c.udp_port;
	log("Sending the stream to " + c.host + ":" + std::to_string(c.udp_port) + " (UDP).");
	return true;
}

} // namespace datvtx

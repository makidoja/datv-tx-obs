// DATV-TX for OBS - the radios
// SPDX-License-Identifier: GPL-3.0-or-later
#include "radio.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cctype>
#include <cmath>
#include <cstdlib>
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
	if (uses_helper(t))
		return std::make_unique<HelperRadio>(t);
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
	if (c.rolloff > 0.21)
		log("The F5OEO firmware has roll-off 0.20 or 0.15 only: sending 0.20.");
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

// ------------------------------------------------------------------ modulator helper (LimeSDR, HackRF, Muntjac, Pluto)

std::string HelperRadio::helper_dir, HelperRadio::calibration_dir;

std::string HelperRadio::helper_exe()
{
#ifdef _WIN32
	return helper_dir + "/datvtx_mod.exe";
#else
	return helper_dir + "/datvtx_mod";
#endif
}

const char *HelperRadio::kind(RadioType t)
{
	switch (t) {
	case RadioType::LimeSdr:
		return "lime";
	case RadioType::HackRf:
		return "hackrf";
	case RadioType::Muntjac:
		return "muntjac";
	case RadioType::PlutoStd:
		return "pluto";
	default:
		return "null";
	}
}

std::string HelperRadio::name() const
{
	switch (type_) {
	case RadioType::LimeSdr:
		return "LimeSDR";
	case RadioType::HackRf:
		return "HackRF";
	case RadioType::Muntjac:
		return "Muntjac";
	default:
		return "Pluto (standard firmware)";
	}
}

std::vector<std::string> HelperRadio::mod_args(const Config &c)
{
	std::vector<std::string> a = {"--sr", std::to_string(c.sr_ks * 1000), "--standard", c.dvbs2 ? "dvbs2" : "dvbs", "--const",
				      c.dvbs2 ? c.constel : "qpsk", "--fec", c.fec, "--rolloff", fmt(c.dvbs2 ? c.rolloff : 0.35, 2)};
	if (c.dvbs2 && c.pilots)
		a.push_back("--pilots");
	if (c.dvbs2 && c.short_frames)
		a.push_back("--short");
	return a;
}

void HelperRadio::on_line(const std::string &raw)
{
	std::string l = raw;
	while (!l.empty() && (l.back() == '\r' || l.back() == ' '))
		l.pop_back();
	if (l.rfind("READY", 0) == 0 || l.rfind("ERROR", 0) == 0) {
		std::lock_guard<std::mutex> g(m_);
		if (ready_.empty()) {
			ready_ = l;
			cv_.notify_all();
			return;
		}
	}
	if (l.rfind("STAT ", 0) == 0 || l.rfind("PTT ", 0) == 0 || l.empty())
		return;
	if (l.rfind("ERROR", 0) == 0 || l.rfind("WARN", 0) == 0 || l.rfind("MJ ", 0) == 0 || l.rfind("GAIN ", 0) == 0 ||
	    l.rfind("FREQ ", 0) == 0)
		log(name() + ": " + l);
}

bool HelperRadio::open(const Config &c, std::string &err)
{
	std::string exe = helper_exe();
	{
		FILE *f = fopen(exe.c_str(), "rb");
		if (!f) {
			err = "the modulator (" + exe + ") is missing from the plugin";
			return false;
		}
		fclose(f);
	}
	limit_db_ = c.gain_limit_db;
	ts_host = "127.0.0.1";
	ts_port = c.mod_port;

	// the exact stream rate from the modulator itself (as DATV-TX)
	std::vector<std::string> args = {"--bitrate", "--radio", kind(type_)};
	auto ma = mod_args(c);
	args.insert(args.end(), ma.begin(), ma.end());
	std::string out;
	if (!ChildProcess::run(exe, args, helper_dir, 5000, out, err))
		return false;
	auto b = out.find("BITRATE ");
	if (b == std::string::npos) {
		auto e = out.find("ERROR ");
		err = e != std::string::npos ? out.substr(e + 6, out.find('\n', e) - e - 6) : "the modulator gave no bitrate";
		return false;
	}
	ts_k_ = std::floor(atof(out.c_str() + b + 8)) / 1000.0;

	double gain = std::min(c.gain_db, c.gain_limit_db);
	args = {"--radio", kind(type_), "--freq", fmt(std::round(c.freq_mhz * 1e6), 0), "--gain", fmt(gain, 2), "--port",
		std::to_string(c.mod_port), "--bind", "127.0.0.1"};
	args.insert(args.end(), ma.begin(), ma.end());
	if (type_ == RadioType::Muntjac) {
		std::string port = c.device.empty() ? find_usb_serial("2E8A", "000A") : c.device;
#ifdef _WIN32
		if (!port.empty() && std::isdigit((unsigned char)port[0]))
			port = "COM" + port;
#endif
		if (port.empty()) {
			err = "no Muntjac found - plug it in (USB 2E8A:000A), or enter its serial port in Device";
			return false;
		}
		args.insert(args.end(), {"--device", port});
		if (!calibration_dir.empty())
			args.insert(args.end(), {"--driver-dir", calibration_dir});
	}
	if (type_ == RadioType::PlutoStd) {
		std::string ip = c.device.empty() ? c.host : c.device;
		args.insert(args.end(), {"--device", ip == "usb" || ip.find(':') != std::string::npos ? ip : "ip:" + ip});
	}
	if (type_ == RadioType::HackRf && c.hackrf_amp)
		args.push_back("--amp");
	if (type_ == RadioType::LimeSdr && !c.lime_calibrate)
		args.push_back("--no-cal");
	args.insert(args.end(), {"--driver-dir", helper_dir});

	std::string line;
	for (auto &a : args)
		line += " " + a;
	log("Starting the " + name() + " modulator: datvtx_mod" + line);
	{
		std::lock_guard<std::mutex> g(m_);
		ready_.clear();
		closing_ = false;
	}
	if (!proc_.start(exe, args, helper_dir, [this](const std::string &l) { on_line(l); }, err))
		return false;
	std::unique_lock<std::mutex> g(m_);
	// LimeSDR calibration can take several seconds
	if (!cv_.wait_for(g, std::chrono::seconds(30), [this] { return !ready_.empty() || !proc_.running(); })) {
		g.unlock();
		proc_.kill();
		err = "the " + name() + " modulator didn't start within 30 s";
		return false;
	}
	std::string r = ready_;
	g.unlock();
	if (r.rfind("READY", 0) != 0) {
		proc_.kill();
		err = r.size() > 6 ? r.substr(6) : "the " + name() + " modulator stopped";
		return false;
	}
	log(name() + " ready (" + r.substr(std::min<size_t>(6, r.size())) + "), stream " + fmt(ts_k_, 3) + " kbit/s, carrier muted");
	return true;
}

void HelperRadio::set_ptt(bool on)
{
	proc_.write_line(on ? "ptt 1" : "ptt 0");
}

void HelperRadio::set_gain(double db)
{
	proc_.write_line("gain " + fmt(std::min(db, limit_db_), 2));
}

void HelperRadio::set_frequency(double mhz)
{
	proc_.write_line("freq " + fmt(std::round(mhz * 1e6), 0));
}

void HelperRadio::close()
{
	{
		std::lock_guard<std::mutex> g(m_);
		if (closing_)
			return;
		closing_ = true;
	}
	if (proc_.running()) {
		proc_.write_line("ptt 0");
		proc_.stop(4000);
		log(name() + " stopped.");
	} else {
		proc_.kill();
	}
}

} // namespace datvtx

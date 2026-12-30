// DATV-TX for OBS - the radios: F5OEO Pluto (MQTT control + UDP stream) and plain UDP
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "config.hpp"
#include "mqtt.hpp"
#include "process.hpp"

#include <condition_variable>

#include <functional>
#include <memory>
#include <mutex>
#include <string>

namespace datvtx {

using LogFn = std::function<void(const std::string &)>;

class Radio {
public:
	virtual ~Radio() = default;
	virtual std::string name() const = 0;
	/// Connects and sets the transmission up, muted. Blocking (a few seconds at most).
	virtual bool open(const Config &c, std::string &err) = 0;
	virtual bool supports_ptt() const { return false; }
	virtual void set_ptt(bool on) { (void)on; }
	virtual void set_gain(double db) { (void)db; }
	virtual void set_frequency(double mhz) { (void)mhz; }
	/// Mutes and lets go.
	virtual void close() {}
	/// The radio's exact transport stream rate, when it says (kbit/s); 0 = work it out.
	virtual double exact_ts_k() const { return 0; }
	/// Where the transport stream goes.
	std::string ts_host;
	int ts_port = 0;
	LogFn log = [](const std::string &) {};

	static std::unique_ptr<Radio> create(RadioType t);
};

/// Pluto with F5OEO firmware (PlutoDVB2): commands over MQTT (cmd/pluto/<callsign>/...), the stream to UDP 8282.
class F5oeoRadio : public Radio {
public:
	std::string name() const override { return "Pluto (F5OEO firmware)"; }
	bool open(const Config &c, std::string &err) override;
	bool supports_ptt() const override { return true; }
	void set_ptt(bool on) override;
	void set_gain(double db) override;
	void set_frequency(double mhz) override;
	void close() override;
	/// The commands for a configuration, in order (topic below the root, value). Public for tests.
	static std::vector<std::pair<std::string, std::string>> commands(const Config &c);

private:
	void cmd(const std::string &sub, const std::string &value);
	std::string root();
	Mqtt mqtt_;
	std::mutex m_;
	std::string heard_call_, cfg_root_, my_call_;
	double limit_db_ = 0;
};

/// Any receiver of a UDP transport stream (Portsdown, Tezuka in stream mode, a PC): no control, no PTT.
class UdpRadio : public Radio {
public:
	std::string name() const override { return "UDP stream"; }
	bool open(const Config &c, std::string &err) override;
};

/// LimeSDR, HackRF, Muntjac, Pluto with the standard firmware: through the modulator helper datvtx_mod (DATV-TX's,
/// F5OEO libdvbmod), which takes the stream on UDP and is controlled on its stdin.
class HelperRadio : public Radio {
public:
	explicit HelperRadio(RadioType t) : type_(t) {}
	~HelperRadio() override { close(); }
	std::string name() const override;
	bool open(const Config &c, std::string &err) override;
	bool supports_ptt() const override { return true; }
	void set_ptt(bool on) override;
	void set_gain(double db) override;
	void set_frequency(double mhz) override;
	void close() override;
	double exact_ts_k() const override { return ts_k_; }

	/// Where datvtx_mod and the SDR libraries are, and where Muntjac calibration files (.mjo) go. Set at load.
	static std::string helper_dir, calibration_dir;
	static std::string helper_exe();
	/// The modulator's arguments for a configuration (without --radio/--freq/--gain/--port). Public for tests.
	static std::vector<std::string> mod_args(const Config &c);
	static const char *kind(RadioType t);

private:
	void on_line(const std::string &l);
	RadioType type_;
	ChildProcess proc_;
	std::mutex m_;
	std::condition_variable cv_;
	std::string ready_;
	double ts_k_ = 0, limit_db_ = 0;
	bool closing_ = false;
};

std::string fmt(double v, int decimals);

} // namespace datvtx

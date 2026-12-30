// DATV-TX for OBS - the radios: F5OEO Pluto (MQTT control + UDP stream) and plain UDP
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "config.hpp"
#include "mqtt.hpp"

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

std::string fmt(double v, int decimals);

} // namespace datvtx

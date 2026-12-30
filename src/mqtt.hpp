// DATV-TX for OBS - a small MQTT 3.1.1 client (QoS 0), enough to drive an F5OEO Pluto
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "net.hpp"

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace datvtx {

class Mqtt {
public:
	using OnMessage = std::function<void(const std::string &topic, const std::string &payload)>;

	~Mqtt() { close(); }
	bool connect(const std::string &host, int port, const std::string &client_id, std::string &err);
	bool publish(const std::string &topic, const std::string &payload);
	bool subscribe(const std::string &filter);
	void on_message(OnMessage cb) { cb_ = std::move(cb); }
	bool connected() const { return connected_; }
	void close();

	// packet building, public for tests
	static std::vector<uint8_t> connect_packet(const std::string &client_id, int keepalive_s);
	static std::vector<uint8_t> publish_packet(const std::string &topic, const std::string &payload);
	static std::vector<uint8_t> subscribe_packet(uint16_t id, const std::string &filter);
	/// Parses one PUBLISH from the start of buf; returns bytes used, 0 if incomplete, -1 if not a PUBLISH (skip used bytes
	/// via out_skip).
	static int parse(const uint8_t *buf, size_t len, int &type, std::string &topic, std::string &payload, size_t &out_used);

private:
	void reader();
	bool send(const std::vector<uint8_t> &p);

	TcpConn tcp_;
	std::mutex send_m_;
	std::thread thread_;
	std::atomic<bool> connected_{false}, stop_{false};
	OnMessage cb_;
	uint16_t next_id_ = 1;
};

} // namespace datvtx

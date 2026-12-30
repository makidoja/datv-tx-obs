// DATV-TX for OBS - small socket helpers (UDP out, TCP for MQTT), Windows and Linux
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace datvtx {

bool net_init();

class UdpSender {
public:
	UdpSender() = default;
	~UdpSender();
	UdpSender(const UdpSender &) = delete;
	UdpSender &operator=(const UdpSender &) = delete;
	bool open(const std::string &host, int port, std::string &err);
	bool send(const uint8_t *data, size_t len);
	void close();

private:
	intptr_t sock_ = -1;
	unsigned char addr_[32] = {};
	int addr_len_ = 0;
};

class TcpConn {
public:
	TcpConn() = default;
	~TcpConn();
	TcpConn(const TcpConn &) = delete;
	TcpConn &operator=(const TcpConn &) = delete;
	bool connect(const std::string &host, int port, int timeout_ms, std::string &err);
	bool send_all(const uint8_t *data, size_t len);
	/// Reads up to len bytes; waits at most timeout_ms. Returns bytes read, 0 on timeout, -1 on error / closed.
	int recv_some(uint8_t *data, size_t len, int timeout_ms);
	void close();
	bool is_open() const { return sock_ != -1; }

private:
	intptr_t sock_ = -1;
};

} // namespace datvtx

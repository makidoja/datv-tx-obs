// DATV-TX for OBS - a small MQTT 3.1.1 client (QoS 0)
// SPDX-License-Identifier: GPL-3.0-or-later
#include "mqtt.hpp"

#include <chrono>

namespace datvtx {

static void put_len(std::vector<uint8_t> &p, size_t n)
{
	do {
		uint8_t b = n % 128;
		n /= 128;
		if (n)
			b |= 0x80;
		p.push_back(b);
	} while (n);
}

static void put_str(std::vector<uint8_t> &p, const std::string &s)
{
	p.push_back((uint8_t)(s.size() >> 8));
	p.push_back((uint8_t)s.size());
	p.insert(p.end(), s.begin(), s.end());
}

static std::vector<uint8_t> frame(uint8_t type, const std::vector<uint8_t> &body)
{
	std::vector<uint8_t> p = {type};
	put_len(p, body.size());
	p.insert(p.end(), body.begin(), body.end());
	return p;
}

std::vector<uint8_t> Mqtt::connect_packet(const std::string &client_id, int keepalive_s)
{
	std::vector<uint8_t> b;
	put_str(b, "MQTT");
	b.push_back(4);      // protocol level 3.1.1
	b.push_back(0x02);   // clean session
	b.push_back((uint8_t)(keepalive_s >> 8));
	b.push_back((uint8_t)keepalive_s);
	put_str(b, client_id);
	return frame(0x10, b);
}

std::vector<uint8_t> Mqtt::publish_packet(const std::string &topic, const std::string &payload)
{
	std::vector<uint8_t> b;
	put_str(b, topic);
	b.insert(b.end(), payload.begin(), payload.end());
	return frame(0x30, b);
}

std::vector<uint8_t> Mqtt::subscribe_packet(uint16_t id, const std::string &filter)
{
	std::vector<uint8_t> b = {(uint8_t)(id >> 8), (uint8_t)id};
	put_str(b, filter);
	b.push_back(0);   // QoS 0
	return frame(0x82, b);
}

int Mqtt::parse(const uint8_t *buf, size_t len, int &type, std::string &topic, std::string &payload, size_t &used)
{
	used = 0;
	if (len < 2)
		return 0;
	size_t rem = 0, mult = 1, i = 1;
	for (;; i++) {
		if (i >= len)
			return 0;
		rem += (buf[i] & 0x7F) * mult;
		mult *= 128;
		if (!(buf[i] & 0x80))
			break;
		if (i > 4)
			return -1;
	}
	size_t hdr = i + 1;
	if (len < hdr + rem)
		return 0;
	used = hdr + rem;
	type = buf[0] >> 4;
	if (type != 3)
		return -1;
	if (rem < 2)
		return -1;
	size_t tl = ((size_t)buf[hdr] << 8) | buf[hdr + 1];
	if (2 + tl > rem)
		return -1;
	topic.assign((const char *)buf + hdr + 2, tl);
	size_t p = hdr + 2 + tl;
	int qos = (buf[0] >> 1) & 3;
	if (qos)
		p += 2;
	payload.assign((const char *)buf + p, hdr + rem > p ? hdr + rem - p : 0);
	return (int)used;
}

bool Mqtt::connect(const std::string &host, int port, const std::string &client_id, std::string &err)
{
	close();
	if (!tcp_.connect(host, port, 3000, err))
		return false;
	if (!tcp_.send_all(connect_packet(client_id, 30).data(), connect_packet(client_id, 30).size())) {
		err = "MQTT: can't send";
		tcp_.close();
		return false;
	}
	uint8_t ack[4];
	size_t got = 0;
	auto until = std::chrono::steady_clock::now() + std::chrono::seconds(3);
	while (got < 4 && std::chrono::steady_clock::now() < until) {
		int n = tcp_.recv_some(ack + got, 4 - got, 500);
		if (n < 0)
			break;
		got += (size_t)n;
	}
	if (got < 4 || ack[0] != 0x20 || ack[3] != 0) {
		err = "MQTT: the broker on " + host + ":" + std::to_string(port) + " refused the connection";
		tcp_.close();
		return false;
	}
	connected_ = true;
	stop_ = false;
	thread_ = std::thread([this] { reader(); });
	return true;
}

bool Mqtt::send(const std::vector<uint8_t> &p)
{
	std::lock_guard<std::mutex> l(send_m_);
	if (!connected_)
		return false;
	if (!tcp_.send_all(p.data(), p.size())) {
		connected_ = false;
		return false;
	}
	return true;
}

bool Mqtt::publish(const std::string &topic, const std::string &payload)
{
	return send(publish_packet(topic, payload));
}

bool Mqtt::subscribe(const std::string &filter)
{
	return send(subscribe_packet(next_id_++, filter));
}

void Mqtt::reader()
{
	std::vector<uint8_t> buf;
	uint8_t tmp[4096];
	auto last_ping = std::chrono::steady_clock::now();
	while (!stop_ && connected_) {
		int n = tcp_.recv_some(tmp, sizeof(tmp), 250);
		if (n < 0) {
			connected_ = false;
			break;
		}
		buf.insert(buf.end(), tmp, tmp + n);
		for (;;) {
			int type = 0;
			std::string topic, payload;
			size_t used = 0;
			int r = parse(buf.data(), buf.size(), type, topic, payload, used);
			if (r == 0)
				break;
			if (r > 0 && cb_)
				cb_(topic, payload);
			buf.erase(buf.begin(), buf.begin() + (long)used);
			if (used == 0)
				break;
		}
		if (buf.size() > 1 << 20)
			buf.clear();
		if (std::chrono::steady_clock::now() - last_ping > std::chrono::seconds(15)) {
			last_ping = std::chrono::steady_clock::now();
			send({0xC0, 0x00});   // PINGREQ
		}
	}
}

void Mqtt::close()
{
	stop_ = true;
	if (connected_) {
		std::lock_guard<std::mutex> l(send_m_);
		uint8_t disc[2] = {0xE0, 0x00};
		tcp_.send_all(disc, 2);
	}
	connected_ = false;
	if (thread_.joinable())
		thread_.join();
	tcp_.close();
}

} // namespace datvtx

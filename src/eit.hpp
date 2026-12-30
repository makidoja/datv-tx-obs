// DATV-TX for OBS - programme guide (EIT present/following) and time (TDT), DVB EN 300 468
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <cstdint>
#include <ctime>
#include <string>
#include <vector>

namespace datvtx {

using TsPacket = std::array<uint8_t, 188>;

class Guide {
public:
	static constexpr int kMaxTitle = 80, kMaxText = 1500, kBlockMinutes = 15;

	Guide(int service_id, int ts_id, int network_id) : sid_(service_id & 0xFFFF), tsid_(ts_id & 0xFFFF), onid_(network_id & 0xFFFF) {}

	/// Title and text (UTF-8). Returns true when they changed.
	bool set(const std::string &title, const std::string &text);
	bool active() const { return !title_.empty() || !text_.empty(); }
	/// The packets for one go: EIT now (with the title and text), EIT next (empty), TDT.
	std::vector<TsPacket> packets(time_t utc_now);

	// helpers, public for the self test
	static std::string clean(const std::string &s, size_t max_chars);
	static std::vector<uint8_t> dvb_text(const std::string &s, size_t max_bytes);
	static size_t fit(const std::string &s, size_t max_bytes);   // bytes of s that fit, whole characters
	static std::array<uint8_t, 5> dvb_time(time_t utc);

private:
	std::vector<uint8_t> section(int number, const std::vector<uint8_t> *event);
	std::vector<uint8_t> present_event();
	void packetize(int pid, const std::vector<uint8_t> &section, uint8_t &cc, std::vector<TsPacket> &out);

	int sid_, tsid_, onid_;
	std::string title_, text_;
	int version_ = 0;
	uint8_t cc_eit_ = 0, cc_tdt_ = 0;
	time_t block_start_ = 0;
};

} // namespace datvtx

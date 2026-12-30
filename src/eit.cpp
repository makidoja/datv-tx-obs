// DATV-TX for OBS - programme guide (EIT present/following) and time (TDT)
// The same tables as DATV-TX's EIT inserter (idea from DH1RK's OpenTransmitter). DATV-OT and OpenTuner show them.
// SPDX-License-Identifier: GPL-3.0-or-later
#include "eit.hpp"
#include "tsmux.hpp"

#include <cstring>

namespace datvtx {

static bool is_ascii(const std::string &s)
{
	for (unsigned char c : s)
		if (c > 126 || (c < 32 && c != '\n'))
			return false;
	return true;
}

std::string Guide::clean(const std::string &in, size_t max_chars)
{
	std::string s;
	for (size_t i = 0; i < in.size(); i++) {
		unsigned char c = (unsigned char)in[i];
		if (c == '\r') {
			if (i + 1 < in.size() && in[i + 1] == '\n')
				continue;
			c = '\n';
		}
		if (c == '\t')
			c = ' ';
		if (c == '\n' || c >= 32)
			s.push_back((char)c);
	}
	size_t a = s.find_first_not_of(" \n"), b = s.find_last_not_of(" \n");
	s = a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
	// cut to max_chars characters (UTF-8)
	size_t chars = 0, i = 0;
	while (i < s.size() && chars < max_chars) {
		unsigned char c = (unsigned char)s[i];
		i += c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
		chars++;
	}
	return s.substr(0, std::min(i, s.size()));
}

size_t Guide::fit(const std::string &s, size_t max_bytes)
{
	size_t limit = is_ascii(s) ? max_bytes : (max_bytes ? max_bytes - 1 : 0);
	if (s.size() <= limit)
		return s.size();
	size_t n = limit;
	while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80)   // don't cut a character
		n--;
	return n;
}

std::vector<uint8_t> Guide::dvb_text(const std::string &in, size_t max_bytes)
{
	std::string s = in.substr(0, fit(in, max_bytes));
	std::vector<uint8_t> r;
	if (!is_ascii(s))
		r.push_back(0x15);   // UTF-8
	r.insert(r.end(), s.begin(), s.end());
	return r;
}

static uint8_t bcd(int v)
{
	return (uint8_t)(((v / 10) << 4) | (v % 10));
}

std::array<uint8_t, 5> Guide::dvb_time(time_t utc)
{
	long days = (long)(utc / 86400);
	int mjd = (int)(days + 40587);   // 1970-01-01 is MJD 40587
	int secs = (int)(utc % 86400);
	return {(uint8_t)(mjd >> 8), (uint8_t)mjd, bcd(secs / 3600), bcd(secs / 60 % 60), bcd(secs % 60)};
}

bool Guide::set(const std::string &title, const std::string &text)
{
	std::string t = clean(title, kMaxTitle), x = clean(text, kMaxText);
	if (t == title_ && x == text_)
		return false;
	title_ = t;
	text_ = x;
	version_ = (version_ + 1) & 0x1F;
	return true;
}

std::vector<uint8_t> Guide::section(int number, const std::vector<uint8_t> *ev)
{
	std::vector<uint8_t> s = {0x4E, 0, 0, (uint8_t)(sid_ >> 8), (uint8_t)sid_, (uint8_t)(0xC1 | (version_ << 1)),
				  (uint8_t)number, 1, (uint8_t)(tsid_ >> 8), (uint8_t)tsid_, (uint8_t)(onid_ >> 8), (uint8_t)onid_,
				  1, 0x4E};
	if (ev)
		s.insert(s.end(), ev->begin(), ev->end());
	size_t len = s.size() - 3 + 4;
	s[1] = (uint8_t)(0xF0 | (len >> 8));
	s[2] = (uint8_t)len;
	uint32_t c = TsMux::crc32(s.data(), s.size());
	s.push_back((uint8_t)(c >> 24));
	s.push_back((uint8_t)(c >> 16));
	s.push_back((uint8_t)(c >> 8));
	s.push_back((uint8_t)c);
	return s;
}

std::vector<uint8_t> Guide::present_event()
{
	std::vector<uint8_t> d;
	auto name = dvb_text(title_, kMaxTitle);
	size_t room = 245 - name.size();
	bool fits = text_.size() + (is_ascii(text_) ? 0 : 1) <= room;
	// short event: the title, and the text when it fits
	std::vector<uint8_t> se = {'e', 'n', 'g', (uint8_t)name.size()};
	se.insert(se.end(), name.begin(), name.end());
	if (fits) {
		auto t = dvb_text(text_, room);
		se.push_back((uint8_t)t.size());
		se.insert(se.end(), t.begin(), t.end());
	} else {
		se.push_back(0);
	}
	d.push_back(0x4D);
	d.push_back((uint8_t)se.size());
	d.insert(d.end(), se.begin(), se.end());
	if (!fits) {
		// extended event descriptors, up to 16 of about 240 bytes
		std::vector<std::vector<uint8_t>> parts;
		std::string rest = text_;
		while (!rest.empty() && parts.size() < 16) {
			size_t used = fit(rest, 240);
			if (used == 0)
				break;
			parts.push_back(dvb_text(rest.substr(0, used), 240));
			rest = rest.substr(used);
		}
		for (size_t n = 0; n < parts.size(); n++) {
			std::vector<uint8_t> x = {(uint8_t)((n << 4) | (parts.size() - 1)), 'e', 'n', 'g', 0, (uint8_t)parts[n].size()};
			x.insert(x.end(), parts[n].begin(), parts[n].end());
			d.push_back(0x4E);
			d.push_back((uint8_t)x.size());
			d.insert(d.end(), x.begin(), x.end());
		}
	}
	std::vector<uint8_t> e = {0x00, 0x01};   // event id
	auto st = dvb_time(block_start_);
	e.insert(e.end(), st.begin(), st.end());
	e.insert(e.end(), {0x00, bcd(kBlockMinutes), 0x00});   // duration
	int rs = (4 << 13) | (int)d.size();                    // running
	e.push_back((uint8_t)(rs >> 8));
	e.push_back((uint8_t)rs);
	e.insert(e.end(), d.begin(), d.end());
	return e;
}

void Guide::packetize(int pid, const std::vector<uint8_t> &sec, uint8_t &cc, std::vector<TsPacket> &out)
{
	std::vector<uint8_t> payload(1, 0);   // pointer field
	payload.insert(payload.end(), sec.begin(), sec.end());
	for (size_t o = 0; o < payload.size(); o += 184) {
		TsPacket p;
		p.fill(0xFF);
		p[0] = 0x47;
		p[1] = (uint8_t)((o == 0 ? 0x40 : 0) | (pid >> 8));
		p[2] = (uint8_t)pid;
		p[3] = (uint8_t)(0x10 | cc);
		cc = (uint8_t)((cc + 1) & 0x0F);
		memcpy(p.data() + 4, payload.data() + o, std::min((size_t)184, payload.size() - o));
		out.push_back(p);
	}
}

std::vector<TsPacket> Guide::packets(time_t now)
{
	std::vector<TsPacket> out;
	if (!active())
		return out;
	time_t block = now - now % (kBlockMinutes * 60);
	if (block != block_start_) {
		if (block_start_)
			version_ = (version_ + 1) & 0x1F;
		block_start_ = block;
	}
	auto ev = present_event();
	packetize(0x12, section(0, &ev), cc_eit_, out);
	packetize(0x12, section(1, nullptr), cc_eit_, out);
	std::vector<uint8_t> tdt = {0x70, 0x70, 0x05};
	auto t = dvb_time(now);
	tdt.insert(tdt.end(), t.begin(), t.end());
	packetize(0x14, tdt, cc_tdt_, out);
	return out;
}

} // namespace datvtx

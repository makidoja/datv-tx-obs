// DATV-TX for OBS - %NAME% variables in the guide text
// SPDX-License-Identifier: GPL-3.0-or-later
#include "guidevars.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>

namespace datvtx {

static std::string f(const char *format, double v)
{
	char b[64];
	snprintf(b, sizeof(b), format, v);
	std::string s = b;
	std::replace(s.begin(), s.end(), ',', '.');
	return s;
}

static std::string clock_text(time_t t, bool utc, const char *format)
{
	struct tm tm;
#ifdef _WIN32
	if (utc)
		gmtime_s(&tm, &t);
	else
		localtime_s(&tm, &t);
#else
	if (utc)
		gmtime_r(&t, &tm);
	else
		localtime_r(&t, &tm);
#endif
	char b[64];
	strftime(b, sizeof(b), format, &tm);
	return b;
}

static std::string hm(time_t since, time_t now)
{
	if (!since)
		return "-";
	long s = (long)std::max<time_t>(0, now - since);
	char b[32];
	snprintf(b, sizeof(b), "%02ld:%02ld", s / 3600, s / 60 % 60);
	return b;
}

static std::string upper(std::string s)
{
	for (auto &ch : s)
		ch = (char)std::toupper((unsigned char)ch);
	return s;
}

std::vector<std::pair<std::string, std::pair<std::string, std::string>>> guide_variables(const GuideContext &c, time_t now)
{
	const Config &k = c.cfg;
	std::string mod = upper(k.dvbs2 ? k.constel : "qpsk");
	std::string std_ = k.dvbs2 ? "DVB-S2" : "DVB-S";
	auto sr = std::to_string(k.sr_ks);
	std::vector<std::pair<std::string, std::pair<std::string, std::string>>> v = {
		{"TIME", {"local time hh:mm", clock_text(now, false, "%H:%M")}},
		{"TIMES", {"local time hh:mm:ss", clock_text(now, false, "%H:%M:%S")}},
		{"UTC", {"UTC hh:mm", clock_text(now, true, "%H:%M") + " UTC"}},
		{"DATE", {"date", clock_text(now, false, "%Y-%m-%d")}},
		{"CALL", {"callsign", upper(k.callsign)}},
		{"FREQ", {"TX frequency, MHz", f("%.3f", k.freq_mhz)}},
		{"DOWN", {"QO-100 downlink, MHz", f("%.3f", k.freq_mhz + 8089.5)}},
		{"STD", {"DVB-S / DVB-S2", std_}},
		{"MOD", {"modulation", mod}},
		{"SR", {"symbol rate, kS", sr}},
		{"FEC", {"FEC", k.fec}},
		{"PROFILE", {"symbol rate, modulation and FEC", sr + "KS " + mod + " " + k.fec}},
		{"CODEC", {"video codec", c.codec}},
		{"SIZE", {"picture size", std::to_string(k.width) + "x" + std::to_string(k.height)}},
		{"FPS", {"frame rate", c.fps > 0 ? f("%.4g", c.fps) : "-"}},
		{"GAIN", {"power, dB", std::isnan(c.gain_db) ? "-" : f("%.2f", c.gain_db) + " dB"}},
		{"DBB", {"signal against the beacon", std::isnan(c.dbb) ? "-" : (c.dbb >= 0 ? "+" : "") + f("%.1f", c.dbb) + " dBb"}},
		{"ONAIR", {"time on air (since PTT), hh:mm", hm(c.ptt_on, now)}},
		{"UPTIME", {"time since START, hh:mm", hm(c.started, now)}},
	};
	return v;
}

std::string expand_guide(const std::string &text, const GuideContext &c, time_t now)
{
	if (text.find('%') == std::string::npos)
		return text;
	auto vars = guide_variables(c, now);
	std::string out;
	size_t i = 0;
	while (i < text.size()) {
		if (text[i] == '%') {
			size_t j = i + 1;
			while (j < text.size() && std::isalpha((unsigned char)text[j]))
				j++;
			if (j < text.size() && text[j] == '%' && j > i + 1) {
				std::string name = upper(text.substr(i + 1, j - i - 1));
				auto it = std::find_if(vars.begin(), vars.end(), [&](const auto &p) { return p.first == name; });
				if (it != vars.end()) {
					out += it->second.second;
					i = j + 1;
					continue;
				}
			}
		}
		out.push_back(text[i++]);
	}
	return out;
}

} // namespace datvtx

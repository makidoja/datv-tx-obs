// DATV-TX for OBS - QO-100 spectrum channels, level against the beacon, LEVEL (as DATV-TX)
// SPDX-License-Identifier: GPL-3.0-or-later
#include "qo100.hpp"

#include <algorithm>
#include <cstdlib>
#include <locale>
#include <sstream>

namespace datvtx {
namespace qo100 {

std::vector<Slot> channel_slots()
{
	// BATC QO-100 WB band plan: row 3 wide 1 MS + beacon, row 2 500 KS (ch 1-9), row 1 333/250 KS, row 0 125 KS
	// and below (250 kHz spacing); DG7NDV: in-between narrow channels for 66 KS and below.
	std::vector<Slot> s;
	s.push_back({10491.50, 1500, 3});
	for (double f : {10493.25, 10494.75, 10496.25})
		s.push_back({f, 1000, 3});
	for (double f = 10492.75; f <= 10496.75 + 1e-6; f += 0.5)
		s.push_back({f, 500, 2});
	for (double f = 10492.75; f <= 10499.25 + 1e-6; f += 0.5)
		s.push_back({f, 333, 1});
	for (double f = 10492.75; f <= 10499.25 + 1e-6; f += 0.25)
		s.push_back({f, 125, 0});
	for (int ch : {6, 12, 18, 20, 22, 24, 26})
		s.push_back({10492.50 + ch * 0.25, 66, -1});
	return s;
}

const std::vector<Segment> &band_plan()
{
	static const std::vector<Segment> seg = {
		{10490.5, 10492.5, "BEACON", "BCN", 150, 150, 160},
		{10492.5, 10497.0, "WIDE & NARROW DATV  (1 MS - 500 kS, or 333 kS and below when Narrow is full)", "WIDE & NARROW", 28, 139, 253},
		{10497.0, 10499.5, "NARROW DATV  (333 kS and below)", "NARROW", 40, 222, 126},
	};
	return seg;
}

static int bin(const std::vector<uint16_t> &d, double mhz)
{
	int i = (int)std::lround((mhz - kStartMHz) / kSpanMHz * (double)(d.size() - 1));
	return std::max(0, std::min((int)d.size() - 1, i));
}

static double top_level(const std::vector<uint16_t> &d, double centre, double width)
{
	int a = bin(d, centre - width / 2), b = bin(d, centre + width / 2);
	if (b < a)
		std::swap(a, b);
	double sum = 0;
	int n = 0;
	for (int i = a; i <= b; i++, n++)
		sum += d[i];
	return n ? sum / n : NAN;
}

static double peak_level(const std::vector<uint16_t> &d, double centre, double half)
{
	int a = bin(d, centre - half), b = bin(d, centre + half);
	if (b < a)
		std::swap(a, b);
	double first = 0, second = 0;
	for (int i = a; i <= b; i++) {
		if (d[i] > first) {
			second = first;
			first = d[i];
		} else if (d[i] > second) {
			second = d[i];
		}
	}
	return b > a ? (first + second) / 2 : first;
}

Level measure(const std::vector<uint16_t> &d, double tx_down, int sr)
{
	Level l;
	if (d.size() < 16)
		return l;
	l.beacon = top_level(d, 10491.5, 0.6);   // the middle of the beacon's flat top
	std::vector<uint16_t> sorted(d);
	std::nth_element(sorted.begin(), sorted.begin() + sorted.size() / 5, sorted.end());
	double noise = sorted[sorted.size() / 5];   // 20th percentile
	if (!std::isnan(tx_down) && sr > 0) {
		double width = std::max(sr / 1000.0 * 0.5, 3 * kSpanMHz / d.size());   // middle half of the signal
		l.tx = top_level(d, tx_down, width);
		// DG7NDV: a narrow signal is only a few bins wide: the two highest bins near the channel
		if (sr <= 125)
			l.tx = peak_level(d, tx_down, std::max(sr / 1000.0, 0.05));
		bool beacon_ok = l.beacon > noise + 3 * kUnitsPerDb;
		bool visible = l.tx > noise + 1.0 * kUnitsPerDb;
		if (beacon_ok && visible)
			l.dbb = (l.tx - l.beacon) / kUnitsPerDb;
	}
	return l;
}

LevelState level_state(double dbb)
{
	if (std::isnan(dbb))
		return LevelState::Ok;
	double r = std::round(dbb * 10) / 10;
	if (r >= -0.5)
		return LevelState::Over;
	if (r >= -0.9)
		return LevelState::Warn;
	return LevelState::Ok;
}

double level_step_db(double dbb, double target)
{
	if (std::isnan(dbb))
		return 0;
	double diff = target - dbb;
	if (std::fabs(diff) <= 0.2)
		return 0;
	double step = std::round(std::max(-1.0, std::min(1.0, diff)) * 4) / 4;
	if (step == 0)
		step = diff > 0 ? 0.25 : -0.25;
	return step;
}

double level_target_for(const std::string &targets, int sr, double fallback)
{
	std::vector<std::pair<int, double>> pairs;
	std::string part;
	std::string t = targets;
	std::replace(t.begin(), t.end(), ',', ';');
	std::stringstream ss(t);
	while (std::getline(ss, part, ';')) {
		auto eq = part.find('=');
		if (eq == std::string::npos)
			continue;
		std::istringstream ks(part.substr(0, eq)), vs(part.substr(eq + 1));
		ks.imbue(std::locale::classic());
		vs.imbue(std::locale::classic());   // a point, whatever the PC's language
		long k = 0;
		double v = 0;
		if (!(ks >> k) || !(vs >> v) || k <= 0 || v <= -30 || v >= 10)
			continue;
		pairs.push_back({(int)k, v});
	}
	std::sort(pairs.begin(), pairs.end());
	for (auto &p : pairs)
		if (sr > 0 && sr <= p.first)
			return p.second;
	return fallback;
}

} // namespace qo100
} // namespace datvtx

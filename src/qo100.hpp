// DATV-TX for OBS - QO-100: the BATC wideband spectrum's channels, the signal level against the beacon, LEVEL
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace datvtx {
namespace qo100 {

constexpr double kStartMHz = 10490.5, kSpanMHz = 9.0, kUplinkOffsetMHz = 8089.5;
constexpr double kUnitsPerDb = 3276.8;   // BATC feed scaling (as BATC/OpenTuner)

struct Slot {
	double centre;   // downlink MHz
	int sr;          // KS
	int row;         // 3 wide/beacon, 2 500 KS, 1 333/250 KS, 0 125/66/33 KS, -1 narrow in-between (DG7NDV)
};
std::vector<Slot> channel_slots();

struct Segment {
	double start, end;
	const char *name, *short_name;
	uint8_t r, g, b;
};
const std::vector<Segment> &band_plan();

struct Level {
	double beacon = NAN, tx = NAN, dbb = NAN;   // feed units, feed units, dB against the beacon
};
/// The beacon and the transmit channel in one FFT frame. tx_down = downlink MHz (NaN: none).
Level measure(const std::vector<uint16_t> &d, double tx_down, int sr);

enum class LevelState { Ok, Warn, Over };
/// -0.5 dBb or more over power, -0.9 to -0.6 a warning, -1.0 or less fine (on the value as shown).
LevelState level_state(double dbb);

/// LEVEL: the next power step towards the target (0 = hold), 0.25 dB steps, at most 1 dB.
double level_step_db(double dbb, double target);
/// "66=+1.0; 125=+0.5; ..." -> target for a symbol rate (the first entry at or above it), else fallback.
double level_target_for(const std::string &targets, int sr, double fallback);

} // namespace qo100
} // namespace datvtx

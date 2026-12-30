// DATV-TX for OBS - %NAME% variables in the guide text (as DATV-TX; idea from DG7NDV)
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "config.hpp"

#include <cmath>
#include <ctime>
#include <string>
#include <utility>
#include <vector>

namespace datvtx {

struct GuideContext {
	Config cfg;
	std::string codec;       // H.264 / H.265 / AV1
	double fps = 0;
	double gain_db = NAN, dbb = NAN;
	time_t started = 0, ptt_on = 0;   // 0 = not
};

/// (name, what it is, value now)
std::vector<std::pair<std::string, std::pair<std::string, std::string>>> guide_variables(const GuideContext &c, time_t now);
/// The text with %NAME% replaced (any case); unknown names stay as they are.
std::string expand_guide(const std::string &text, const GuideContext &c, time_t now);

} // namespace datvtx

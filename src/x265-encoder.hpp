// DATV-TX for OBS - a software H.265 encoder (x265)
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace datvtx {

constexpr const char *kX265EncoderId = "datvtx_x265";
void register_x265_encoder();

} // namespace datvtx

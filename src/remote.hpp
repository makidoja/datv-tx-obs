// DATV-TX for OBS - remote control through obs-websocket (CallVendorRequest, vendor "datv-tx")
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <string>

namespace datvtx {

/// Registers the vendor and its requests (call from obs_module_post_load, after the dock exists).
void remote_register();
/// Events to websocket clients: TxStateChanged (when the state or PTT changes) and Log.
void remote_state_changed();
void remote_log(const std::string &line);

} // namespace datvtx

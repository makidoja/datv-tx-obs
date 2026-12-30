// DATV-TX for OBS - module entry
// SPDX-License-Identifier: GPL-3.0-or-later
#include "dock.hpp"
#include "engine.hpp"
#include "net.hpp"
#include "radio.hpp"
#include "remote.hpp"
#ifdef HAVE_X265
#include "x265-encoder.hpp"
#endif

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <plugin-support.h>

#include <QMainWindow>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE(PLUGIN_NAME, "en-US")

MODULE_EXPORT const char *obs_module_description(void)
{
	return "DATV-TX: transmit DATV (DVB-S / DVB-S2) straight from OBS to a Pluto or a UDP receiver.";
}

static void on_frontend_event(enum obs_frontend_event event, void *)
{
	if (event == OBS_FRONTEND_EVENT_EXIT || event == OBS_FRONTEND_EVENT_SCRIPTING_SHUTDOWN)
		datvtx::Engine::get().stop();
}

bool obs_module_load(void)
{
	datvtx::net_init();
	datvtx::Engine::register_output();
	// the modulator helper and SDR libraries (data/modulator), and the Muntjac calibration folder (the config folder)
	if (char *dir = obs_module_file("modulator")) {
		datvtx::HelperRadio::helper_dir = dir;
		bfree(dir);
	}
	if (char *cfg = obs_module_config_path("")) {
		std::string c = cfg;
		while (!c.empty() && (c.back() == '/' || c.back() == '\\'))
			c.pop_back();
		datvtx::HelperRadio::calibration_dir = c;
		bfree(cfg);
	}
#ifdef HAVE_X265
	datvtx::register_x265_encoder();
#endif
	obs_frontend_add_event_callback(on_frontend_event, nullptr);
	obs_log(LOG_INFO, "plugin loaded (version %s)", PLUGIN_VERSION);
	return true;
}

void obs_module_post_load(void)
{
	// encoders from other plugins are registered by now
	auto main = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	auto dock = new datvtx::Dock(main);
	if (!obs_frontend_add_dock_by_id("datvtx_dock", "DATV-TX", dock))
		delete dock;
	datvtx::remote_register();   // obs-websocket vendor requests (only from post_load)
}

void obs_module_unload(void)
{
	datvtx::Engine::get().stop();
	obs_frontend_remove_event_callback(on_frontend_event, nullptr);
	obs_log(LOG_INFO, "plugin unloaded");
}

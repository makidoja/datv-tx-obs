// DATV-TX for OBS - remote control through obs-websocket
//
//   CallVendorRequest  vendorName "datv-tx", requestType one of:
//     GetStatus                        state, PTT, levels and stream figures
//     Start      {settings?: {...}}    START (optionally after changing settings); answers "starting",
//                                      the TxStateChanged event says when it's running (or stopped again)
//     Stop                             STOP (mutes the radio first)
//     SetPtt     {on: bool}            on air / off
//     SetLevel   {on: bool}            LEVEL against the QO-100 beacon
//     GetSettings                      every setting, by the names SetSettings takes
//     SetSettings {settings: {...}}    change settings; live ones apply at once, the rest at the next START
//     GetEncoders                      the video encoder ids for "video_encoder"
//     Optimise                         the best picture/sound settings for the symbol rate (stopped only)
//   Vendor events: TxStateChanged {state, ptt}, Log {text}
//
// SPDX-License-Identifier: GPL-3.0-or-later
#include "remote.hpp"
#include "dock.hpp"
#include "engine.hpp"
#include "obs-websocket-api.h"

#include <obs-module.h>
#include <plugin-support.h>

#include <QMetaObject>
#include <QThread>

#include <functional>
#include <mutex>

namespace datvtx {

static obs_websocket_vendor g_vendor = nullptr;

static void on_ui(obs_data_t *out, const std::function<void(Dock *)> &f)
{
	Dock *d = Dock::instance();
	if (!d) {
		obs_data_set_bool(out, "ok", false);
		obs_data_set_string(out, "error", "the DATV-TX dock isn't ready");
		return;
	}
	if (QThread::currentThread() == d->thread())
		f(d);
	else
		QMetaObject::invokeMethod(d, [d, &f] { f(d); }, Qt::BlockingQueuedConnection);
}

#define REQUEST(name, body)                                                                     \
	static void name(obs_data_t *in, obs_data_t *out, void *)                               \
	{                                                                                       \
		(void)in;                                                                       \
		on_ui(out, [in, out](Dock *d) { body; });                                       \
	}

REQUEST(req_status, d->remote_status(out); obs_data_set_bool(out, "ok", true))
REQUEST(req_get_settings, d->remote_get_settings(out); obs_data_set_bool(out, "ok", true))
REQUEST(req_set_settings, d->remote_set_settings(in, out))
REQUEST(req_start, d->remote_start(in, out))
REQUEST(req_stop, (void)in; d->remote_stop(out))
REQUEST(req_ptt, d->remote_ptt(in, out))
REQUEST(req_level, d->remote_level(in, out))
REQUEST(req_optimise, (void)in; d->remote_optimise(out))
REQUEST(req_encoders, (void)in; d->remote_encoders(out); obs_data_set_bool(out, "ok", true))

void remote_register()
{
	g_vendor = obs_websocket_register_vendor("datv-tx");
	if (!g_vendor) {
		obs_log(LOG_INFO, "obs-websocket not found: no remote control");
		return;
	}
	struct {
		const char *name;
		obs_websocket_request_callback_function fn;
	} reqs[] = {{"GetStatus", req_status},     {"Start", req_start},
		    {"Stop", req_stop},            {"SetPtt", req_ptt},
		    {"SetLevel", req_level},       {"GetSettings", req_get_settings},
		    {"SetSettings", req_set_settings}, {"GetEncoders", req_encoders}, {"Optimise", req_optimise}};
	for (auto &r : reqs)
		if (!obs_websocket_vendor_register_request(g_vendor, r.name, r.fn, nullptr))
			obs_log(LOG_WARNING, "obs-websocket: could not register %s", r.name);
	obs_log(LOG_INFO, "remote control: obs-websocket vendor \"datv-tx\"");
}

void remote_state_changed()
{
	if (!g_vendor)
		return;
	static std::string last;
	auto &e = Engine::get();
	const char *st = e.state() == Engine::State::Running    ? "running"
			 : e.state() == Engine::State::Starting ? "starting"
			 : e.state() == Engine::State::Stopping ? "stopping"
								: "stopped";
	std::string now = std::string(st) + (e.ptt() ? "+ptt" : "");
	if (now == last)
		return;
	last = now;
	obs_data_t *d = obs_data_create();
	obs_data_set_string(d, "state", st);
	obs_data_set_bool(d, "ptt", e.ptt());
	obs_websocket_vendor_emit_event(g_vendor, "TxStateChanged", d);
	obs_data_release(d);
}

void remote_log(const std::string &line)
{
	if (!g_vendor)
		return;
	obs_data_t *d = obs_data_create();
	obs_data_set_string(d, "text", line.c_str());
	obs_websocket_vendor_emit_event(g_vendor, "Log", d);
	obs_data_release(d);
}

} // namespace datvtx

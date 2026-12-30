#!/usr/bin/env python3
"""
DATV-TX for OBS - remote control example (obs-websocket 5, vendor "datv-tx").

    pip install obsws-python

In OBS: Tools -> WebSocket Server Settings -> Enable WebSocket server (note the port and password).

    python datvtx_remote.py status
    python datvtx_remote.py start
    python datvtx_remote.py ptt on
    python datvtx_remote.py set freq_mhz=2408.75 sr_ks=333 fec=2/3
    python datvtx_remote.py ptt off
    python datvtx_remote.py stop
    python datvtx_remote.py watch          # print TxStateChanged / Log events
"""
import json
import sys
import time

import obsws_python as obs

HOST, PORT, PASSWORD = "localhost", 4455, ""   # your OBS WebSocket server
VENDOR = "datv-tx"


def call(client, request, data=None):
    """One vendor request; returns the plugin's answer as a dict."""
    resp = client.call_vendor_request(VENDOR, request, data or {})
    answer = getattr(resp, "response_data", None)
    if answer is None:            # some obsws-python versions keep the whole reply
        answer = getattr(resp, "responseData", resp)
    return answer


def value(text):
    """Command-line value -> JSON type (number, true/false, or text)."""
    if text.lower() in ("true", "false"):
        return text.lower() == "true"
    try:
        return int(text)
    except ValueError:
        pass
    try:
        return float(text)
    except ValueError:
        return text


def main():
    args = sys.argv[1:] or ["status"]
    cmd = args[0]

    if cmd == "watch":
        ev = obs.EventClient(host=HOST, port=PORT, password=PASSWORD)

        def on_vendor_event(data):
            if data.vendor_name == VENDOR:
                print(data.event_type, json.dumps(data.event_data))

        ev.callback.register(on_vendor_event)
        print("watching DATV-TX events, Ctrl+C to stop")
        while True:
            time.sleep(1)

    cl = obs.ReqClient(host=HOST, port=PORT, password=PASSWORD, timeout=10)
    if cmd == "status":
        r = call(cl, "GetStatus")
    elif cmd == "start":
        r = call(cl, "Start")
        # START answers at once ("starting"); wait until the radio is set up
        for _ in range(60):
            s = call(cl, "GetStatus")
            if s.get("state") != "starting":
                break
            time.sleep(0.5)
        r = {"start": r, "status": s}
    elif cmd == "stop":
        r = call(cl, "Stop")
    elif cmd == "ptt":
        r = call(cl, "SetPtt", {"on": len(args) > 1 and args[1].lower() in ("on", "1", "true")})
    elif cmd == "level":
        r = call(cl, "SetLevel", {"on": len(args) > 1 and args[1].lower() in ("on", "1", "true")})
    elif cmd == "settings":
        r = call(cl, "GetSettings")
    elif cmd == "encoders":
        r = call(cl, "GetEncoders")
    elif cmd == "set":
        changes = dict((k, value(v)) for k, v in (a.split("=", 1) for a in args[1:]))
        r = call(cl, "SetSettings", {"settings": changes})
    else:
        sys.exit(__doc__)
    print(json.dumps(r, indent=2))


if __name__ == "__main__":
    main()

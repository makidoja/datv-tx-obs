# DATV-TX for OBS - release notes

## DATV-TX for OBS 0.3.0

**Remote control for repeaters and scripts, through OBS's own WebSocket server** (idea from DL5BCA for the DB0OV repeater).

- **Vendor requests:** under the vendor name `datv-tx`, for `CallVendorRequest`:
  - `Start` (optionally with settings) and `Stop`;
  - `GetStatus`: the state, PTT, frequency, symbol rate, power, dBb, and while running the bitrates, buffer, late/dropped pictures and time on air;
  - `GetSettings` / `SetSettings`: every setting by name. The live ones apply at once; the rest come back in `restart_needed` for the next START;
  - `SetPtt`, `SetLevel` and `GetEncoders`.
- **Events:** `TxStateChanged {state, ptt}`, and `Log {text}` for each line of the dock's log.
- **Python example:** `examples/datvtx_remote.py`, using `obsws-python`.
- **UDP port:** now set in the dock (default 8282), for the Pluto F5OEO and UDP-only.
- **Lip sync:** saved with the other settings.
- **Help:** a new Remote control section.

## DATV-TX for OBS 0.2.0

The first release. Transmit DATV (DVB-S and DVB-S2) straight from OBS Studio, with no DATV-TX, FFmpeg or any other program running.

**Install (Windows):** close OBS, run `datv-tx-obs-0.2.0-windows-x64-Installer.exe`, start OBS, then open **Docks → DATV-TX**. The **HELP** button in the dock opens the full help.
**Linux (Ubuntu 24.04):** install the `.deb`, then for the SDR radios run `sudo apt install limesuite hackrf libiio0`.

- **Radios:**
  - Pluto with the F5OEO firmware, set up over MQTT.
  - LimeSDR Mini, HackRF One, BATC Muntjac, and the Pluto with the standard firmware. These go through DATV-TX's modulator (F5OEO libdvbmod), which comes with the plugin, at the modulator's exact stream rate.
  - Any UDP receiver.
- **Codecs:** H.264 (x264, NVENC, AMF, QuickSync), H.265 (a built-in x265 encoder, or hardware), and AV1 (SVT-AV1 capped, AOM, or hardware).
- **Transport stream:**
  - built in the plugin and sent at exactly the channel rate, with an exact PCR;
  - the video bitrate is worked out from everything else in the channel;
  - if the channel overfills, pictures are dropped until the next keyframe, rather than everything running late.
- **QO-100:**
  - the BATC wideband spectrum in the dock, with the channel plan: click a channel to choose it;
  - the level against the beacon in dBb;
  - LEVEL brings the signal to a target by symbol rate (default `66=+1.0; 125=+0.5; 250=0; 333=0; 500=-0.8`);
  - optional automatic power back-off while over the beacon.
- **Guide (EIT)** now/next and the time, with variables such as `%CALL%`, `%TIME%`, `%DOWN%`, `%PROFILE%`, `%CODEC%` and `%DBB%`.
- **Also:** lip sync that can be changed while on air, a power limit, and DG7NDV's narrow-band settings for 35 KS and below.

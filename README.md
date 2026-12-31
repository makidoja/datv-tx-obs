# DATV-TX for OBS

Transmit DATV (DVB-S and DVB-S2) straight from OBS Studio. You don't need DATV-TX, FFmpeg or any other program: OBS encodes the picture and sound, the plugin builds the transport stream at the exact channel rate, and sends it to the radio.

**0.4.0** for Windows (x64) and Linux (Ubuntu 24.04). The full help is in the dock (**HELP**) and in [data/HELP.html](data/HELP.html).

By Jim M0CKE. Written from scratch, with G4EML's OBS-DATV-TX as a guide to what a DATV plugin for OBS needs.

## What it does

- A **DATV-TX dock** in OBS with START/STOP, PTT and a power control.
- **Radios:**
  - **Pluto with the F5OEO firmware.** The plugin sets the Pluto up over MQTT (frequency, symbol rate, FEC, modulation, pilots, frames, roll-off, power) and sends the stream to it on UDP port 8282. START leaves the Pluto muted; PTT puts it on air.
  - **LimeSDR Mini, HackRF One, BATC Muntjac, and the Pluto with the standard ADI firmware.** These go through DATV-TX's modulator helper (F5OEO's libdvbmod), which comes with the plugin together with the LimeSuite, HackRF and libiio libraries for Windows. START leaves the carrier muted, and the stream rate comes from the modulator itself.
    - On Linux, install the driver libraries: `sudo apt install limesuite hackrf libiio0`.
    - The HackRF needs the WinUSB driver on Windows (via Zadig).
    - The Muntjac is found by USB (2E8A:000A), or you can enter its port. Put its LO calibration file (`<serial>.mjo`, from the Portsdown) in the plugin's settings folder.
  - **UDP stream only.** The stream goes to any address and port (Portsdown, a LibreSDR running Tezuka in stream mode, another PC). This mode has no radio control and no PTT.
- **Signal:** DVB-S2 (QPSK, 8PSK, 16APSK, 32APSK) or DVB-S (QPSK), any symbol rate, every FEC, pilots, short frames, roll-off 0.20 or 0.15.
- **Picture:**
  - **H.264:** any H.264 encoder in your OBS (x264, NVENC, AMF, QuickSync).
  - **H.265:** the plugin's own x265 encoder, or any hardware H.265 encoder your OBS has.
  - **AV1:** OBS's SVT-AV1 (run capped, as in DATV-TX) and AOM AV1, or any hardware AV1 encoder your OBS has. AV1 is carried in the stream the way FFmpeg does it, which is what DATV-OT and OpenTuner decode.
  - The picture is scaled to the size you choose, at the OBS frame rate or a fraction of it.
  - The video bitrate is worked out from the channel, the same way DATV-TX does it.
- **Sound:** AAC from OBS's first audio track, or off, which gives its bits to the picture.
- **OPTIMISE:** the best picture size, frame rate, sound and keyframe interval for the symbol rate and encoder, from 35 KS to 4000 KS. It can happen on its own whenever the symbol rate or encoder changes.
- **Lip sync** in ms. It also works while on air.
- **Power limit,** so the power control can't go above what your PA can take.
- **Transport stream:**
  - sent at exactly the channel rate, with null-packet padding;
  - PCR every 20 ms, timed to the packet's place in the stream;
  - PAT, PMT and SDT, with your callsign as the service name;
  - for signals of 35 KS and narrower: PCR every 100 ms, and the tables less often.

- **QO-100 spectrum:** the BATC wideband spectrum in the dock, with the channel plan under it.
  - Click a channel to choose it. While on air, only the frequency changes.
  - The signal level against the beacon (dBb) is shown in green, amber or red.
- **LEVEL:** while on air, the power moves towards a target against the beacon, a step every 4 s, never above the power limit.
  - Targets are set by symbol rate. The default is `66=+1.0; 125=+0.5; 250=0; 333=0; 500=-0.8`.
  - Optional: the power is turned down automatically while the signal is over the beacon.
- **Guide:** an EIT now/next entry, plus the time (TDT).
  - The title and text can use variables such as `%CALL%`, `%TIME%`, `%DOWN%`, `%PROFILE%`, `%CODEC%`, `%DBB%`, `%ONAIR%` and `%UPTIME%`.
  - The guide packets take the place of null packets, so the channel rate doesn't change.
- **PCR readout:** how often the PCR is actually sent. The PCR is exact, because it comes from the channel clock.

## Remote control

For repeaters and scripts, the plugin adds obs-websocket vendor requests, vendor name `datv-tx`, for `CallVendorRequest`:

- `GetStatus`, `Start`, `Stop`, `SetPtt`, `SetLevel`
- `GetSettings`, `SetSettings`, `GetEncoders`, `Optimise`

It also sends the `TxStateChanged` and `Log` events. The help has the details, and [examples/datvtx_remote.py](examples/datvtx_remote.py) is a Python example using `obsws-python`.

## Coming next

- ESP32-C3 and Tezuka direct, Tasmota PA switching, web control, and memories.

## Install

Download from the [Releases](https://github.com/makidoja/datv-tx-obs/releases) page.

- **Windows:** close OBS and run `datv-tx-obs-<version>-windows-x64-Installer.exe`. It installs to `C:\ProgramData\obs-studio\plugins\datv-tx-obs`, where OBS updates leave it alone. To remove it, use Settings → Apps. The zip has the same files, for a manual install.
- **Linux (Ubuntu 24.04):** install the `.deb`. For the LimeSDR, HackRF and standard Pluto, also run `sudo apt install limesuite hackrf libiio0`.

Then start OBS and open the dock from **Docks → DATV-TX**. OBS 31 or later is needed.

## Use

1. In the dock, set the radio and its address. For a Pluto the address is usually `192.168.2.1`.
2. Enter your callsign.
3. Set the frequency, the signal settings, and the picture and sound settings. The line under the settings shows the channel rate and the video bitrate you'll get.
4. Press **START**. A Pluto connects and stays muted; the stream starts.
5. Press **PTT** to go on air, and press it again to come off.
6. **STOP** mutes the Pluto first, then stops the stream.

Your settings are kept in OBS's plugin settings folder.

## Reporting problems

Please send the dock's log, and the OBS log (**Help → Log Files → Upload Current Log File**), to jim@m0cke.co.uk.

## Building

This project uses the [OBS plugin template](https://github.com/obsproject/obs-plugintemplate). GitHub Actions builds it for Windows and Ubuntu on every push. The self-test (`tests/selftest.cpp`) checks the muxer, the MQTT packets, the Pluto commands and the rate sums, and needs only g++ and the OBS headers.

## Licence

GPL-3.0-or-later.

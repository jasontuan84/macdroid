# scrcpy-server

`scrcpy-server` is the device-side server of [scrcpy](https://github.com/Genymobile/scrcpy)
**v5.0.1**, unmodified, licensed under the Apache License 2.0 (see `LICENSE`).
Copyright (C) 2018 Genymobile, Copyright (C) 2018-2026 Romain Vimont.

MacDroid pushes it to `/data/local/tmp` over ADB to stream the phone screen and
inject input (Screen Mirror). It runs as the ADB shell user and is removed by
the phone on the next reboot; nothing is installed on the phone.

Source: https://github.com/Genymobile/scrcpy/releases/download/v5.0.1/scrcpy-server-v5.0.1
SHA-256: 764eb6f79811d5211fe9df341120882ba9994c7a61b897d7bf3fb662e53bc536

The client protocol in `src/core/MirrorSession.cpp` must match this exact
version (`kServerVersion`). To update: replace the file, update the version and
checksum here and in the code, then re-check the protocol in scrcpy's
`app/src/demuxer.c`, `control_msg.c` and `device_msg.c`.

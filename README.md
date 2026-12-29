# pico2w_miband11

Send a notification directly from a **Raspberry Pi Pico 2 W** to a **Xiaomi
Smart Band 11 NFC** over Bluetooth Classic. Once configured, the Pico handles
the Bluetooth connection, Xiaomi authentication and notification itself.
USB serial is optional at runtime.

The demo sends **Pico 314** with the body **Hello from Pico 2W** once per
boot. This alert appeared on a Smart Band 11 NFC (`miwear.watch.q66gln`)
using Arduino-Pico 6.5.0. Other models and firmware versions may differ.

## Configure your band

You need your band’s Bluetooth Classic address and 16-byte Xiaomi app
authentication key. If you already have a configuration from
[miband-notify](https://github.com/dendoh/miband-notify), use its `mac`
and `auth_key` values for this band.

From the repository root, copy the template before editing it.

```sh
cp band11_config.example.h sketch/pico2w_miband11/band11_config.h
```

In the new file, fill in `band_addr` with the six address bytes in printed
order and `BAND11_AUTH_KEY` with the 16 key bytes. Each pair of hex digits
becomes one byte, such as `0xAB`. The sketch stops before connecting if
either array contains only zeros.

Keep the filled header and compiled firmware private. The key is embedded
in the firmware. Git ignores the local header and common build outputs.

## Build and upload

Use the **Raspberry Pi Pico 2W** target in
[Arduino-Pico](https://github.com/earlephilhower/arduino-pico) with
**IP/Bluetooth Stack → IPv4 + Bluetooth**. The core supplies BTstack and
BearSSL. To install the version used for this demo with Arduino CLI, run

```sh
index_url=https://github.com/earlephilhower/arduino-pico/releases/download/global/package_rp2040_index.json
arduino-cli core update-index --additional-urls "$index_url"
arduino-cli core install rp2040:rp2040@6.5.0 --additional-urls "$index_url"
```

Close any serial monitor before uploading. For a Pico with a USB serial
port, replace `/dev/ttyACM0` with the port shown by `arduino-cli board list`.

```sh
arduino-cli compile --fqbn rp2040:rp2040:rpipico2w:ipbtstack=ipv4btcble \
  --upload --port /dev/ttyACM0 sketch/pico2w_miband11
arduino-cli monitor --raw --port /dev/ttyACM0 --config baudrate=115200
```

For a first upload without a serial port, hold **BOOTSEL** while connecting
USB, release it, then build and copy the generated UF2 to the mounted
`RP2350` drive.

```sh
arduino-cli compile --fqbn rp2040:rp2040:rpipico2w:ipbtstack=ipv4btcble \
  --output-dir build sketch/pico2w_miband11
```

## Pair and see the alert

1. Temporarily turn off Bluetooth on the paired phone so Mi Fitness releases the band.
2. For first pairing, open **Settings → System → Connect new phone** on the band. Accept a pairing prompt if shown.
3. Power the Pico. It waits up to 30 seconds for a serial monitor, then queries the band for its Serial Port service and opens RFCOMM. Channel 5 was observed on the device used here.
4. After authentication the Pico reads the screen wake preference and waits four seconds before sending. Check the screen or notification list for **Pico 314**.

An SPP frame acknowledgment confirms transport receipt. An icon request
indicates that the band read the app identifier. A cached icon may skip
this step. If the alert is in the list but the screen stayed dark, check
the screen wake and Do Not Disturb settings on the band.

The [sketch](sketch/pico2w_miband11/pico2w_miband11.ino) builds the
notification in `send_notification()`. The Xiaomi command uses type 7 and
subtype 0. Its protobuf fields nest as **9 → 3 → 1** before the app name,
title and body. An extra wrapper here can produce an acknowledged frame
with no visible alert. The demo estimates local time from compilation
time plus uptime, so the estimate restarts on each boot.

## License

Distributed under [AGPL-3.0-or-later](LICENSE). See [NOTICE.md](NOTICE.md)
for the Gadgetbridge and miband-notify attribution.

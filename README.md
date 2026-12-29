# pico2w_miband11

Forward UTF-8 text received on **UART0 RX (GP1)** directly from a
**Raspberry Pi Pico 2 W** to a **Xiaomi Smart Band 11 NFC** over Bluetooth
Classic. The Pico handles authentication and sends each message under the
title **UART**. It starts listening at boot without waiting for USB.

The Bluetooth path was used with model `miwear.watch.q66gln` and
Arduino-Pico 6.5.0. See [PROTOCOL.md](PROTOCOL.md) for the wire format,
the original on-screen example and a guide to interpreting replies.

## Connect a UART sender

Use **3.3 V logic, 9600 baud, 8 data bits, no parity, 1 stop bit**, with
no flow control. Use a level shifter for a 5 V source.

| Sending device | Pico 2 W |
| --- | --- |
| TX | GP1, physical pin 2, UART0 RX |
| GND | GND, for example physical pin 3 |

GP0 is unused. USB serial at 115200 baud carries diagnostics. Send the text
to GP1 on the header. Arduino-Pico calls hardware UART0 `Serial1`.

Send UTF-8 such as `門口有人，請查看。` followed by CR, LF or CRLF.
Without a newline, **500 ms of silence** ends the message. Empty messages
are ignored. For interactive typing, send a whole line at once to avoid
pauses generating multiple alerts.

For example, on Linux with a 3.3 V USB-to-UART adapter at `/dev/ttyUSB0`
and a UTF-8 terminal, run

```sh
stty -F /dev/ttyUSB0 9600 raw cs8 -cstopb -parenb -crtscts -echo
printf '%s\n' '門口有人，請查看。' > /dev/ttyUSB0
```

The Pico keeps the original UTF-8 bytes. It splits long input into
notifications of at most 180 bytes each, or 60 typical three-byte Chinese
characters. A split always falls between Unicode code points. The band's
font determines which glyphs appear.

The RAM queue holds 16 notifications, including any waiting for a band
acknowledgment. A single input message may contain up to 2048 bytes.
Malformed UTF-8, ASCII control bytes other than TAB and the line endings,
overlong messages, and messages that cannot fit in the remaining queue
are discarded with a USB diagnostic. A reset clears the queue.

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

## Pair and forward messages

1. Temporarily turn off Bluetooth on the paired phone so Mi Fitness releases the band.
2. For first pairing, open **Settings → System → Connect new phone** on the band. Accept a pairing prompt if shown.
3. Power the Pico. It queries the band for its Serial Port service and opens RFCOMM. Channel 5 was observed on the device used here.
4. Send text over UART0. The Pico queues it while connecting. After authentication the Pico reads the screen wake preference and waits four seconds before forwarding queued messages.
5. Check the band screen or notification list for **UART**. The Pico accepts additional messages on the same connection.

An SPP frame acknowledgment confirms transport receipt. An icon request
indicates that the band read the app identifier. A cached icon may skip
this step. If the alert is in the list but the screen stayed dark, check
the screen wake and Do Not Disturb settings on the band.

The USB status line shows connection state and the number of pending
notifications. The firmware reconnects automatically and retains unsent
messages. If a write succeeded but the link closed before the ACK, the
firmware reports uncertain delivery and skips that chunk to avoid duplicates.
Timestamps use build time plus uptime and restart on each boot.

## License

Distributed under [AGPL-3.0-or-later](LICENSE). See [NOTICE.md](NOTICE.md)
for the Gadgetbridge and miband-notify attribution.

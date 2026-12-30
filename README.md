# pico2w_miband11

Send UTF-8 text from a **Raspberry Pi Pico 2 W** to a **Xiaomi Smart Band
11 NFC** over Bluetooth Classic. Use the interactive USB console or wire a
3.3 V UART sender to GP1. Both inputs work at the same time. The board
starts without a USB host and retries the last selected band automatically.

The Bluetooth path was used with model `miwear.watch.q66gln` and
Arduino-Pico 6.5.0. See [PROTOCOL.md](PROTOCOL.md) for the wire format,
the original on-screen example and a guide to interpreting replies.

## Use the USB console

One USB cable provides two independent CDC ACM interfaces. On Linux the
numbers depend on other connected devices. Check `ls -l /dev/serial/by-id/`
for stable names. The suffixes below were observed on a Pico 2 W.

| Linux example | USB interface | Purpose |
| --- | --- | --- |
| `/dev/ttyACM0` | `-if00` | Timestamped debug logs and firmware upload |
| `/dev/ttyACM1` | `-if02` | Commands, prompts, delivery events and band replies |

Open the second port in a UTF-8 terminal with DTR enabled and local echo
off. In a separate terminal you can also open the first for diagnostics.

```sh
arduino-cli monitor --raw --port /dev/ttyACM1 --config baudrate=115200
# Optional, in a second terminal
arduino-cli monitor --raw --port /dev/ttyACM0 --config baudrate=115200
```

Type a menu number or a command and press Enter. For example, run
`status`, then `send 門口有人，請查看。`. The band shows the title **USB**.
Alternatively choose `1`, type the text at the next prompt and press Enter.
The console waits for a newline even when typing pauses. Backspace deletes
one Unicode code point. Ctrl-U clears the line. Ctrl-C cancels the prompt
if the terminal passes it through. Closing the port also resets the prompt.

| Menu | Command | Effect |
| --- | --- | --- |
| 1 | `send [text]` | Queue a UTF-8 message or prompt for it |
| 2 | `pair [MAC]` | Enter the address and key for a band |
| 3 | `status` | Show the target, link state, queue depth, counters, uptime and free heap |
| 4 | `log off`, `log error`, `log info`, `log trace` | Change ACM0 logging immediately. Trace includes SPP type, sequence and length |
| 5 | `gpio` or `gpio 1` | Read GP0–GP29 or one pin without reconfiguring it. A dash means input or drive is disabled |
| 6 | `reconnect` | Retry the current target when no connection attempt or notification is in progress |
| 7 | `wake` | Query the band’s notification screen wake setting |
| 8 | `rx summary`, `rx hex`, `rx off` | Choose the level of reply detail on ACM1 |
| 9 | `restore` | Confirm with `yes` to erase the saved profile and select the compiled default |
| | `clear` | Confirm with `yes` to discard queued messages when no frame is in flight |
| | `help` or `?` | Redisplay the menu |

The defaults are `log info` and `rx summary` on each boot. Replies arrive
asynchronously. The console reports SPP acknowledgments, command IDs,
status codes when present, and recognized events such as icon requests,
dismissals and text replies if the band sends them. An ACK alone cannot
confirm a popup. The band may never return a text reply. Use `rx hex` to
inspect decrypted non-authentication command bytes. These may contain
private data. `rx off` leaves connection events and errors visible.

Each port has a bounded output buffer. A stalled reader can lose output
without stopping UART or Bluetooth. Check `status` for USB output drops.

## Connect a UART sender

Use **3.3 V logic, 9600 baud, 8 data bits, no parity, 1 stop bit**, with
no flow control. Use a level shifter for a 5 V source.

| Sending device | Pico 2 W |
| --- | --- |
| TX | GP1, physical pin 2, UART0 RX |
| GND | GND, for example physical pin 3 |

GP0 is unused. Arduino-Pico calls hardware UART0 `Serial1`. Notifications
from GP1 use the title **UART**.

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

The two inputs share one RAM queue holding 16 notifications, including
any waiting for a band acknowledgment. A single input message may contain up to 2048 bytes.
Malformed UTF-8, ASCII control bytes other than TAB and the line endings,
overlong messages, and messages that cannot fit in the remaining queue
are discarded with a USB diagnostic. A reset clears the queue.

## Configure your band

You need your band’s Bluetooth Classic address and 16-byte Xiaomi app
authentication key. If you already have a configuration from
[miband-notify](https://github.com/dendoh/miband-notify), use its `mac`
and `auth_key` values for this band.

### Pair at the USB prompt

You can build without a private header. With no stored band the console
is available immediately. Use the Classic MAC and the Xiaomi **app
authentication key** for that same device. A Bluetooth PIN or link key
will not authenticate the Xiaomi session.

1. Disable Bluetooth on the phone and open **Settings → System → Connect new phone** on the band. Accept the pairing prompt if one appears.
2. On ACM1 type `pair` and enter the Classic address such as `AA:BB:CC:DD:EE:FF` in printed order.
3. At the hidden key prompt paste exactly **32 hexadecimal digits** (16 bytes), without `0x`, spaces or separators, then press Enter. Only press Enter to reuse a key when offered for that MAC. Keep terminal local echo and logging off. Never append a key to the `pair` command.
4. Wait for `Xiaomi authentication complete` and `Authenticated band saved to flash`. Check `status` and try `send 你好`.

A new selection remains in RAM while connecting. It replaces the one
saved profile only after successful Xiaomi authentication. If pairing
fails, retry `pair` with the correct key or restart to use the previous
saved target. Pair and restore wait for any ongoing connection attempt to
end. They refuse to switch with pending notifications or a partial UART
line. Finish sending or use `clear` first to avoid sending text to another
band. Confirm `restore` with `yes` to remove the saved profile. A build
without an original band then returns to the unconfigured state.

The selected MAC and key are stored **in plaintext** in Arduino-Pico's
emulated EEPROM. Protect physical access to USB and flash. The console
has no access control. Restore removes this app profile and leaves
Bluetooth controller bonds and the compiled-in default alone.

### Optional original band

To provide a fallback at build time, copy the template from the repository
root and edit the private copy.

```sh
cp band11_config.example.h sketch/pico2w_miband11/band11_config.h
```

Fill `band_addr` with six address bytes in printed order and
`BAND11_AUTH_KEY` with 16 key bytes. Each pair of hex digits becomes one
byte such as `0xAB`. A valid saved profile takes priority on boot.
Keep the filled header and compiled firmware private. Git ignores the
local header and common build outputs.

## Build and upload

Use the **Raspberry Pi Pico 2W** target in
[Arduino-Pico](https://github.com/earlephilhower/arduino-pico) with
**IP/Bluetooth Stack → IPv4 + Bluetooth** and **USB Stack → Adafruit TinyUSB**.
The core supplies BTstack and BearSSL. To install the version used for
this demo with Arduino CLI, run

```sh
index_url=https://github.com/earlephilhower/arduino-pico/releases/download/global/package_rp2040_index.json
arduino-cli core update-index --additional-urls "$index_url"
arduino-cli core install rp2040:rp2040@6.5.0 --additional-urls "$index_url"
```

Close any serial monitor before uploading. For a Pico with a USB serial
port, use the first CDC port (`-if00`). Arduino CLI may report the composite
device as `Unknown`, so always pass the full board identifier below.

```sh
arduino-cli compile --fqbn rp2040:rp2040:rpipico2w:ipbtstack=ipv4btcble,usbstack=tinyusb \
  --upload --port /dev/ttyACM0 sketch/pico2w_miband11
arduino-cli monitor --raw --port /dev/ttyACM0 --config baudrate=115200
```

For a first upload without a serial port, hold **BOOTSEL** while connecting
USB, release it, then build and copy the generated UF2 to the mounted
`RP2350` drive.

```sh
arduino-cli compile --fqbn rp2040:rp2040:rpipico2w:ipbtstack=ipv4btcble,usbstack=tinyusb \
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

The ACM0 heartbeat at info or trace level shows connection state and the
number of pending notifications. The firmware reconnects automatically and retains unsent
messages. If a write succeeded but the link closed before the ACK, the
firmware reports uncertain delivery and skips that chunk to avoid duplicates.
Timestamps use build time plus uptime and restart on each boot.

## Run the host tests

These C++17 tests simulate UART input and EEPROM. They use synthetic
addresses and keys, and run without a Pico, a phone or a band.

```sh
mkdir -p build
sketch=sketch/pico2w_miband11
g++ -std=c++17 -Wall -Wextra -Werror -Itests/host -I"$sketch" \
  tests/host/test.cpp "$sketch/BandProfile.cpp" -o build/test
./build/test
```

## License

Distributed under [AGPL-3.0-or-later](LICENSE). See [NOTICE.md](NOTICE.md)
for the Gadgetbridge and miband-notify attribution.

# Sending a notification to Xiaomi Smart Band 11 over Bluetooth Classic

This guide describes the exchange that displayed **Pico 314** with the body
**Hello from Pico 2W** on a Xiaomi Smart Band 11 NFC (`miwear.watch.q66gln`).
The Raspberry Pi Pico 2 W acts as the client. It opens an RFCOMM stream,
authenticates with the band, then sends an encrypted Xiaomi protobuf command.

The current firmware takes message bodies from **UART0 RX on GP1** (title
**UART**) or the second USB CDC interface (title **USB**). The worked
packets retain the original
**Pico 314** title and fixed sample text so that their bytes stay reproducible.
See [UART wiring](README.md#connect-a-uart-sender) and the
[USB console](README.md#use-the-usb-console).

**If you already have an authenticated session**, go to
[Build the notification](#build-the-notification). If your device receives
an acknowledgment but shows nothing, start with
[What the replies mean](#what-the-replies-mean). For board setup and flashing,
see the [README](README.md).

The [Arduino sketch](sketch/pico2w_miband11/pico2w_miband11.ino) is the
reference implementation for this guide. The version reply and hardware
observations below come from this model. The
[worked example](#worked-example) uses invented credentials and fixed inputs.
Other firmware may negotiate different parameters.

| Task | Where to start |
| --- | --- |
| Bring up a new Bluetooth client | [Open the link](#open-the-bluetooth-link) · [Negotiate the session](#negotiate-the-xiaomi-session) |
| Write a packet encoder or decoder | [SPP frames](#spp-v2-frames) · [Protobuf encoding](#encode-xiaomi-commands) |
| Implement the handshake | [Authentication](#authenticate-the-client-and-band) · [Command encryption](#encrypt-commands-after-authentication) |
| Send your own text | [Build an alert](#build-the-notification) · [Change the text](#change-the-text-or-send-again) |
| Diagnose a port | [Packet examples](#worked-example) · [Troubleshooting](#troubleshooting-by-last-successful-step) · [Source map](#source-map) |

## Message flow

```mermaid
sequenceDiagram
    participant C as Pico 2 W
    participant B as Band 11
    C->>B: SDP lookup for Serial Port (0x1101)
    B-->>C: RFCOMM server channel (5 observed)
    C->>B: Open RFCOMM and complete Bluetooth pairing if needed
    C->>B: Xiaomi version request (BA DC FE)
    B-->>C: Version reply (03 at offset 10)
    C->>B: Start session (A5 A5, type 2)
    B-->>C: Type 2, payload starts with 02
    C->>B: DATA 0, command 1/26, client nonce
    B-->>C: Command 1/26, band nonce and band proof
    C->>B: DATA 1, command 1/27, client proof and sealed device info
    B-->>C: Command 1/27, authentication result
    opt Read the screen wake preference
        C->>B: DATA 2, encrypted command 7/6
        B-->>C: Command 7/6, wake preference
    end
    C->>B: DATA 3, encrypted command 7/0, notification
    B-->>C: Transport ACK for sequence 3
    opt Band needs an app icon
        B-->>C: Command 7/16, package query
        C->>B: Transport ACK using the band's sequence
    end
```

The diagram omits intermediate transport ACKs. **Acknowledge every valid
incoming DATA frame**, including authentication replies and unexpected events.
Continue reading while waiting for a specific reply. A command reply and an
ACK can arrive in separate reads or together.

### Reading the notation

- `7/0` means Xiaomi command type 7, subtype 0. Command numbers, field numbers,
  lengths and offsets in prose are decimal unless prefixed by `0x`. Hex dumps
  show raw bytes in transmission order. Send binary bytes, without spaces,
  line endings or a string terminator.
- Offsets start at zero. `x[a:b]` includes byte `a` and stops before byte `b`.
  `||` concatenates byte strings. `LE16(n)` is a two-byte little-endian integer.
- `tx` means client to band. `rx` means band to client. The protocol calls the
  client the *phone* even when it is a microcontroller.
- Keep the **RFCOMM channel**, **SPP frame sequence**, **command subtype**
  and **notification ID** separate. For the example below these are 5, 3,
  0 and 12345 respectively.

## Open the Bluetooth link

You need the band's six-byte Classic address and the matching 16-byte Xiaomi
app authentication key. Enter them with [`pair`](README.md#pair-at-the-usb-prompt)
or in a private copy of the [configuration template](band11_config.example.h).
For BTstack, enter the
address bytes from left to right as printed. Decode a 32-character hex key
into 16 binary bytes. Bluetooth pairing establishes the radio link. The
Xiaomi key authenticates the application after that link opens.

1. Release the band's connection to Mi Fitness. On first pairing, open
   **Settings → System → Connect new phone** and accept the band prompt if
   one appears. A configured client can query the known address directly.
2. Query the Bluetooth Service Discovery Protocol (SDP) for the Serial Port
   service UUID `0x1101`. The sketch calls
   `sdp_client_query_rfcomm_channel_and_name_for_uuid()` and keeps the
   server channel reported by `SDP_EVENT_QUERY_RFCOMM_SERVICE`.
3. Wait for a successful `SDP_EVENT_QUERY_COMPLETE` with a nonzero channel.
   Call `rfcomm_create_channel()` with the address and that channel. The Pico
   accepts a Secure Simple Pairing confirmation only for the configured
   address while opening the connection.
4. On `RFCOMM_EVENT_CHANNEL_OPENED`, check the status and save the local
   connection ID and negotiated maximum frame size. Use the local ID for
   writes. The observed server channel was **5** and the maximum frame size
   was **990 bytes**. Discover both on each connection.
5. Request `RFCOMM_EVENT_CAN_SEND_NOW` before the first write. Queue subsequent
   writes in order, including ACKs. On each ready event, send one frame,
   remove it on success and request another event if the queue has more.

The remaining bytes in this guide travel inside the RFCOMM stream. The
Bluetooth stack supplies lower-layer headers. This path uses the Classic
Serial Port Profile (SPP) even if the same band also advertises over BLE.

## Negotiate the Xiaomi session

### Version exchange

Send this 11-byte version request once after RFCOMM opens.

```hex
BA DC FE 00 C0 03 00 00 00 00 EF
```

The band used for this project returned these 14 bytes.

```hex
BA DC FE 00 00 06 00 01 02 00 03 02 12 EF
```

For this initial format, the preamble is `BA DC FE` and the channel at
offset 3 is zero. The little-endian length at offsets 5–6 gives a total of `8 + length`
bytes including the trailing `EF`. The reply above has length 6. Wait for
the complete reply and check the channel, bounds and terminator before
reading byte 10. The sender accepts a version byte of at least 2. The value
here was **3**, and the band accepted the **SPP v2** framing below. A value
below 2 is outside the scope of this sender.

### Start request

Send the following **complete 30-byte frame**. Its first eight bytes are
the v2 header. The remaining 22 bytes are the exact `SESSION_REQUEST` used by
the sketch. If calling `send_v2(2, 0, ...)`, pass only those 22 bytes.

```hex
A5 A5 02 00 16 00 1D 4D
01 01 03 00 01 00 00 02 02 00 00 FC 03 02 00 20 00 04 02 00 10 27
```

The header encodes type 2, sequence 0, length `0x0016` and payload CRC
`0x4D1D`. The sketch uses the request parameters as shown without
interpreting them individually. Wait for a CRC-valid type 2
frame whose payload begins with `02`, then start authentication. This control
exchange leaves the first outgoing DATA sequence at zero.

## SPP v2 frames

Every v2 frame contains an eight-byte header followed by exactly `N` payload
bytes. No trailer follows the payload.

| Offset | Bytes | Meaning |
| --- | ---: | --- |
| 0–1 | 2 | Preamble `A5 A5` |
| 2 | 1 | Frame type in the low four bits. The client writes zero in the high four bits. |
| 3 | 1 | Sequence number, 0 through 255 |
| 4–5 | 2 | `LE16(N)`, counting the payload only |
| 6–7 | 2 | `LE16(CRC16_ARC(payload))` |
| 8 onward | N | Control data, command data or empty ACK |

| Type | Purpose | Receiver action |
| --- | --- | --- |
| 0 | Retransmission request | Delivery is unresolved. The Pico reconnects on this request. |
| 1 | ACK | Match the sequence against a sent DATA frame. Do not ACK an ACK. |
| 2 | Session control | In the startup state, look for payload byte `02`. |
| 3 | DATA | Queue an ACK for the received sequence, then dispatch the payload. |

Each direction has its own DATA sequence. Start the client counter at zero
when RFCOMM opens. Advance it modulo 256 for each new DATA frame successfully
queued. An ACK copies the incoming sequence and consumes no outgoing DATA
sequence. For example, the complete ACK for sequence 3 is
`A5 A5 01 03 00 00 00 00`.

### CRC and framing pseudocode

The payload checksum is CRC-16/ARC with initial value zero, reflected
polynomial `0xA001` and final XOR zero. It covers the **transmitted payload**
including its two command prefix bytes when present. An empty ACK has CRC
zero. In this pseudocode, `byte(n)` emits a single octet.

```text
crc16_arc(payload):
    crc = 0
    for b in payload:
        crc = crc XOR b
        repeat 8 times:
            low = crc AND 1
            crc = crc >> 1
            if low == 1:
                crc = crc XOR 0xA001
    return crc

frame(type, seq, payload):
    return hex("A5 A5") || byte(type AND 15) || byte(seq AND 255)
           || LE16(len(payload)) || LE16(crc16_arc(payload)) || payload
```

Treat RFCOMM as a stream. Append received bytes to a buffer, find the
expected preamble, wait for the header, read the length and wait for the full
frame. Preserve a partial preamble at the end of a read. Reject lengths
outside the available buffer capacity before waiting for the payload.
Validate the checksum before acknowledging or decrypting DATA. Consume only
the current frame and repeat for any bytes left over.

### DATA prefix

| First two payload bytes | Remaining bytes |
| --- | --- |
| `01 01` | Plain protobuf command during authentication. One field of the client proof is separately encrypted. |
| `01 02` | AES-CTR encryption of the complete serialized protobuf command after authentication |

The first `01` selects the command channel. The second byte identifies the
encoding. Leave both bytes in the clear. For other DATA channels, ACK the
valid transport frame and skip decoding it as a command.

### Receive loop

Keep transport handling active even while the application is waiting for
authentication or a notification response. The following pseudocode takes
one complete frame at a time after the version exchange.

```text
on_v2_frame(type, seq, payload):
    if checksum_failed: discard and return
    if type == 0: handle_retransmission_request(seq) and return
    if type == 1: record_transport_ack(seq) and return
    if type == 2: handle_session_control(payload) and return
    if type != 3: return

    queue(frame(1, seq, empty))
    if len(payload) < 2 or payload[0] != 1: return
    if payload[1] == 1:
        command = payload[2:]
    else if payload[1] == 2 and authenticated:
        command = AES_CTR(key=rx_key, initial_counter=rx_key, data=payload[2:])
    else:
        return
    dispatch_protobuf(command)
```

If your client cannot retransmit a requested frame, report the failure
and start a fresh session before sending another command. Do not treat
the retransmission request as successful delivery.

## Encode Xiaomi commands

The examples use three small protobuf helpers. A varint stores seven bits
per byte, least significant group first. Set bit 7 on every byte except the
last. For strings, encode UTF-8 first and count the bytes. A nested message
uses the same wire format as a byte string.

```text
U(field, n)     = varint(field << 3)       || varint(n)
B(field, bytes) = varint((field << 3) | 2) || varint(len(bytes)) || bytes
F(field, x)     = varint((field << 3) | 5) || float32_little_endian(x)

CMD(type, subtype, extra) = U(1, type) || U(2, subtype) || extra
```

`extra` is already encoded, including its field tag and length. Use an empty
byte string for a command with no additional fields. In particular, serialize
subtype zero explicitly as `10 00`. With a generated protobuf encoder, use a
field with presence so it preserves the explicit zero.

| Command field | Wire type | Meaning |
| ---: | --- | --- |
| 1 | 0, varint | Command type |
| 2 | 0, varint | Command subtype |
| 3 | 2, length-delimited | Authentication message |
| 9 | 2, length-delimited | Notification message or notification settings |
| 100 | 0, varint | Optional reply status. A nonzero value is an error. |

Field paths such as `3 → 31 → 1` start from the outer command and descend
into nested messages. Check bounds at each step. A missing status field
differs from an explicit success status. The sketch accepts the expected
authentication response if it carries no nonzero command status.

## Authenticate the client and band

Use a fresh session for every RFCOMM connection. Let `S` be the 16-byte
Xiaomi key, `P` a fresh 16-byte client nonce and `W` the band's 16-byte
nonce. The key stays local. All HMACs below use SHA-256 and return 32 raw
bytes. The first argument of `HMAC` is the key.

### 1. Send the client nonce

Generate `P` with a random source. Send command `1/26` on the plaintext
command channel. The nonce is at `3 → 30 → 1`.

```text
hello = CMD(1, 26, B(3, B(30, B(1, P))))
send frame(3, 0, hex("01 01") || hello)
```

### 2. Verify the band

Wait for a DATA reply carrying command `1/26`. ACK its frame. Read the
band nonce `W` at `3 → 31 → 1` and the 32-byte band proof at
`3 → 31 → 2`. Reject unexpected lengths. Derive the session material using
the nonce order below. The text `miwear-auth` is 11 ASCII bytes with no
trailing NUL. The counters are single binary bytes.

```text
PRK = HMAC(P || W, S)
T1  = HMAC(PRK, ASCII("miwear-auth") || byte(1))
T2  = HMAC(PRK, T1 || ASCII("miwear-auth") || byte(2))
M   = T1 || T2

rx_key    = M[0:16]
tx_key    = M[16:32]
rx_prefix = M[32:36]
tx_prefix = M[36:40]

expected_band_proof = HMAC(rx_key, W || P)
```

Compare the received proof with `expected_band_proof` using a constant-time
comparison in a new implementation. Stop on a mismatch. The sketch derives
both prefixes and uses only `tx_prefix` to seal the client metadata below.

### 3. Send the client proof

Reverse the nonce order for the client proof. Encode the client metadata
as the following protobuf message. These are the values that worked on the
Pico. Fields 1 and 4 are retained as observed constants.

```text
client_proof = HMAC(tx_key, P || W)
info = U(1, 0) || F(2, 34.0) || B(3, UTF8("Pico 2W"))
       || U(4, 224) || B(5, ASCII("TW"))
```

Field 2 is the client API level in the reference schema. It uses the
four-byte float `00 00 08 42`. Field 3 is the client name and field 5
is the region. The resulting 23 bytes before encryption are

```hex
08 00 15 00 00 08 42 1A 07 50 69 63 6F 20 32 57
20 E0 01 2A 02 54 57
```

Encrypt **only** `info` with AES-128-CCM. Use the 12-byte nonce
`tx_prefix || eight_zero_bytes`, empty associated data and a four-byte
authentication tag. Append the tag to the ciphertext. Send the enclosing
command `1/27` with the plaintext DATA prefix.

```text
sealed = CCM_Encrypt(tx_key, tx_prefix || zeros(8), info, aad=empty, tag_len=4)
step3  = B(1, client_proof) || B(2, sealed.ciphertext || sealed.tag)
proof  = CMD(1, 27, B(3, B(32, step3)))
send frame(3, 1, hex("01 01") || proof)
```

### 4. Wait for authentication to complete

ACK the band's DATA reply. Require command `1/27` after sending the proof
and reject a nonzero status. An ACK alone cannot complete authentication.
The reference schema has an optional `AuthStep4` at `3 → 33`. The demo
does not depend on the meanings of its inner fields.

## Encrypt commands after authentication

For each command, serialize the entire `CMD` first. The Classic sender uses
AES-128-CTR with the direction's 16-byte session key. It copies those same 16
bytes into the initial counter block at the beginning of **each command**.
Increment the 128-bit counter in big-endian order for successive 16-byte
blocks of that command. Preserve the exact plaintext length, including a
partial last block. This describes the device's wire format for compatibility.

```text
outgoing = AES_CTR(key=tx_key, initial_counter=tx_key, data=command)
payload  = hex("01 02") || outgoing
send frame(3, next_tx_sequence, payload)

# On receipt of a CRC-valid DATA frame with prefix 01 02
incoming = AES_CTR(key=rx_key, initial_counter=rx_key, data=received_payload[2:])
```

The SPP sequence belongs in the frame header. The CCM nonce and tag apply
only to the metadata in the previous step. For a CTR command, the frame
payload length is exactly the protobuf length plus two. Compute the CRC
after adding the prefix to the ciphertext.

### Optional screen wake query

The Pico sends `CMD(7, 6, empty)` immediately after authentication. Its
plaintext bytes are `08 07 10 06`. The band replies with command `7/6` and
the Boolean at `9 → 7` indicates whether notifications can wake the screen.
Read 0 as off, 1 as on and a missing field as unknown. The query does not
change the setting.

The demo waits four seconds after authentication to let the pairing screen
clear. It does not require the query reply before sending the alert. With
the query, the notification uses sequence 3. If you omit the query, the
next DATA sequence is 2. Neither the delay nor the query is a field of the
notification.

## Build the notification

Send **command type 7, subtype 0**. The title, body and other fields live
inside `Notification3`. The only path from the outer command to that
message is **9 → 3 → 1** in the schema used here.

```text
Command
├── 1  type = 7
├── 2  subtype = 0
└── 9  Notification
    └── 3  Notification2
        └── 1  Notification3
            ├── 1  package
            ├── 2  appName
            ├── 3  title
            ├── 4  unknown4
            ├── 5  body
            ├── 6  timestamp
            └── 7  id
```

| Inner field | Tag byte | Encoding | Example and purpose |
| ---: | --- | --- | --- |
| 1 | `0A` | UTF-8 | `org.python.miband` identifies the source for icon queries. |
| 2 | `12` | UTF-8 | `Pico 2W` is the displayed app name. Keep it nonempty. |
| 3 | `1A` | UTF-8 | `Pico 314` is the title. |
| 4 | `22` | UTF-8 | Empty placeholder. Preserve the two bytes `22 00`. |
| 5 | `2A` | UTF-8 | `Hello from Pico 2W` is the message body. |
| 6 | `32` | ASCII | `20260102T030405` is local time in `yyyyMMdd'T'HHmmss` format. |
| 7 | `38` | uint32 varint | `12345` identifies this notification for later events. |

Use a fresh ID for each new alert. The sketch generates a positive odd
31-bit value and estimates time from the build timestamp plus uptime.
Use a clock set to local time if the displayed time must stay accurate
across resets.

### Construct the command from the inside out

```text
U8String(field, s) = B(field, UTF8(s))

inner = U8String(1, "org.python.miband") || U8String(2, "Pico 2W")
        || U8String(3, title) || B(4, empty) || U8String(5, body)
        || B(6, ASCII(timestamp)) || U(7, notification_id)

notification2 = B(1, inner)
notification  = B(3, notification2)
command       = CMD(7, 0, B(9, notification))
ciphertext    = AES_CTR(key=tx_key, initial_counter=tx_key, data=command)
wire          = frame(3, next_tx_sequence, hex("01 02") || ciphertext)
```

Recalculate every enclosing length when text changes. For example, the
UTF-8 encoding of `你好` is six bytes, so the complete body field would
be `2A 06 E4 BD A0 E5 A5 BD`.
A length of 128 takes two varint bytes, `80 01`, which also affects the
parent length.

In the sketch, `send_command(7, 0, 9, notification, size)` writes field 9,
encrypts, adds the DATA prefix and queues the frame. Pass it the encoded
`Notification` that starts with field 3. Adding another field 1 at this
point produces **9 → 1 → 3 → 1**. That was the cause of an early failure
in this project. The band acknowledged the frame but showed no message.

### Change the text or send again

Send UTF-8 to GP1 at 9600 baud, 8N1. The Pico accepts CR, LF, CRLF
or 500 ms of silence as a boundary. It ignores empty input. UART delimiters
are local framing and do not appear in the protobuf. For example, sending
`E4 BD A0 E5 A5 BD 0D 0A` produces one body field
`2A 06 E4 BD A0 E5 A5 BD` for `你好`.

On ACM1, `send 你好` followed by Enter or the same text at the `1`
prompt produces the same body. Only CR, LF or CRLF ends console input.
The `send ` prefix stays local. The title changes from `UART` to `USB`,
reducing the encoded title field by one byte. Recompute the enclosing
protobuf lengths and the SPP length and CRC when changing this field.

The [shared queue](sketch/pico2w_miband11/UartInbox.h) accepts up to 2048
bytes per message, including incomplete code points across reads. It checks
the entire message for valid UTF-8 before making any part available for
transmission. It rejects incomplete characters at the message boundary.
The 16-slot FIFO holds chunks of up to 180 bytes. If a new message cannot
fit in the remaining slots, it drops the whole new message and reports the
problem over USB. Existing messages retain their order.

Each chunk is a separate notification with its own ID, timestamp and DATA
sequence. The firmware passes the exact byte length to `put_blob()` for
field 5. It never splits a UTF-8 code point. A sequence of multiple code
points, such as a base character followed by a combining mark, can span two
notifications. The band's font determines which characters it renders.

The sender waits for a matching frame ACK before advancing to the next
chunk. It continues accepting UART input while disconnected. Unwritten
chunks stay in RAM on reconnect. Switching targets requires an empty queue. If the link drops after a successful
RFCOMM write and before an ACK, the sender reports uncertain delivery and
advances past that chunk to avoid a duplicate. A reboot clears the FIFO.

The encoded `Notification3` buffer is 256 bytes. With title `UART`, the
current metadata, a five-byte ID and a two-byte body length varint, the
overhead is 62 bytes. The 180-byte body limit leaves 14 bytes spare.
The surrounding buffers hold 264 and 272 bytes. Recalculate overhead if
you change the fixed strings because the protobuf writers do not check
their output capacity. The band's display limit was not measured.

## Worked example

The following bytes use the original demo text with **synthetic** key material,
a fixed time of `20260102T030405` and decimal notification ID `12345`.
The hex dumps are suitable for comparing encoders. A live band supplies its
own nonce and requires its own key, so the encrypted frames change each session.

### Handshake values

```text
S          00 01 02 03 04 05 06 07 08 09 0A 0B 0C 0D 0E 0F
P          10 11 12 13 14 15 16 17 18 19 1A 1B 1C 1D 1E 1F
W          20 21 22 23 24 25 26 27 28 29 2A 2B 2C 2D 2E 2F

rx_key     D7 38 07 4E 65 70 AB B5 0D 00 1D B7 0F 49 7A 37
tx_key     92 3E 29 5E 02 AE CB 76 19 A8 E1 B9 F5 74 C9 88
rx_prefix  86 76 D2 25
tx_prefix  23 86 9A 15
```

The first client DATA frame carries `1/26`. The `F2 01` bytes encode the
length-delimited tag for field 30.

```hex
A5 A5 03 00 1D 00 66 8A 01 01 08 01 10 1A 1A 15
F2 01 12 0A 10 10 11 12 13 14 15 16 17 18 19 1A
1B 1C 1D 1E 1F
```

For the example band nonce, the expected band proof is

```hex
17 AA 8E EC AC 21 D9 D7 1C BA 6E A6 53 D1 26 D7
7A BC 2F 4D 03 57 F1 CC E0 1D 43 3D 40 E4 22 35
```

Here is a synthetic band reply carrying those values. This dump starts at
the protobuf command, after the SPP header and `01 01` prefix. Field 31
starts with `FA 01`. Inside it, `0A 10` introduces the 16-byte nonce and
`12 20` introduces the 32-byte proof.

```hex
08 01 10 1A 1A 37 FA 01 34 0A 10 20 21 22 23 24
25 26 27 28 29 2A 2B 2C 2D 2E 2F 12 20 17 AA 8E
EC AC 21 D9 D7 1C BA 6E A6 53 D1 26 D7 7A BC 2F
4D 03 57 F1 CC E0 1D 43 3D 40 E4 22 35
```

The client proof is

```hex
7E 6E 4D 78 62 82 C1 AF 44 41 B2 ED 31 5D A9 3C
8A E2 C8 20 A7 2D F5 84 D6 23 15 D7 39 13 A9 DC
```

The CCM nonce is `23 86 9A 15 00 00 00 00 00 00 00 00`. Encrypting the
23 metadata bytes produces the following 27 bytes, ending in the four-byte
tag `C6 0F 00 5D`.

```hex
80 6D AD 1C 23 87 04 C0 42 7A 27 43 E0 0D 96 C1
90 5E 11 CC EA E4 F3 C6 0F 00 5D
```

The complete client DATA frame for `1/27` uses sequence 1. The tag for
protobuf field 32 is `82 02`.

```hex
A5 A5 03 01 4A 00 C4 86 01 01 08 01 10 1B 1A 42
82 02 3F 0A 20 7E 6E 4D 78 62 82 C1 AF 44 41 B2
ED 31 5D A9 3C 8A E2 C8 20 A7 2D F5 84 D6 23 15
D7 39 13 A9 DC 12 1B 80 6D AD 1C 23 87 04 C0 42
7A 27 43 E0 0D 96 C1 90 5E 11 CC EA E4 F3 C6 0F
00 5D
```

After a successful authentication reply, the optional wake query uses
sequence 2.

```hex
A5 A5 03 02 06 00 12 40 01 02 B7 E3 50 3A
```

### Notification before encryption

The complete plaintext command is 90 bytes. Compare this first if your
band acknowledges a frame but does not show an alert.

```hex
08 07 10 00 4A 54 1A 52 0A 50 0A 11 6F 72 67 2E
70 79 74 68 6F 6E 2E 6D 69 62 61 6E 64 12 07 50
69 63 6F 20 32 57 1A 08 50 69 63 6F 20 33 31 34
22 00 2A 12 48 65 6C 6C 6F 20 66 72 6F 6D 20 50
69 63 6F 20 32 57 32 0F 32 30 32 36 30 31 30 32
54 30 33 30 34 30 35 38 B9 60
```

| Leading bytes | Interpretation |
| --- | --- |
| `08 07 10 00` | Type 7 and explicit subtype 0 |
| `4A 54` | Field 9 contains 84 bytes of `Notification` |
| `1A 52` | Field 3 contains 82 bytes of `Notification2` |
| `0A 50` | Field 1 contains 80 bytes of `Notification3` |
| `0A 11` | The first inner field contains the 17-byte package name |

The final `38 B9 60` encodes field 7 with decimal value 12345. Only the
four command bytes and the field tags are fixed across different lengths,
IDs and text.

### Notification on the RFCOMM stream

For this example, the eight-byte header and the 92-byte payload together
occupy 100 bytes. The first two payload bytes are the clear command prefix.
The remaining 90 bytes are the encrypted command.

```hex
A5 A5 03 03 5C 00 AE 21 01 02 B7 E3 50 3C 3A EC
63 E6 56 C9 F1 B4 2E DB 2E 1B 9A 8A 47 22 52 5E
28 96 73 AF 25 C5 32 72 31 0E BC B3 2B 9B 8A 98
DF 0B 0D AF D7 BE 31 40 49 18 BF 0F 3D 63 CA 25
71 C2 32 15 11 14 F7 0E 31 34 CC 65 67 3A 54 38
06 53 3A DA C7 46 CE A5 1B 4E 99 98 75 E2 3C E5
86 91 9D 1C
```

Read the header as type 3, sequence 3, payload length `5C 00` and CRC
`AE 21` (numeric value `0x21AE`). The matching transport ACK is

```hex
A5 A5 01 03 00 00 00 00
```

## What the replies mean

| Observation | What it establishes |
| --- | --- |
| `UART queued …` | All chunks of the UART message were accepted into RAM. |
| `Notification frame …` | The sender queued the encrypted notification for RFCOMM. |
| `rfcomm_send()` returns zero | The local Bluetooth stack accepted the bytes. |
| Type 1 ACK with the expected sequence | The peer acknowledged the SPP frame. A malformed inner command can reach this point. |
| `7/0` reply with explicit field 100 equal to zero | The band reported command success, if it sends this reply. A popup is still unconfirmed. |
| `7/16` with the source package at `9 → 16 → 1` | The band parsed a package identifier and queried its icon. The package can be truncated. An icon may already be cached. |
| `7/1` with a matching ID at `9 → 4 → 1 → 1` | The band reported dismissal of that notification. Field 1 inside the dismissal message can repeat. |
| Entry in the band's notification list | The band stored the alert. |
| Visible popup | The screen presented the alert. |

Use `rx summary` on ACM1 to see incoming command IDs and field 100 when
present. `rx hex` adds decrypted command bytes after the two-byte DATA
prefix for authenticated non-auth commands. For `7/13` the console reads
the text from `9 → 12 → 2` if provided. Ordinary alerts may only receive a
transport ACK. This sender does not enable phone-call actions or forward
replies to a phone.

In the successful run, the band reported wake enabled, acknowledged frame 3
and requested the source icon. The wearer confirmed the **Pico 314** popup.
The demo did not need to upload an icon to display the text.

## Troubleshooting by last successful step

| Symptom | What to check next |
| --- | --- |
| No output immediately after power-up | Open the first CDC port at 115200 baud. At info or trace level it prints status every ten seconds. Type `status` on the second port for immediate feedback. |
| No queued message | Check sender TX to GP1 and a shared ground. Use 9600 8N1, then send a newline or pause for at least 500 ms. |
| Invalid UTF-8 | Configure the sender for UTF-8 and avoid idle gaps of 500 ms or more inside a character. Check the UART voltage and baud rate. |
| SDP page timeout `0x04` | Check the Classic address byte order, proximity and phone connection. Reopen **Connect new phone** if needed. |
| RFCOMM open fails with `0x66` | BTstack reports a security refusal. Complete Classic pairing and handle the confirmation event for the target band. |
| SDP or link ends with `0x6A` | BTstack reports a baseband disconnect. Let the previous operation finish before retrying. |
| RFCOMM opens but no version reply arrives | Wait for the send-ready event, check the write result and compare the 11-byte probe. |
| Send returns `0x57` | BTstack reports full ACL buffers. Queue the ACK and next command separately. Send one per ready event. |
| CRC mismatch | Check byte order, stream reassembly and length. Include both DATA prefix bytes and the transmitted command bytes in the CRC. |
| Band proof mismatch | Confirm the app key belongs to this band. Check raw byte lengths, nonce order and the receive key slice. |
| Client proof sent but authentication stalls | Check the `01 01` prefix, explicit zero in metadata, little-endian float, CCM nonce and four-byte tag. Wait for a `1/27` command reply. |
| Frame ACK but empty notification list | Decode the plaintext `7/0` command. Check `10 00`, the `9 → 3 → 1` path, a nonempty app name and all UTF-8 byte lengths. Check CTR direction and the counter initialization. |
| Alert in list but no popup | Read `7/6`, check Do Not Disturb and exit the pairing screen. These affect presentation independently of frame receipt. |

The sketch retries SDP when disconnected and idle. It requests a reconnect
after 15 seconds without authentication or 10 seconds without a notification
frame ACK. It does not implement SPP retransmission or fragmentation.
The Bluetooth receive buffer is 2048 bytes. There are four queued
frame slots, a 900-byte SPP payload cap, and a 492-byte limit on the
payload passed into `send_command()`. These are separate from the smaller
notification buffers. When porting, enforce the negotiated RFCOMM limit,
bound waits for each state and reset partial frames, counters, pending
ACKs and session keys on disconnect.

## Source map

| Topic | Implementation |
| --- | --- |
| Command processing and band selection | [`commandLine()`](sketch/pico2w_miband11/pico2w_miband11.ino#L636) |
| USB menu, log levels and asynchronous replies | [`Console.cpp`](sketch/pico2w_miband11/Console.cpp) |
| Saved band address and app key | [`BandProfile.cpp`](sketch/pico2w_miband11/BandProfile.cpp) |
| UART input, shared UTF-8 validation and buffering | [`UartInbox.h`](sketch/pico2w_miband11/UartInbox.h) |
| Protobuf fields and crypto helpers | [`put_varint()` through `aes_ccm_encrypt()`](sketch/pico2w_miband11/pico2w_miband11.ino#L86) |
| SPP frames and command wrapping | [`crc16_arc()`, `send_v2()` and `send_command()`](sketch/pico2w_miband11/pico2w_miband11.ino#L183) |
| Nonces, proofs and incoming commands | [`send_auth_request()` through `on_command()`](sketch/pico2w_miband11/pico2w_miband11.ino#L229) |
| Alert construction and receive path | [`send_notification()`, `process_v2()` and `parse_stream()`](sketch/pico2w_miband11/pico2w_miband11.ino#L342) |
| Discovery, pairing and write scheduling | [`start_sdp_query()` and `packet_handler()`](sketch/pico2w_miband11/pico2w_miband11.ino#L428) |

The related project contains a snapshot of the Gadgetbridge
[authentication schema](https://github.com/dendoh/miband-notify/blob/a6fee0eb833ab197e12b3dd702feaea904b27945/reference/xiaomi.proto#L13),
[notification schema](https://github.com/dendoh/miband-notify/blob/a6fee0eb833ab197e12b3dd702feaea904b27945/reference/xiaomi.proto#L662)
and [notification builder](https://github.com/dendoh/miband-notify/blob/a6fee0eb833ab197e12b3dd702feaea904b27945/reference/XiaomiNotificationService.java#L175).
See [NOTICE.md](NOTICE.md) for attribution.

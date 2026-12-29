# Attribution

The Arduino sketch ports the Xiaomi authentication, notification and
Bluetooth Classic SPP framing used in the
[dendoh/miband-notify](https://github.com/dendoh/miband-notify) project.
The protocol code is adapted from
[Gadgetbridge](https://codeberg.org/Freeyourgadget/Gadgetbridge) under
the GNU Affero General Public License, version 3 or later.

The Gadgetbridge Xiaomi authentication and notification sources credit
Andreas Shimokawa, José Rebelo and Yoran Vulker (copyright 2023–2024).
The relevant upstream files include `XiaomiAuthService.java`,
`XiaomiNotificationService.java`, `xiaomi.proto`, `XiaomiSppSupport.java`,
`XiaomiSppProtocolV1.java`, `XiaomiSppProtocolV2.java`,
`XiaomiSppPacketV1.java` and `XiaomiSppPacketV2.java`.

This port implements the sender in C++ for the Raspberry Pi Pico 2 W,
uses BTstack for Classic Bluetooth and BearSSL for cryptography, and
queues outgoing frames until RFCOMM is ready. The board core and its
libraries are supplied separately under their own licenses.

See [LICENSE](LICENSE) for the license text and warranty terms.

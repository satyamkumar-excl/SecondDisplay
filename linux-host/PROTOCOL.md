# SecondDisp TCP video draft v2

This wire format is implemented by the Linux host and mock receiver and verified with the compatible Android receiver. The operator supplies the destination address and TCP port. Avahi advertises `_seconddisp._tcp.local` with `txtvers=1` and `proto=2` in decoding mode. Discovery supplies a candidate endpoint. TCP has no authentication or encryption. See the README for the tested receiver and hardware.

All integer fields are unsigned and big-endian. The wire format has no padding or alignment bytes. TCP can fragment or coalesce any field. A connection carries one video session.

## Connection and configuration

1. The host connects to the supplied endpoint. The production socket is bound to the selected USB interface. The explicit local test connects over IPv4 loopback.
2. The host sends the fixed 16-byte hello below. The receiver validates the version and configuration and initializes the decoder. It sends the 12-byte handshake reply below. It closes for an unrecognized magic or an incomplete hello. With valid magic, it replies with a rejection status for an unsupported version, unsupported configuration, or synchronous decoder setup failure, then closes.
3. The sender waits for the complete reply and starts the capture and encoder pipeline only after a valid acceptance. A rejection, invalid reply, timeout, or EOF aborts the session without transmitting access units. There is no automatic version downgrade.
4. After the host drains its encoder and sends the end record, the receiver finishes decoding and sends the final decoded-frame acknowledgment if successful.

| Byte offset | Bytes | Field | v2 value |
| ---: | ---: | --- | --- |
| 0 | 4 | ASCII magic | `SDSP` |
| 4 | 2 | Version | 2 |
| 6 | 2 | Width in pixels | 2000 |
| 8 | 2 | Height in pixels | 1200 |
| 10 | 2 | Frame-rate numerator | 60 |
| 12 | 2 | Frame-rate denominator | 1 |
| 14 | 2 | Reserved | 0 |

The exact configuration bytes in hex are `53 44 53 50 00 02 07 D0 04 B0 00 3C 00 01 00 00`.

## Receiver handshake reply

| Byte offset | Bytes | Field | Value |
| ---: | ---: | --- | --- |
| 0 | 4 | ASCII magic | `SDHA` (hex `53 44 48 41`) |
| 4 | 2 | Receiver protocol version | 2 |
| 6 | 2 | Status | 0 accepted, 1 unsupported version, 2 unsupported configuration, 3 decoder unavailable |
| 8 | 4 | Reserved | 0 |

| Status | Exact reply bytes (hex) | Host result |
| ---: | --- | --- |
| 0 | `53 44 48 41 00 02 00 00 00 00 00 00` | Starts the capture and encoder pipeline |
| 1 | `53 44 48 41 00 02 00 01 00 00 00 00` | `receiver rejected protocol version` |
| 2 | `53 44 48 41 00 02 00 02 00 00 00 00` | `receiver rejected stream configuration` |
| 3 | `53 44 48 41 00 02 00 03 00 00 00 00` | `receiver decoder unavailable` |

All replies carry the receiver's version. A complete reply with invalid magic, version, status, or reserved bytes produces `invalid receiver handshake response`. An incomplete reply followed by EOF produces `receiver handshake: unexpected TCP EOF`. A silent peer produces `receiver handshake: TCP I/O deadline exceeded` after the 3-second read deadline. The host releases the portal session and socket and exits with status 5 on these failures and on explicit rejection. User interruption exits with status 130. The mock logs the failed connection and continues listening. Acceptance confirms configuration admission and decoder setup initiation. The later `SDOK` confirms successful decoding.

A v1 sender or receiver must be upgraded to stream to a v2 peer. The discovery-only mock retains its `proto=1` TXT and the host discovery command has a `--stream` filter for v2 peers.

## Access-unit and end records

| Byte offset | Bytes | Field |
| ---: | ---: | --- |
| 0 | 4 | Record type |
| 4 | 4 | Payload length in bytes |
| 8 | 8 | Presentation timestamp in nanoseconds |
| 16 | Payload length | Payload |

- **Type 1, video.** The payload is exactly one H.264 Annex B access unit. Length is 1 through 8,388,608 bytes inclusive. NAL units use Annex B start codes. The sender uses access-unit alignment and zero B-frames and sends units in presentation order. The first access unit contains in-band SPS and PPS before an IDR NAL. The sender repeats SPS and PPS at subsequent IDRs.
- **Type 2, end.** Length and timestamp are both zero. This is valid after at least one video record. There is no payload.
- Other types, invalid lengths, and invalid timestamps cause rejection.

The sender subtracts the first encoded PTS from each encoded PTS. The first wire timestamp is zero and following timestamps must strictly increase. The timestamps are relative to the start of the stream. A receiver rejects values at or above `2^64 − 1 − 1,000,000,000` nanoseconds to keep the decoder timestamp range valid. There is no separate DTS or duration field. The mock sets DTS equal to PTS and uses a nominal frame duration of 16,666,666 ns with 60/1 caps.

## Completion acknowledgment

After receiving type 2, the mock drains its decoder to EOS. It checks the decoded 2000×1200 at 60/1 caps, one decoded frame per received access unit, and zero corrupt frames. Only then does it send exactly 12 bytes.

| Byte offset | Bytes | Field |
| ---: | ---: | --- |
| 0 | 4 | ASCII `SDOK` (hex `53 44 4F 4B`) |
| 4 | 8 | Decoded frame count |

The host succeeds only when the acknowledgment magic is correct and the decoded count matches the number of access units sent. The mock closes the session after responding. Once streaming begins, a failure closes the connection without a completion acknowledgment and logs the reason.

## Queue bounds, deadlines, and disconnects

| Operation | Bound or deadline |
| --- | --- |
| Host encoder input | 2 raw frames, drops oldest by default. Baseline holds 8 raw frames and blocks. |
| Host transport sink | 2 access units, nonleaky |
| Receiver decoder input | 8 access units, plus one record being read or admitted |
| TCP connect and pre-stream handshake | 3 seconds each for connect, hello send, hello receive, reply send, and sender reply read. |
| Access-unit send | 3 seconds for the whole record including payload |
| Access-unit receive | No fixed session limit while waiting for the next record (USB path and decoder are checked periodically). Once the first byte arrives, 3 seconds to read the rest of the record including payload. |
| Receiver decoder queue admission | 3 seconds |
| Normal shutdown | Host encoder drain watchdog 10 seconds. Receiver decoder drain 8 seconds. Host end-record write and receiver ACK write 3 seconds each. Host ACK read 10 seconds. |

The sender checks for an interface index change, socket hangup, or an early receiver response while capture is active. A send timeout or failure stops the pipeline. Abrupt EOF, malformed records, invalid decode, or a missing acknowledgment fail the session. Ctrl+C aborts capture and releases the portal and socket. There is no automatic reconnect or application-level retransmission. A fresh session restarts with a new configuration and initial IDR. Loopback tests verified peer shutdown and TCP backpressure. Physical USB cable removal remains unverified.

Implementation references are [wire encoding and I/O](video_wire.hpp), [sender](video_sender.hpp), and [receiver](video_receive.hpp).

## USB authentication proposal

**Implementation status.** Task 007 sends the hello, acceptance reply, video and completion acknowledgment over plain TCP. No credentials, TLS session, or peer authentication are implemented. A successful `SDHA` confirms the peer's acceptance of the video configuration.

Use TLS 1.3 with an external pre-shared key through a maintained TLS library to avoid deploying certificates on the USB link. Assign a unique 32-byte random key to exactly one host/receiver pair with fixed client/server roles. Provision it out of band during explicit pairing, store it in the platform credential store, and support replacing or revoking it. The advertised service, IP address, and USB ancestry select a route and endpoint. Authentication comes from the provisioned key. Keep the key out of TXT records, CLI arguments, and logs. [TLS 1.3](https://www.rfc-editor.org/rfc/rfc8446.html) · [External PSK guidance](https://www.rfc-editor.org/rfc/rfc9257.html)

Complete TLS before sending `SDSP`, disable 0-RTT, and enforce authenticated transport when that mode is enabled. Carry the same framed bytes inside TLS and fail closed if authentication fails. The current v2 implementation uses plain TCP. Authentication and key provisioning are proposed work.

## LAN video

The Android app binds TCP 47994 to a selected local IPv4 address. A new TLS 1.3 session requires both saved certificates. After verification the tablet sends an encrypted ASCII A. Linux waits for this before requesting the GNOME monitor. After permission Linux sends an encrypted ASCII V to start the v2 hello deadline. All v2 bytes flow inside the same TLS session. Any failure closes the connection. Legacy plaintext USB video uses a separate listener on TCP 47990.

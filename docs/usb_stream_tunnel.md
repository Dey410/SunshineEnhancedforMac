# USB wired streaming on macOS

With `usb_wired_streaming_enabled = enabled`, Sunshine Enhanced offers itself to VoidLink on an iPad
that is connected to the Mac by a USB cable. VoidLink can then pair, list apps and stream over
the cable, with the iPad's Wi-Fi off. The option is off by default, and changing it needs a
restart.

To use it:

1. Turn on **USB Wired Streaming** under **Settings → Network** in Sunshine Enhanced for Mac, or set
   `usb_wired_streaming_enabled = enabled` in `sunshine.conf`, and restart the service.
2. Connect the iPad to the Mac by cable and unlock it. If it asks whether to trust this computer,
   trust it.
3. In VoidLink, choose the Mac from the **USB** button on the host page. If the iPad hasn't paired
   with this host yet, enter the PIN VoidLink shows in **Devices → Pair Device…** in Sunshine Enhanced for Mac.

The log says `VoidLink USB: offered this host to the iPad on USB` when the offer reaches VoidLink,
and `Streaming video over USB` when a stream sends its video over the cable.

The protocol is the one Foundation Sunshine's Windows tunnel defines, so a VoidLink version that
streams from Foundation Sunshine over USB also streams from SunshineEnhanced. Only the host's side
differs: Sunshine Enhanced reaches the iPad through macOS's usbmuxd instead of Apple Mobile Device
Service.

## How it works

Sunshine Enhanced asks usbmuxd (`/var/run/usbmuxd`) every two seconds which devices are on USB, and
connects to port 41849 on each one, where VoidLink listens on the iPad's loopback. A device that
refuses, such as one without VoidLink open, gets asked again at the next poll.

The first connection carries the offer: a two-byte big-endian length, then JSON with `type`
(`offer`), a random `session`, `hostId` and `hostName` as serverinfo reports them, the seven
mapped ports in the order below, and `directVideo: true`.

| Service index | Service | Transport |
| --- | --- | --- |
| 0 | GameStream HTTP, including the start of pairing | TCP |
| 1 | GameStream HTTPS, including the end of pairing, apps, launch and resume | TCP |
| 2 | RTSP | TCP |
| 3 | Video's UDP port, which VoidLink doesn't use with direct video | UDP |
| 4 | ENet control and input | UDP |
| 5 | Audio | UDP |
| 6 | Microphone, played into the virtual microphone; see [stream_mic](configuration.md#stream_mic) | UDP |
| 7 | Direct video, not backed by a port | USB |

VoidLink sends `OPEN <id> <service-index>\n` on the first connection for each channel it wants.
Sunshine Enhanced connects to the service on its own loopback, opens another USB connection, and starts
it with a length-prefixed JSON header with `type` (`channel`), the same `session`, and the `id`.
TCP services then carry bytes as they are. UDP services carry each datagram after a two-byte
big-endian length. Closing the first connection closes every channel of the offer.

`OPEN <id> 7\n` opens the direct video channel instead. Its header has `type` (`video`),
`session`, `id`, and a single-use `token`. VoidLink sends the token in the
`X-SS-USB-Direct-Video` header of its HTTPS launch or resume, and asks for
`x-ml-video.usbStreamVersion:1` in RTSP ANNOUNCE. Sunshine Enhanced confirms with
`X-SS-USB-Video-Version: 1`, or answers 461 when the channel is closed or the client asks for
another version or a packet size that doesn't fit in a framed datagram. A launch or resume with a
token that is unknown, already used, or closed gets status 400.

VoidLink sends one `V` byte on the video connection when it starts reading. Sunshine Enhanced then sends
the stream's video datagrams, encryption prefixes and FEC included, each after a two-byte
big-endian length. There is no video UDP socket or ping. When the cable falls behind by more than
8 MB, Sunshine Enhanced drops what is queued and asks the encoder for an IDR frame. When the channel
closes, the stream ends.

## Security

The tunnel relays only the configured GameStream ports, and GameStream still does
authentication, certificate checks, and RTSP and media encryption. Sunshine Enhanced connects to its own
bind address: an empty `bind_address` or `0.0.0.0` becomes `127.0.0.1`, `::` becomes `::1`, and
any other address is used as it is. Connections from the tunnel come from loopback, so the host
sees a local client.

## Troubleshooting

- No offer in the log: check that the iPad is unlocked and trusts this Mac, and that VoidLink is
  open with USB streaming available.
- `Rejecting a stream start whose direct USB video token is invalid or expired`: the video
  channel closed before the launch reached SunshineEnhanced. Start the stream again.
- RTSP 461 `Direct USB Video Unavailable`: the client didn't ask for version 1, or its packet size
  doesn't fit. The log says which.

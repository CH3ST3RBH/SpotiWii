# How the Wii and the helper talk

The Wii opens one TCP connection to the helper, on port 8732 by default. Both
sides first send the four bytes `SPW1`. All numbers are big-endian.

## Helper to Wii

Each message is an 8-byte header (one type byte, three zero bytes, a 32-bit
payload length) followed by the payload. The payload is at most 8192 bytes.

| Type | Payload |
| --- | --- |
| `A` | Sound: 48 kHz, stereo, signed 16-bit PCM |
| `M` | Song details: seven ASCII lines, see below |
| `P` | Empty. Sent about once a second when there is no sound |

The lines of `M` are title, artist, album, status (`idle`, `playing`, `paused`
or `buffering`), position in ms, length in ms, and volume from 0 to 100 (`-1`
if unknown). The Wii gives up on a connection that is silent for 5 seconds.

## Wii to helper

Single bytes: `p` play or pause, `n` next, `b` previous, `+` louder, `-` quieter.

## Security

The connection has no password or encryption. The helper refuses addresses
outside the local network, but anyone on that network can connect. A new
connection replaces the old one. No Spotify login details are ever sent.

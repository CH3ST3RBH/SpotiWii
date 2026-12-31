# Spwiitify for the Wii

Turns the Wii into a Spotify speaker. You pick music in the Spotify app on your
phone or computer, and the Wii plays it.

It's adapted from the player inside [Raspotify](https://github.com/dtcooper/raspotify):
[librespot](https://github.com/librespot-org/librespot), by way of its C++
relative [spotify-wiiu](https://github.com/Happynico7504/spotify-wiiu).

> **Early test version.** It works in an emulator against a stand-in for
> Spotify's servers. It hasn't been tried on a real Wii or with real Spotify yet.

## Before you start

- You need Spotify Premium.
- Spotify refuses sound to unofficial players on many accounts, mostly newer
  ones. If yours is one, the app connects, says so, and stays silent. It doesn't
  try to get around the block.
- This isn't approved by Spotify. It signs in with librespot's app id, not one of
  its own.

## Install

1. Copy the `apps` folder to the Wii's SD card, so that you have
   `apps/spwiitify/boot.dol`.
2. Check that the Wii's date is right. Secure connections depend on it.
3. Start Spwiitify from the Homebrew Channel.
4. Open the address it shows on a phone or computer and enter the code.
5. In the Spotify app, play a song and choose **Wii** as the device.

| Button | Does |
| --- | --- |
| A | Play or pause |
| Left, Right | Previous or next song |
| +, - | Volume |
| HOME | Exit |

On Windows, [`send-to-wii`](../send-to-wii) can do step 1 over your network instead.

## What it keeps on the SD card

Everything is in `apps/spwiitify`:

- `sign-in.dat` keeps you signed in. It isn't your password, but **anyone with
  this file can use your account**, so don't share it. Delete it to sign out.
- `device-id.txt` is a random number Spotify knows this Wii by.
- `log.txt` describes the last run. It leaves out your username, sign-in details
  and keys. It does name songs.

Music is never saved. The app only talks to Spotify.

## Build

You need [devkitPro](https://devkitpro.org/wiki/Getting_Started) with `wii-dev`,
`ppc-libvorbisidec`, `ppc-libjpeg-turbo` and `ppc-zlib`, plus Python 3.

```
libs/build.sh   # once: downloads and builds Mbed TLS and curl
make package    # makes spwiitify.zip
```

`tests/README.md` explains how to test it without a Wii.

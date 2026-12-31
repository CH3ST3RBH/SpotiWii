# Testing without a Wii

GitHub runs all of this on every pull request, from
`.github/workflows/tests.yml`. Each run keeps its logs, recorded sound and
pictures of the screen, and the built app, at the bottom of its page.

None of it uses real Spotify, a real Wii or a Wii Remote, so try those by hand
before a release. Shuffle and long playlists aren't tested either.

## Code tests

`./run_code_tests.sh` checks the parts that run on any computer: fitting song
names to the screen, the sound buffer, and turning 44.1 kHz sound into 48 kHz.

## The whole app, in the Dolphin emulator

`fake_spotify.py` stands in for Spotify's servers. It uses librespot's own
cipher, so the Wii's copy is checked against the original. `run_emulator.py`
starts it and the app three times, and fails if anything is missing:

1. **First start:** sign in with a code, play, pause, resume, lose the
   connection and get it back, seek, go to the next song, get refused that song,
   and close.
2. **Second start:** the same, using the sign-in saved on the SD card.
3. **A server that can't prove it's Spotify:** the app has to hang up before
   signing in.

It also listens to the recorded sound: the right notes on each side, no gaps,
and silence while paused.

```
python3 tests/fake_spotify.py setup               # once, before make TEST=1
make TEST=1                                       # builds test.dol, which only talks to it
sudo DOLPHIN=... MESA=... python3 tests/run_emulator.py /tmp/results
```

You need Python's cryptography and Pillow, ffmpeg, cargo, Xvfb, ImageMagick, and
Dolphin and Mesa from Nix. The workflow file shows how to get them. It needs
root for port 443. The test app closes itself after 28 seconds, and
`fake_spotify.py` can also be run by hand.

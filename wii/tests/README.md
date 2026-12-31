# Testing without a Wii

`fake_spotify.py` stands in for Spotify's servers and plays out one session:
sign-in, a song, pause, resume, a dropped connection, a seek, the next song, and
a song that Spotify refuses. It uses librespot's own cipher, so the Wii's copy is
checked against the original.

```
python3 tests/fake_spotify.py setup    # once
make TEST=1                            # builds test.dol, which only talks to it
sudo python3 tests/fake_spotify.py     # then start test.dol in Dolphin
```

Run `setup` before `make TEST=1`, because the test app has the test certificate
built in. The app closes itself after 28 seconds. Nothing in the output should
say WRONG, BAD or TIMED OUT.

With `bad-signature` added, the server can't prove it's Spotify, and the app has
to hang up before it signs in.

"""Runs the test app in the Dolphin emulator against fake_spotify.py, and fails
if anything goes wrong.

    python3 run_emulator.py RESULTS_FOLDER

Each run's logs, recorded sound and picture of the screen go in the results
folder. Needs Dolphin, Mesa, Xvfb and ImageMagick: see README.md. DOLPHIN and
MESA say where the first two are.
"""
import array, os, re, shutil, subprocess, sys, tempfile, time, wave
from pathlib import Path
from fake_spotify import SONGS, base62

HERE = Path(__file__).resolve().parent
APP = HERE.parent / 'test.dol'
DOLPHIN, MESA = (Path(os.environ.get(name, f'/tmp/{name.lower()}')) for name in ('DOLPHIN', 'MESA'))
GOOD_SONG, REFUSED_SONG = ('song=spotify:track:' + base62(gid) for gid in SONGS)

SIGN_IN = ['code asked', 'token asked right code', 'token asked right code', 'sign-in new']
SESSION = [
    'pong', 'access token puzzle solved', 'control connected right token', 'state active=0 playing=0',
    'command play', 'command answered True', f'state active=1 playing=1 .*{GOOD_SONG}',
    'command pause', 'command answered True', 'state active=1 playing=0',
    'command resume', 'command answered True', 'state active=1 playing=1',
    'dropping the main connection', 'sign-in saved',
    'command seek_to', 'command answered True', f'state active=1 playing=1 at=36\\d\\d\\d {GOOD_SONG}',
    f'state active=1 playing=0 .*{REFUSED_SONG}',
    'state active=0 playing=0', 'main connection closed', 'DONE']
# Asked for at about the same time as a state is sent, so in no fixed order with it
KEYS = ['key asked Tést Song', 'key asked Refused Song']
TROUBLE = re.compile('WRONG|BAD|TIMED OUT|clock=False|Traceback|answered False')

DOLPHIN_INI = """[Analytics]
PermissionAsked = True
Enabled = False
[Core]
GFXBackend = Software Renderer
WiiSDCard = True
WiiSDCardAllowWrites = True
CPUThread = True
[DSP]
Backend = No Audio Output
DumpAudio = True
DumpAudioSilent = True
DSPThread = False
[Interface]
ConfirmStop = False
UsePanicHandlers = False
"""
LOGGER_INI = """[Options]
WriteToFile = True
Verbosity = 4
[Logs]
BOOT = True
CORE = True
IOS_NET = True
MASTER = True
OSREPORT = True
"""


def run(name, results, home, display, last_line, args=(), limit=75):
    """Starts the server and the app, and returns the server's lines."""
    out = results / name
    shutil.rmtree(out, ignore_errors=True)
    out.mkdir(parents=True)
    for folder in ('Logs', 'Dump'):
        shutil.rmtree(home / folder, ignore_errors=True)
    (home / 'Config').mkdir(parents=True, exist_ok=True)
    (home / 'Config/Dolphin.ini').write_text(DOLPHIN_INI)
    (home / 'Config/Logger.ini').write_text(LOGGER_INI)
    env = dict(os.environ, DISPLAY=display, QT_QPA_PLATFORM='xcb', LIBGL_ALWAYS_SOFTWARE='1',
               LD_LIBRARY_PATH=f'{MESA}/lib', LIBGL_DRIVERS_PATH=f'{MESA}/lib/dri',
               __EGL_VENDOR_LIBRARY_FILENAMES=str(next(MESA.glob('share/glvnd/egl_vendor.d/*mesa*.json'))))
    server_log = out / 'server.txt'
    read = lambda: server_log.read_text() if server_log.exists() else ''
    with open(server_log, 'w') as log, open(out / 'dolphin.txt', 'w') as dolphin_log:
        server = subprocess.Popen([sys.executable, HERE / 'fake_spotify.py', *args], stdout=log, stderr=log)
        time.sleep(1)
        dolphin = subprocess.Popen([DOLPHIN / 'bin/dolphin-emu', '-u', home, '-b', '-e', APP],
                                   env=env, stdout=dolphin_log, stderr=dolphin_log)
        pictured, end = False, time.time() + limit
        try:
            while time.time() < end and last_line not in read() and server.poll() is None:
                time.sleep(0.5)
                if not pictured and 'command pause' in read():
                    subprocess.run(['import', '-window', 'root', out / 'screen.png'],
                                   env=dict(os.environ, DISPLAY=display), check=True)
                    pictured = True
            time.sleep(2)
        finally:
            for process in (dolphin, server):
                process.terminate()
                try: process.wait(5)
                except subprocess.TimeoutExpired: process.kill(); process.wait()
    app_log = home / 'Logs/dolphin.log'
    if app_log.exists():
        lines = re.findall(r'OSREPORT[^:]*: (.*\S)', app_log.read_text(errors='replace'))
        (out / 'app.txt').write_text('\n'.join(lines) + '\n')
    sounds = sorted(home.glob('Dump/Audio/*dspdump*.wav'), key=lambda p: p.stat().st_size)
    if sounds:
        shutil.copy(sounds[-1], out / 'sound.wav')
    return read().splitlines()


def missing(lines, expected):
    """The first expected line that didn't come after the ones before it, if any."""
    rest = iter(lines)
    for want in expected:
        if not any(re.search(want, line) for line in rest):
            return want


def stays_paused(lines):
    text = '\n'.join(lines)
    between = re.search('command pause(.*?)command resume', text, re.S)
    return bool(between) and 'playing=1' not in between[1].partition('playing=0')[2]


def frequency(samples, rate):
    return sum(a <= 0 < b for a, b in zip(samples, samples[1:])) * rate / len(samples)


def sound_problems(path):
    """The song is 440 Hz on the left and 660 Hz on the right. It plays for 5
    seconds, pauses for 2, plays for 5 through a dropped connection, then plays
    its last 4 seconds."""
    if not path.exists():
        return ['no sound was recorded']
    with wave.open(str(path)) as file:
        rate = file.getframerate()
        data = array.array('h', file.readframes(file.getnframes()))
    right, left = data[0::2], data[1::2]   # Dolphin's order
    stretches, start, last = [], None, None
    gaps = 0
    for i, sample in enumerate(left):
        if abs(sample) < 3: continue
        if last is None or i - last > rate // 5:
            if start is not None: stretches.append((start, last))
            start = i
        elif i - last > 12:
            gaps += 1
        last = i
    if start is not None: stretches.append((start, last))
    stretches = [(a, b) for a, b in stretches if b - a > rate // 2]
    print('  sound heard at', ', '.join(f'{a / rate:.1f}-{b / rate:.1f} s' for a, b in stretches) or 'no point')
    problems = []
    if gaps > 1:   # jumping to another part of the song can leave one
        problems.append(f'{gaps} gaps in the sound')
    if len(stretches) < 2:
        problems.append("the pause can't be heard")
    if sum(b - a for a, b in stretches) < 11 * rate:
        problems.append('less than 11 seconds of music')
    for a, b in stretches:
        for side, samples, want in (('left', left, 440), ('right', right, 660)):
            got = frequency(samples[a + rate // 4:b - rate // 4], rate)
            if abs(got - want) > 5:
                problems.append(f'{side} speaker plays {got:.0f} Hz, not {want}')
    return problems


def main():
    results = Path(sys.argv[1]).resolve()
    read_end, write_end = os.pipe()
    screen = subprocess.Popen(['Xvfb', '-displayfd', str(write_end), '-screen', '0', '1024x768x24'],
                              pass_fds=[write_end], stderr=subprocess.DEVNULL)
    os.close(write_end)
    display = ':' + os.read(read_end, 16).decode().strip()
    failed = False
    try:
        with tempfile.TemporaryDirectory() as temporary:
            # The second run finds the first one's sign-in on the SD card.
            wii, other_wii = Path(temporary, 'wii'), Path(temporary, 'other-wii')
            for name, title, home, expected, args, last_line in (
                    ('first-start', 'First start: sign in with a code, then play', wii, SIGN_IN + SESSION, (), 'DONE'),
                    ('second-start', 'Second start: still signed in, then play', wii, ['sign-in saved'] + SESSION, (), 'DONE'),
                    ('fake-server', "A server that can't prove it's Spotify", other_wii,
                     ['app hung up before signing in'], ('bad-signature',), 'app hung up')):
                print(title, flush=True)
                lines = run(name, results, home, display, last_line, args)
                problems = [line for line in lines if TROUBLE.search(line)]
                for lost in (missing(lines, expected), name != 'fake-server' and missing(lines, KEYS)):
                    if lost: problems.append(f'never happened, or in the wrong order: {lost}')
                if name == 'fake-server':
                    problems += [line for line in lines if re.search(r's sign-in ', line)]
                else:
                    if not stays_paused(lines): problems.append("didn't stay paused")
                    problems += sound_problems(results / name / 'sound.wav')
                if name == 'second-start' and any('code asked' in line for line in lines):
                    problems.append('asked for a new code')
                print('  FAILED' if problems else '  passed', flush=True)
                for problem in problems: print('   -', problem)
                if problems:
                    failed = True
                    for log in ('server.txt', 'app.txt'):
                        path = results / name / log
                        print(f'--- {log}\n{path.read_text() if path.exists() else "(missing)"}', flush=True)
    finally:
        screen.terminate()
    sys.exit(failed)


if __name__ == '__main__':
    main()

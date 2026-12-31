"""A stand-in for Spotify's servers, to test the Wii app in an emulator.

    python3 fake_spotify.py setup   makes the test certificate, keys and song
    python3 fake_spotify.py         serves one scripted session, then reports

Needs root (ports 443 and 4070), ffmpeg, cargo and Python's cryptography and
Pillow. See README.md in this folder.
"""
import base64, ctypes, datetime, hashlib, hmac, http.server, io, json, os, re
import socket, ssl, struct, subprocess, sys, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, 'out')
SONG_KEY = bytes(range(16))
IV = bytes.fromhex('72e067fbddcbcf77ebe8bc643f630d93')
PRIME = int('ffffffffffffffffc90fdaa22168c234c4c6628b80dc1cd129024e088a67cc74020bbea63b139b22'
            '514a08798e3404ddef9519b3cd3a431b302b0a6df25f14374fe1356d6d51c245e485b576625e7ec6'
            'f44c42e9a63a3620ffffffffffffffff', 16)
PAIR_CODE, PAIR_SECRET, PAIR_TOKEN = 'TEST42', 'secret/42', 'pair-token'
SAVED, ACCESS = b'saved-sign-in', 'access-token'
SONGS = {bytes([1] * 16): ('Tést Song Ⅱ with a rather long name to wrap', bytes([11] * 20), 40000),
         bytes([2] * 16): ('Refused Song', bytes([22] * 20), 30000)}


# ---- setup

def setup():
    from cryptography import x509
    from cryptography.hazmat.primitives import hashes, serialization as s
    from cryptography.hazmat.primitives.asymmetric import rsa
    from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
    os.makedirs(OUT, exist_ok=True)
    key = rsa.generate_private_key(65537, 2048)
    name = x509.Name([x509.NameAttribute(x509.NameOID.COMMON_NAME, 'Spwiitify test')])
    now = datetime.datetime.now(datetime.timezone.utc)
    hosts = ['*.spotify.com', '*.scdn.co']
    cert = (x509.CertificateBuilder().subject_name(name).issuer_name(name)
            .public_key(key.public_key()).serial_number(1)
            .not_valid_before(now - datetime.timedelta(2)).not_valid_after(now + datetime.timedelta(365))
            .add_extension(x509.BasicConstraints(True, None), True)
            .add_extension(x509.SubjectAlternativeName([x509.DNSName(h) for h in hosts]), False)
            .sign(key, hashes.SHA256()))
    pem = cert.public_bytes(s.Encoding.PEM)
    open(f'{OUT}/cert.pem', 'wb').write(pem)
    open(f'{OUT}/key.pem', 'wb').write(key.private_bytes(
        s.Encoding.PEM, s.PrivateFormat.TraditionalOpenSSL, s.NoEncryption()))
    c_bytes = lambda data: ','.join(map(str, data))
    open(f'{OUT}/test_server.h', 'w').write(
        f'static const unsigned char TEST_CERT[] = {{{c_bytes(pem)},0}};\n'
        f'static const unsigned char TEST_SERVER_KEY[256] = {{'
        f'{c_bytes(key.public_key().public_numbers().n.to_bytes(256, "big"))}}};\n')
    # 40 seconds: 440 Hz on the left, 660 Hz on the right
    ogg = subprocess.run(['ffmpeg', '-v', 'error', '-f', 'lavfi', '-i', 'sine=440:d=40:r=44100', '-f', 'lavfi',
                          '-i', 'sine=660:d=40:r=44100', '-filter_complex', 'amerge', '-c:a', 'libvorbis',
                          '-b:a', '160k', '-f', 'ogg', '-'], check=True, capture_output=True).stdout
    # Spotify puts a page of its own first
    first = b'OggS\0\x06' + bytes(20) + b'\x01\x81' + bytes(129)
    enc = Cipher(algorithms.AES(SONG_KEY), modes.CTR(IV)).encryptor()
    open(f'{OUT}/song', 'wb').write(enc.update(first + ogg))
    subprocess.run(['cargo', 'build', '-q', '--release', '--target-dir', f'{OUT}/cargo'],
                   cwd=f'{HERE}/shannon', check=True)


# ---- small protobuf and packet helpers

def varint(n):
    n &= (1 << 64) - 1
    out = b''
    while n > 127:
        out += bytes([n & 127 | 128]); n >>= 7
    return out + bytes([n])

def field(number, value):
    if isinstance(value, int):
        return varint(number << 3) + varint(value)
    value = value.encode() if isinstance(value, str) else value
    return varint(number << 3 | 2) + varint(len(value)) + value

def parse(data):
    """{field number: [values]}"""
    out, i = {}, 0
    def read():
        nonlocal i
        n = shift = 0
        while True:
            b = data[i]; i += 1
            n |= (b & 127) << shift; shift += 7
            if b < 128: return n
    while i < len(data):
        tag = read()
        if tag & 7 == 0: value = read()
        elif tag & 7 == 2: size = read(); value = data[i:i + size]; i += size
        elif tag & 7 == 1: value = data[i:i + 8]; i += 8
        else: value = data[i:i + 4]; i += 4
        out.setdefault(tag >> 3, []).append(value)
    return out

def dig(data, *path):
    for number in path:
        data = parse(data)[number][0]
    return data

def take(sock, n):
    out = b''
    while len(out) < n:
        part = sock.recv(n - len(out))
        if not part: raise ConnectionError
        out += part
    return out


# ---- what happened

events, lock = [], threading.Condition()

def note(name, detail=''):
    with lock:
        events.append((name, detail)); lock.notify_all()
        print(f'{time.time() - began:5.1f}s {name} {detail}', flush=True)

def wait(name, count=1, seconds=20):
    with lock:
        ok = lock.wait_for(lambda: sum(e[0] == name for e in events) >= count, seconds)
    if not ok: note('TIMED OUT', f'waiting for {name}')
    return ok


# ---- the access point: sign-in, song details and song keys

class AccessPoint:
    def __init__(self, sock):
        self.sock, self.sent, self.received, self.lock = sock, 0, 0, threading.Lock()

    def packet(self, command, payload):
        with self.lock:
            data = ctypes.create_string_buffer(bytes([command]) + struct.pack('>H', len(payload)) + payload)
            mac = ctypes.create_string_buffer(4)
            shannon(self.send_key, self.sent, data, len(payload) + 3, 3, False, mac)
            self.sent += 1
            self.sock.sendall(data.raw[:-1] + mac.raw)

    def receive(self):
        head = ctypes.create_string_buffer(take(self.sock, 3), 3)
        mac = ctypes.create_string_buffer(4)
        coded = head.raw
        shannon(self.recv_key, self.received, head, 3, 3, True, mac)
        size = struct.unpack('>H', head.raw[1:])[0]
        rest = take(self.sock, size + 4)
        data = ctypes.create_string_buffer(coded + rest[:size], size + 3)
        shannon(self.recv_key, self.received, data, size + 3, 3, True, mac)
        self.received += 1
        if mac.raw != rest[size:]: note('BAD MAC')
        return data.raw[0], data.raw[3:]

    def run(self):
        from cryptography.hazmat.primitives import hashes, serialization
        from cryptography.hazmat.primitives.asymmetric import padding
        head = take(self.sock, 6)
        hello = head + take(self.sock, struct.unpack('>I', head[2:])[0] - 6)
        theirs = int.from_bytes(dig(hello[6:], 50, 10, 10), 'big')
        secret = int.from_bytes(os.urandom(90), 'big')
        ours = pow(2, secret, PRIME).to_bytes(96, 'big')
        private = serialization.load_pem_private_key(open(f'{OUT}/key.pem', 'rb').read(), None)
        signature = private.sign(ours, padding.PKCS1v15(), hashes.SHA1())
        if BAD_SIGNATURE: signature = bytes(256)
        answer = field(10, field(10, field(10, field(10, ours) + field(20, 0) + field(30, signature)))
                       + field(50, os.urandom(16)))
        answer = struct.pack('>I', len(answer) + 4) + answer
        self.sock.sendall(answer)
        shared = pow(theirs, secret, PRIME).to_bytes(96, 'big')
        keys = b''.join(hmac.digest(shared, hello + answer + bytes([i]), 'sha1') for i in range(1, 6))
        self.recv_key, self.send_key = keys[20:52], keys[52:84]
        try:
            reply = take(self.sock, struct.unpack('>I', take(self.sock, 4))[0] - 4)
        except ConnectionError:
            note('app hung up before signing in'); return
        if dig(reply, 10, 10, 10) != hmac.digest(keys[:20], hello + answer, 'sha1'): note('BAD HANDSHAKE')

        command, payload = self.receive()
        login = parse(dig(payload, 10))
        kind, secret = login[20][0], login[30][0]
        good = (kind, secret) in [(3, PAIR_TOKEN.encode()), (1, SAVED)]
        note('sign-in', {3: 'new', 1: 'saved'}.get(kind) if good else 'WRONG')
        self.packet(0xAC, field(10, 'tester') + field(30, 1) + field(40, SAVED))
        self.packet(0x1B, b'US')
        self.packet(0x04, b'ping')
        while True:
            command, payload = self.receive()
            if command == 0x49: note('pong')
            elif command == 0xB2: self.mercury(payload)
            elif command == 0x0C: self.key(payload)

    def mercury(self, payload):
        head = parse(payload[11:11 + struct.unpack('>H', payload[9:11])[0]])
        address, method = head[1][0].decode(), head[3][0]
        if method != b'GET': return
        found = re.fullmatch('hm://metadata/3/track/(.*)', address)
        song = SONGS.get(bytes.fromhex(found[1])) if found else None
        if song:
            title, file, length = song
            body = (field(1, bytes.fromhex(found[1])) + field(2, title)
                    + field(3, field(17, field(1, field(1, bytes([9] * 20)) + field(2, 0))))
                    + field(4, field(2, 'Tester')) + field(7, length * 2)
                    + field(12, field(1, file) + field(2, 1)))
            parts = [field(1, address) + field(4, 200), body]
        else:
            parts = [field(1, address) + field(4, 404)]
        self.packet(0xB2, payload[:7] + struct.pack('>H', len(parts))
                    + b''.join(struct.pack('>H', len(p)) + p for p in parts))

    def key(self, payload):
        file, song, number = payload[:20], payload[20:36], payload[36:40]
        title, right, _ = SONGS[song]
        note('key asked', title if right == file and payload[40:] == b'\0\0' else 'WRONG')
        if title == 'Refused Song': self.packet(0x0E, number + b'\0\x01')
        else: self.packet(0x0D, number + SONG_KEY)


# ---- web servers

class Web(http.server.BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'
    def log_message(self, *_): pass

    def answer(self, body, status=200, **headers):
        self.send_response(status)
        for name, value in headers.items(): self.send_header(name.replace('_', '-'), value)
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def body(self): return self.rfile.read(int(self.headers.get('Content-Length', 0)))

    def do_POST(self):
        body = self.body()
        if self.path == '/oauth2/device/authorize':
            note('code asked')
            self.answer(json.dumps(dict(device_code=PAIR_SECRET, user_code=PAIR_CODE, interval=2,
                                        verification_uri='https://spotify.com/pair', expires_in=300)).encode())
        elif self.path == '/api/token':
            tries = sum(e[0] == 'token asked' for e in events)
            note('token asked', 'right code' if b'secret%2F42' in body else 'WRONG CODE')
            self.answer(b'{"error":"authorization_pending"}', 400) if tries < 1 else \
                self.answer(json.dumps(dict(access_token=PAIR_TOKEN)).encode())
        elif self.path == '/v3/login':
            ask = parse(body)
            assert dig(ask[100][0], 2) == SAVED
            if 3 not in ask:   # first set the small puzzle Spotify sets
                self.answer(field(3, field(1, field(1, field(1, 6) + field(2, b'prefix')))) + field(5, b'context'))
                return
            answer = dig(ask[3][0], 1, 1, 1)
            number = int.from_bytes(hashlib.sha1(b'prefix' + answer).digest()[12:], 'big')
            note('access token', 'puzzle solved' if number % 64 == 0 else 'WRONG ANSWER')
            self.answer(field(1, field(1, 'tester') + field(2, ACCESS)))

    def do_PUT(self):
        state = parse(self.body())
        player = parse(dig(state[2][0], 2))
        ok = self.headers['Authorization'] == f'Bearer {ACCESS}' and self.headers['X-Spotify-Connection-Id'] == 'conn'
        if not self.path.endswith('/helo'):
            note('state', f"{'' if ok else 'WRONG '}active={state.get(4, [0])[0]} playing={player.get(12, [0])[0]} at={player.get(10, [0])[0]}"
                 f" song={dig(player[7][0], 1).decode() if 7 in player else ''}"
                 f" clock={abs(state[12][0] / 1000 - time.time()) < 30}")
        self.answer(b'')

    def do_GET(self):
        if self.path.startswith('/?type='):
            kind = self.path[7:]
            host = {'accesspoint': 'ap-gew4.spotify.com:4070', 'spclient': 'gew4-spclient.spotify.com:443'}[kind]
            self.answer(json.dumps({kind: [host]}, separators=(',', ':')).encode())
        elif self.path.startswith('/storage-resolve/'):
            self.answer(field(1, 0) + field(2, 'https://audio.scdn.co/song'))
        elif self.path == '/song':
            data = open(f'{OUT}/song', 'rb').read()
            a, b = map(int, re.match(r'bytes=(\d+)-(\d+)', self.headers['Range']).groups())
            part = data[a:b + 1]
            self.answer(part, 206, Content_Range=f'bytes {a}-{a + len(part) - 1}/{len(data)}')
        elif self.path.startswith('/image/'):
            from PIL import Image
            picture, out = Image.new('RGB', (300, 300), (30, 120, 220)), io.BytesIO()
            picture.paste((240, 160, 20), (0, 0, 150, 150))
            picture.save(out, 'JPEG'); note('cover asked')
            self.answer(out.getvalue())
        elif self.headers.get('Upgrade'):
            self.dealer()

    def dealer(self):
        global dealer
        accept = hashlib.sha1((self.headers['Sec-WebSocket-Key'] + '258EAFA5-E914-47DA-95CA-C5AB0DC85B11').encode())
        self.wfile.write(b'HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n'
                         b'Sec-WebSocket-Accept: ' + base64.b64encode(accept.digest()) + b'\r\n\r\n')
        dealer = self
        note('control connected', 'right token' if self.path.endswith('=' + ACCESS) else 'WRONG TOKEN')
        self.say({'headers': {'Spotify-Connection-Id': 'conn'}, 'type': 'message', 'uri': 'hm://pusher/v1/connections/x'})
        while True:
            head = self.rfile.read(2)
            if len(head) < 2: break
            size = head[1] & 127
            if size == 126: size = struct.unpack('>H', self.rfile.read(2))[0]
            mask = self.rfile.read(4)
            text = bytes(c ^ mask[i % 4] for i, c in enumerate(self.rfile.read(size)))
            if b'"reply"' in text: note('command answered', json.loads(text)['payload']['success'])
        self.close_connection = True

    def say(self, message):
        text = json.dumps(message, separators=(',', ':')).encode()
        self.wfile.write(b'\x81' + (bytes([len(text)]) if len(text) < 126 else b'\x7e' + struct.pack('>H', len(text))) + text)
        self.wfile.flush()

def command(endpoint, **more):
    note('command', endpoint)
    dealer.say({'type': 'request', 'key': 'k', 'message_ident': 'hm://connect-state/v1/player/command',
                'payload': {'message_id': 1, 'command': {'endpoint': endpoint, **more}}})


# ---- the session

def base62(gid):
    digits, n, out = '0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ', int.from_bytes(gid, 'big'), ''
    for _ in range(22): n, r = divmod(n, 62); out = digits[r] + out
    return out

def session():
    if not wait('state', seconds=60): return
    time.sleep(1)
    command('play', context={'uri': 'spotify:playlist:test', 'pages': [{'tracks': [
        {'uri': 'spotify:track:' + base62(g), 'uid': str(i)} for i, g in enumerate(SONGS)]}]}, options={})
    wait('key asked'); time.sleep(5)
    command('pause'); time.sleep(2)
    command('resume'); time.sleep(2)
    note('dropping the main connection'); access_points[-1].sock.shutdown(socket.SHUT_RDWR)
    wait('sign-in', 2); time.sleep(3)
    command('seek_to', value=36000)
    wait('key asked', 2)
    wait('main connection closed', 2)   # the test app closes itself after 28 seconds
    note('DONE')

def main():
    global shannon, began, access_points
    shannon = ctypes.CDLL(f'{OUT}/cargo/release/libshannon_c.so').shannon_run
    shannon.argtypes = [ctypes.c_char_p, ctypes.c_uint32, ctypes.c_char_p, ctypes.c_size_t,
                        ctypes.c_size_t, ctypes.c_bool, ctypes.c_char_p]
    began, access_points = time.time(), []
    tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    tls.load_cert_chain(f'{OUT}/cert.pem', f'{OUT}/key.pem')
    web = http.server.ThreadingHTTPServer(('127.0.0.1', 443), Web)
    web.daemon_threads = True
    web.socket = tls.wrap_socket(web.socket, server_side=True, do_handshake_on_connect=False)
    threading.Thread(target=web.serve_forever, daemon=True).start()
    door = socket.create_server(('127.0.0.1', 4070))
    def welcome():
        while True:
            ap = AccessPoint(door.accept()[0]); access_points.append(ap)
            def run(ap=ap):
                try: ap.run()
                except (ConnectionError, OSError): note('main connection closed')
            threading.Thread(target=run, daemon=True).start()
    threading.Thread(target=welcome, daemon=True).start()
    session()

BAD_SIGNATURE = 'bad-signature' in sys.argv
if __name__ == '__main__':
    setup() if 'setup' in sys.argv else main()

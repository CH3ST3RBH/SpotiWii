#include "ap.h"
#include "../http.h"
#include "shannon.h"

#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <cassert>
#include <algorithm>
#include <string>
#include <vector>

#include <mbedtls/rsa.h>
#include <mbedtls/sha1.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <unistd.h>
#include <cerrno>
#include <poll.h>
#include <fcntl.h>

#include <mbedtls/bignum.h>
#include <mbedtls/md.h>
#include <mbedtls/entropy.h>
#include <mbedtls/ctr_drbg.h>

#include <curl/curl.h>

namespace Connect {

// ── DH parameters — must match librespot exactly (96-byte / 768-bit prime) ────
static const uint8_t AP_DH_PRIME[96] = {
    0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xc9,0x0f,0xda,0xa2,0x21,0x68,0xc2,0x34,
    0xc4,0xc6,0x62,0x8b,0x80,0xdc,0x1c,0xd1,0x29,0x02,0x4e,0x08,0x8a,0x67,0xcc,0x74,
    0x02,0x0b,0xbe,0xa6,0x3b,0x13,0x9b,0x22,0x51,0x4a,0x08,0x79,0x8e,0x34,0x04,0xdd,
    0xef,0x95,0x19,0xb3,0xcd,0x3a,0x43,0x1b,0x30,0x2b,0x0a,0x6d,0xf2,0x5f,0x14,0x37,
    0x4f,0xe1,0x35,0x6d,0x6d,0x51,0xc2,0x45,0xe4,0x85,0xb5,0x76,0x62,0x5e,0x7e,0xc6,
    0xf4,0x4c,0x42,0xe9,0xa6,0x3a,0x36,0x20,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,
};
static const uint8_t AP_DH_GEN[1] = { 0x02 };

// ── Protobuf helpers ──────────────────────────────────────────────────────────

static void pb_vi(std::vector<uint8_t> &b, uint64_t v) {
    do {
        uint8_t byte = v & 0x7F;
        v >>= 7;
        if (v) byte |= 0x80;
        b.push_back(byte);
    } while (v);
}
static void pb_tag(std::vector<uint8_t> &b, uint32_t f, uint8_t w) {
    pb_vi(b, ((uint64_t)f << 3) | w);
}
static void pb_u32(std::vector<uint8_t> &b, uint32_t f, uint32_t v) {
    pb_tag(b, f, 0); pb_vi(b, v);
}
static void pb_u64(std::vector<uint8_t> &b, uint32_t f, uint64_t v) {
    pb_tag(b, f, 0); pb_vi(b, v);
}
static void pb_bytes(std::vector<uint8_t> &b, uint32_t f, const uint8_t *p, size_t n) {
    pb_tag(b, f, 2); pb_vi(b, n); b.insert(b.end(), p, p + n);
}
static void pb_str(std::vector<uint8_t> &b, uint32_t f, const std::string &s) {
    pb_bytes(b, f, reinterpret_cast<const uint8_t *>(s.data()), s.size());
}
static void pb_msg(std::vector<uint8_t> &b, uint32_t f, const std::vector<uint8_t> &m) {
    pb_bytes(b, f, m.data(), m.size());
}

// ── Protobuf reader ───────────────────────────────────────────────────────────

struct PRd {
    const uint8_t *p, *end;
    bool ok = true;

    bool vi(uint64_t &out) {
        out = 0; int sh = 0;
        while (p < end) {
            uint8_t b = *p++;
            out |= (uint64_t)(b & 0x7F) << sh; sh += 7;
            if (!(b & 0x80)) return true;
        }
        return ok = false;
    }
    bool next(uint32_t &field, uint8_t &wire) {
        if (p >= end) return false;
        uint64_t v; if (!vi(v)) return false;
        field = (uint32_t)(v >> 3); wire = v & 7; return true;
    }
    bool skip(uint8_t w) {
        uint64_t n;
        switch (w) {
            case 0: return vi(n);
            case 1: if (p+8>end){ok=false;return false;} p+=8; return true;
            case 2: if (!vi(n)||p+n>end){ok=false;return false;} p+=n; return true;
            case 5: if (p+4>end){ok=false;return false;} p+=4; return true;
            default: return ok=false;
        }
    }
    bool enter(PRd &sub) {
        uint64_t n; if (!vi(n)||p+n>end) return ok=false;
        sub = {p, p+(size_t)n, true}; p += (size_t)n; return true;
    }
    bool read_bytes(std::vector<uint8_t> &out) {
        uint64_t n; if (!vi(n)||p+n>end) return ok=false;
        out.assign(p, p+(size_t)n); p += (size_t)n; return true;
    }
    bool read_str(std::string &out) {
        uint64_t n; if (!vi(n)||p+n>end) return ok=false;
        out.assign(reinterpret_cast<const char *>(p), (size_t)n);
        p += (size_t)n; return true;
    }
};

// ── HMAC-SHA1 helper ──────────────────────────────────────────────────────────

static void hmac_sha1(const uint8_t *key, size_t klen,
                      const std::initializer_list<std::pair<const uint8_t*,size_t>> &parts,
                      uint8_t out[20])
{
    const mbedtls_md_info_t *md = mbedtls_md_info_from_type(MBEDTLS_MD_SHA1);
    mbedtls_md_context_t ctx;
    mbedtls_md_init(&ctx);
    mbedtls_md_setup(&ctx, md, 1);
    mbedtls_md_hmac_starts(&ctx, key, klen);
    for (auto &[p, n] : parts)
        mbedtls_md_hmac_update(&ctx, p, n);
    mbedtls_md_hmac_finish(&ctx, out);
    mbedtls_md_free(&ctx);
}

// ── curl write callback (shared) ──────────────────────────────────────────────

static size_t curl_write_str(char *ptr, size_t sz, size_t n, void *ud) {
    static_cast<std::string *>(ud)->append(ptr, sz * n);
    return sz * n;
}

// ── AP constructor / destructor ───────────────────────────────────────────────

AP::AP() = default;

AP::~AP() { disconnect(); }

// ── resolve_ap ────────────────────────────────────────────────────────────────
// Fetches the AP address list from apresolve.spotify.com and returns the first
// entry.  Falls back to gue1-spclient.spotify.com:4070 on any failure.

bool AP::resolve_ap(std::vector<std::pair<std::string,uint16_t>> &aps) {
    aps = {
        {"ap-gue1.spotify.com", 4070},
        {"ap-gue1.spotify.com", 443},
        {"ap-gew4.spotify.com", 443},
        {"ap-gew4.spotify.com", 4070},
    };

    CURL *curl = curl_easy_init();
    if (!curl) return true;

    std::string body;
    curl_easy_setopt(curl, CURLOPT_URL, "https://apresolve.spotify.com/?type=accesspoint");
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_write_str);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 5L);
    http_secure(curl);
    CURLcode rc = http_perform(curl);
    curl_easy_cleanup(curl);

    if (rc != CURLE_OK) {
        log_line("ap: apresolve failed (%d), using fallback", rc);
        return true;
    }

    // Parse all entries from "accesspoint":[...]
    auto pos = body.find("\"accesspoint\"");
    if (pos == std::string::npos) return true;
    pos = body.find('[', pos);
    if (pos == std::string::npos) return true;
    auto arr_end = body.find(']', pos);
    if (arr_end == std::string::npos) return true;

    std::vector<std::pair<std::string,uint16_t>> parsed;
    while (pos < arr_end) {
        pos = body.find('"', pos);
        if (pos == std::string::npos || pos >= arr_end) break;
        ++pos;
        auto end = body.find('"', pos);
        if (end == std::string::npos || end > arr_end) break;
        std::string entry = body.substr(pos, end - pos);
        pos = end + 1;
        auto colon = entry.rfind(':');
        if (colon != std::string::npos) {
            std::string h = entry.substr(0, colon);
            uint16_t p = (uint16_t)std::stoul(entry.substr(colon + 1));
            parsed.push_back({h, p});
        }
    }

    if (!parsed.empty()) aps = std::move(parsed);
    return true;
}

// ── tcp_connect ───────────────────────────────────────────────────────────────

bool AP::tcp_connect(const std::string &h, uint16_t p) {
    if (p == 80) {
        log_line("ap: skipping %s:80 (transparent proxy risk)", h.c_str());
        return false;
    }
    // Use http:// so curl makes a plain TCP connection with no TLS.
    // Spotify's AP speaks its own binary protocol on all ports (443, 4070) —
    // NOT HTTP/TLS. curl is only used to connect.
    std::string url = std::string("http://") + h + ":" + std::to_string(p);
    CURL *curl = curl_easy_init();
    if (!curl) { log_line("ap: curl_easy_init failed"); return false; }

    curl_easy_setopt(curl, CURLOPT_URL,            url.c_str());
    curl_easy_setopt(curl, CURLOPT_CONNECT_ONLY,   1L);
    http_secure(curl);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);

    log_line("ap: trying %s:%u via curl (raw TCP)", h.c_str(), p);
    CURLcode rc = http_perform(curl);
    if (rc != CURLE_OK) {
        log_line("ap: curl TCP to %s:%u failed: %s (%d)",
                     h.c_str(), p, curl_easy_strerror(rc), (int)rc);
        curl_easy_cleanup(curl);
        return false;
    }
    curl_socket_t sock = CURL_SOCKET_BAD;
    curl_easy_getinfo(curl, CURLINFO_ACTIVESOCKET, &sock);
    fd_   = (int)sock;
    curl_ = curl;

    // Send small packets straight away.
    int one = 1;
    setsockopt(fd_, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    return true;
}

void AP::close_socket() {
    if (curl_) curl_easy_cleanup(curl_);  // closes the socket too
    curl_ = nullptr;
    fd_   = -1;
}

// ── send_raw / recv_exact ─────────────────────────────────────────────────────

// Waits up to a second at a time for the socket, so stop_ is noticed.
static void wait_for(int fd, short events) {
    struct pollfd pfd = { fd, events, 0 };
    poll(&pfd, 1, 1000);
}

bool AP::send_raw(const uint8_t *buf, size_t len) {
    uint32_t moved = now_ms();
    while (len > 0) {
        if (stop_.load() || fd_ < 0) return false;
        ssize_t n = ::send(fd_, buf, len, 0);
        if (n > 0) {
            buf += n; len -= (size_t)n; moved = now_ms();
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
            if (now_ms() - moved > 15000) return false;
            wait_for(fd_, POLLOUT);
        } else {
            log_line("ap: send failed errno=%d", errno);
            return false;
        }
    }
    return true;
}

bool AP::recv_exact(uint8_t *buf, size_t n) {
    // Spotify pings every two minutes, so three quiet minutes means it's gone.
    // Before sign-in is done, answers come within seconds.
    const int limit = connected_.load() ? 180 : 20;
    uint32_t moved = now_ms();
    while (n > 0) {
        if (stop_.load() || fd_ < 0) return false;
        ssize_t r = ::recv(fd_, buf, n, 0);
        if (r > 0) {
            buf += r; n -= (size_t)r; moved = now_ms();
        } else if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
            wait_for(fd_, POLLIN);
            if (now_ms() - moved > (uint32_t)limit * 1000) {
                log_line("ap: no answer for %d seconds", limit);
                return false;
            }
        } else {
            log_line("ap: connection closed (%d)", r < 0 ? errno : 0);
            return false;
        }
    }
    return true;
}

// ── Handshake plain-packet helpers ────────────────────────────────────────────

bool AP::send_plain(const std::vector<uint8_t> &msg) {
    uint32_t total = (uint32_t)(msg.size() + 4);
    uint8_t hdr[4] = { (uint8_t)(total>>24),(uint8_t)(total>>16),
                       (uint8_t)(total>>8), (uint8_t)total };
    return send_raw(hdr, 4) && send_raw(msg.data(), msg.size());
}

bool AP::recv_plain(std::vector<uint8_t> &msg, std::vector<uint8_t> &raw) {
    // APResponseMessage wire format: [u32 BE total][proto]  (total = 4 + proto_len)
    uint8_t hdr[4];
    if (!recv_exact(hdr, 4)) {
        log_line("ap: recv_plain: failed to read 4-byte header");
        return false;
    }
    uint32_t total = ((uint32_t)hdr[0]<<24)|((uint32_t)hdr[1]<<16)|
                     ((uint32_t)hdr[2]<<8)|(uint32_t)hdr[3];
    if (total < 4 || total > 65536) {
        log_line("ap: recv_plain: bad total=%u (hdr=%02X%02X%02X%02X)",
                     total, hdr[0], hdr[1], hdr[2], hdr[3]);
        return false;
    }
    msg.resize(total - 4);
    if (!msg.empty() && !recv_exact(msg.data(), msg.size())) {
        log_line("ap: recv_plain: failed to read proto body");
        return false;
    }
    raw.insert(raw.end(), hdr, hdr + 4);
    raw.insert(raw.end(), msg.begin(), msg.end());
    return true;
}

// (no custom exp_mod needed — the Spotify prime is odd so mbedtls_mpi_exp_mod works)


// ── do_handshake ──────────────────────────────────────────────────────────────

// Spotify's public key, from librespot. Without this check, anyone on the network
// could pose as Spotify and collect the sign-in.
static const uint8_t SERVER_KEY[256] = {
    0xac, 0xe0, 0x46, 0x0b, 0xff, 0xc2, 0x30, 0xaf, 0xf4, 0x6b, 0xfe, 0xc3, 0xbf, 0xbf, 0x86, 0x3d,
    0xa1, 0x91, 0xc6, 0xcc, 0x33, 0x6c, 0x93, 0xa1, 0x4f, 0xb3, 0xb0, 0x16, 0x12, 0xac, 0xac, 0x6a,
    0xf1, 0x80, 0xe7, 0xf6, 0x14, 0xd9, 0x42, 0x9d, 0xbe, 0x2e, 0x34, 0x66, 0x43, 0xe3, 0x62, 0xd2,
    0x32, 0x7a, 0x1a, 0x0d, 0x92, 0x3b, 0xae, 0xdd, 0x14, 0x02, 0xb1, 0x81, 0x55, 0x05, 0x61, 0x04,
    0xd5, 0x2c, 0x96, 0xa4, 0x4c, 0x1e, 0xcc, 0x02, 0x4a, 0xd4, 0xb2, 0x0c, 0x00, 0x1f, 0x17, 0xed,
    0xc2, 0x2f, 0xc4, 0x35, 0x21, 0xc8, 0xf0, 0xcb, 0xae, 0xd2, 0xad, 0xd7, 0x2b, 0x0f, 0x9d, 0xb3,
    0xc5, 0x32, 0x1a, 0x2a, 0xfe, 0x59, 0xf3, 0x5a, 0x0d, 0xac, 0x68, 0xf1, 0xfa, 0x62, 0x1e, 0xfb,
    0x2c, 0x8d, 0x0c, 0xb7, 0x39, 0x2d, 0x92, 0x47, 0xe3, 0xd7, 0x35, 0x1a, 0x6d, 0xbd, 0x24, 0xc2,
    0xae, 0x25, 0x5b, 0x88, 0xff, 0xab, 0x73, 0x29, 0x8a, 0x0b, 0xcc, 0xcd, 0x0c, 0x58, 0x67, 0x31,
    0x89, 0xe8, 0xbd, 0x34, 0x80, 0x78, 0x4a, 0x5f, 0xc9, 0x6b, 0x89, 0x9d, 0x95, 0x6b, 0xfc, 0x86,
    0xd7, 0x4f, 0x33, 0xa6, 0x78, 0x17, 0x96, 0xc9, 0xc3, 0x2d, 0x0d, 0x32, 0xa5, 0xab, 0xcd, 0x05,
    0x27, 0xe2, 0xf7, 0x10, 0xa3, 0x96, 0x13, 0xc4, 0x2f, 0x99, 0xc0, 0x27, 0xbf, 0xed, 0x04, 0x9c,
    0x3c, 0x27, 0x58, 0x04, 0xb6, 0xb2, 0x19, 0xf9, 0xc1, 0x2f, 0x02, 0xe9, 0x48, 0x63, 0xec, 0xa1,
    0xb6, 0x42, 0xa0, 0x9d, 0x48, 0x25, 0xf8, 0xb3, 0x9d, 0xd0, 0xe8, 0x6a, 0xf9, 0x48, 0x4d, 0xa1,
    0xc2, 0xba, 0x86, 0x30, 0x42, 0xea, 0x9d, 0xb3, 0x08, 0x6c, 0x19, 0x0e, 0x48, 0xb3, 0x9d, 0x66,
    0xeb, 0x00, 0x06, 0xa2, 0x5a, 0xee, 0xa1, 0x1b, 0x13, 0x87, 0x3c, 0xd7, 0x19, 0xe6, 0x55, 0xbd,
};

#ifdef SPWIITIFY_TEST
#include "test_server.h"
#define SERVER_KEY TEST_SERVER_KEY
#endif

static bool signed_by_spotify(const std::vector<uint8_t> &pub, const std::vector<uint8_t> &sig) {
    if (sig.size() != sizeof(SERVER_KEY)) return false;
    static const uint8_t exponent[3] = { 1, 0, 1 };
    uint8_t hash[20];
    mbedtls_sha1_ret(pub.data(), pub.size(), hash);
    mbedtls_rsa_context rsa;
    mbedtls_rsa_init(&rsa, MBEDTLS_RSA_PKCS_V15, 0);
    bool ok = mbedtls_rsa_import_raw(&rsa, SERVER_KEY, sizeof(SERVER_KEY), nullptr, 0,
                                     nullptr, 0, nullptr, 0, exponent, 3) == 0
           && mbedtls_rsa_complete(&rsa) == 0
           && mbedtls_rsa_pkcs1_verify(&rsa, nullptr, nullptr, MBEDTLS_RSA_PUBLIC,
                                       MBEDTLS_MD_SHA1, 20, hash, sig.data()) == 0;
    mbedtls_rsa_free(&rsa);
    return ok;
}

bool AP::do_handshake() {
    send_seq_ = recv_seq_ = 0;
    // ── DH key pair ──────────────────────────────────────────────────────────
    log_line("ap: handshake: generating DH key...");
    auto *entropy  = new mbedtls_entropy_context;
    auto *ctr_drbg = new mbedtls_ctr_drbg_context;
    mbedtls_entropy_init(entropy);
    mbedtls_ctr_drbg_init(ctr_drbg);
    mbedtls_ctr_drbg_seed(ctr_drbg, mbedtls_entropy_func, entropy,
                          reinterpret_cast<const uint8_t *>("ap"), 2);

    mbedtls_mpi P_mpi, G_mpi, X_mpi, GX_mpi;
    mbedtls_mpi_init(&P_mpi); mbedtls_mpi_init(&G_mpi);
    mbedtls_mpi_init(&X_mpi); mbedtls_mpi_init(&GX_mpi);
    mbedtls_mpi_read_binary(&P_mpi, AP_DH_PRIME, sizeof(AP_DH_PRIME));
    mbedtls_mpi_read_binary(&G_mpi, AP_DH_GEN,   sizeof(AP_DH_GEN));

    // 95 random bytes → private key always < 96-byte prime (leading byte 0xFF)
    mbedtls_mpi_fill_random(&X_mpi, 95, mbedtls_ctr_drbg_random, ctr_drbg);

    int mpi_ret = mbedtls_mpi_exp_mod(&GX_mpi, &G_mpi, &X_mpi, &P_mpi, nullptr);
    mbedtls_mpi_free(&G_mpi);

    // Always write exactly sizeof(AP_DH_PRIME) bytes — mbedtls zero-pads on the
    // left if the result happens to have a leading zero byte.
    static constexpr size_t DH_KEY_SIZE = sizeof(AP_DH_PRIME);
    std::vector<uint8_t> our_pub(DH_KEY_SIZE, 0);
    if (mpi_ret == 0)
        mpi_ret = mbedtls_mpi_write_binary(&GX_mpi, our_pub.data(), DH_KEY_SIZE);
    mbedtls_mpi_free(&GX_mpi);

    if (mpi_ret != 0) {
        log_line("ap: handshake: DH keygen failed (-0x%04X)", -mpi_ret);
        mbedtls_mpi_free(&P_mpi); mbedtls_mpi_free(&X_mpi);
        mbedtls_ctr_drbg_free(ctr_drbg); mbedtls_entropy_free(entropy);
        delete ctr_drbg; delete entropy;
        return false;
    }

    // 16-byte client nonce
    uint8_t client_nonce[16];
    mbedtls_ctr_drbg_random(ctr_drbg, client_nonce, 16);

    mbedtls_ctr_drbg_free(ctr_drbg);
    mbedtls_entropy_free(entropy);
    delete ctr_drbg; delete entropy;

    // ── Build ClientHello ─────────────────────────────────────────────────────
    std::vector<uint8_t> build_info;
    pb_u32(build_info, 10, 0);          // product = PRODUCT_CLIENT
    pb_u32(build_info, 20, 0);          // product_flags = PRODUCT_FLAG_NONE
    pb_u32(build_info, 30, 8);          // platform = PLATFORM_LINUX_X86_64
    pb_u64(build_info, 40, 124200290);  // version

    // LoginCryptoDiffieHellmanHello { gc=our_pub, server_keys_known=1 }
    std::vector<uint8_t> dh_hello;
    pb_bytes(dh_hello, 10, our_pub.data(), our_pub.size());
    pb_u32(dh_hello,  20, 1);

    // LoginCryptoHelloUnion { diffie_hellman=dh_hello }
    std::vector<uint8_t> crypto_hello;
    pb_msg(crypto_hello, 10, dh_hello);

    // ClientHello — field numbers from keyexchange.proto:
    //   10=build_info, 30=cryptosuites_supported, 50=login_crypto_hello,
    //   60=client_nonce, 70=padding  (field 40=powschemes_supported is omitted)
    std::vector<uint8_t> client_hello;
    pb_msg(client_hello,  10, build_info);
    pb_u32(client_hello,  20, 0);           // fingerprints_supported = FINGERPRINT_GRAIN_128
    pb_u32(client_hello,  30, 0);           // cryptosuites_supported = CRYPTO_SUITE_SHANNON
    pb_msg(client_hello,  50, crypto_hello); // login_crypto_hello
    pb_bytes(client_hello, 60, client_nonce, 16); // client_nonce
    uint8_t padding[1] = { 0x1e };
    pb_bytes(client_hello, 70, padding, sizeof(padding)); // padding

    // Send and save raw bytes (incl. header) for HMAC
    // ClientHello wire format: [0x00 0x04][u32 BE total=2+4+proto][proto]
    // The first two bytes are the constant marker 0x00 0x04, NOT a size field.
    std::vector<uint8_t> client_hello_raw;
    {
        size_t   proto_len = client_hello.size();
        uint32_t total     = (uint32_t)(2 + 4 + proto_len);
        uint8_t  hdr[6]    = {
            0x00, 0x04,
            (uint8_t)(total >> 24), (uint8_t)((total >> 16) & 0xFF),
            (uint8_t)((total >>  8) & 0xFF), (uint8_t)(total & 0xFF)
        };
        client_hello_raw.insert(client_hello_raw.end(), hdr, hdr + 6);
        client_hello_raw.insert(client_hello_raw.end(), client_hello.begin(), client_hello.end());
    }
    log_line("ap: handshake: sending ClientHello (%zu bytes)...",
                 client_hello_raw.size());
    if (!send_raw(client_hello_raw.data(), client_hello_raw.size())) {
        log_line("ap: handshake: send ClientHello failed");
        mbedtls_mpi_free(&P_mpi); mbedtls_mpi_free(&X_mpi);
        return false;
    }
    log_line("ap: handshake: ClientHello sent, waiting for APResponse...");

    // ── Receive APResponseMessage ─────────────────────────────────────────────
    std::vector<uint8_t> ap_msg, ap_raw;
    if (!recv_plain(ap_msg, ap_raw)) {
        mbedtls_mpi_free(&P_mpi); mbedtls_mpi_free(&X_mpi);
        log_line("ap: recv APResponseMessage failed");
        return false;
    }

    // Parse APResponseMessage:
    //   field 10 = APChallenge (what we want)
    //   field 20 = UpgradeRequiredMessage (server rejects old client)
    //   field 30 = APLoginFailed (auth error)
    std::vector<uint8_t> server_pub, server_sig;
    std::vector<uint8_t> server_nonce;

    PRd root = { ap_msg.data(), ap_msg.data() + ap_msg.size() };
    uint32_t f; uint8_t w;
    while (root.next(f, w)) {
        if (f == 10 && w == 2) {  // APChallenge
            PRd ap_hello{}; root.enter(ap_hello);
            while (ap_hello.next(f, w)) {
                if (f == 10 && w == 2) {  // login_crypto_challenge
                    PRd lc{}; ap_hello.enter(lc);
                    while (lc.next(f, w)) {
                        if (f == 10 && w == 2) {  // diffie_hellman
                            PRd dh{}; lc.enter(dh);
                            while (dh.next(f, w)) {
                                if (f == 10 && w == 2) dh.read_bytes(server_pub); // gs
                                else if (f == 30 && w == 2) dh.read_bytes(server_sig); // gs_signature
                                else dh.skip(w);
                            }
                        } else lc.skip(w);
                    }
                } else if (f == 50 && w == 2) {  // server_nonce
                    ap_hello.read_bytes(server_nonce);
                } else ap_hello.skip(w);
            }
        } else if (f == 20 && w == 2) {  // UpgradeRequired
            std::vector<uint8_t> tmp; root.read_bytes(tmp);
            log_line("ap: APResponse: UpgradeRequired — old client rejected");
        } else if (f == 30 && w == 2) {  // APLoginFailed
            PRd lf{}; root.enter(lf);
            uint64_t err = 0;
            while (lf.next(f, w)) {
                if (f == 10 && w == 0) lf.vi(err);
                else lf.skip(w);
            }
            log_line("ap: APResponse: APLoginFailed error_code=%llu", (unsigned long long)err);
        } else {
            log_line("ap: APResponse: unknown field %u wire %u", f, w);
            root.skip(w);
        }
    }

    if (server_pub.empty() || server_nonce.size() != 16) {
        mbedtls_mpi_free(&P_mpi); mbedtls_mpi_free(&X_mpi);
        log_line("ap: bad APHello — missing server pubkey or nonce");
        return false;
    }
    if (!signed_by_spotify(server_pub, server_sig)) {
        mbedtls_mpi_free(&P_mpi); mbedtls_mpi_free(&X_mpi);
        log_line("ap: this server couldn't prove it's Spotify");
        return false;
    }
    // ── DH shared secret ──────────────────────────────────────────────────────
    mbedtls_mpi GY_mpi, S_mpi;
    mbedtls_mpi_init(&GY_mpi); mbedtls_mpi_init(&S_mpi);
    mbedtls_mpi_read_binary(&GY_mpi, server_pub.data(), server_pub.size());
    mbedtls_mpi_exp_mod(&S_mpi, &GY_mpi, &X_mpi, &P_mpi, nullptr);
    mbedtls_mpi_free(&GY_mpi);
    mbedtls_mpi_free(&X_mpi);
    mbedtls_mpi_free(&P_mpi);

    // Always 96 bytes — mbedtls_mpi_write_binary zero-pads if the value is smaller.
    // Using mpi_size() would give 95 bytes if the MSB is 0, causing HMAC mismatch.
    uint8_t shared[96] = {};
    mbedtls_mpi_write_binary(&S_mpi, shared, sizeof(shared));
    size_t shared_len = sizeof(shared);
    mbedtls_mpi_free(&S_mpi);

    // ── Key derivation: 5 × HMAC-SHA1(shared_secret, ch + ah + [i]) ──────────
    // [i] comes LAST — matches librespot (mac.update(packets); mac.update(&[i])).
    uint8_t key_data[100];
    for (int i = 1; i <= 5; ++i) {
        uint8_t ib = (uint8_t)i;
        hmac_sha1(shared, shared_len, {
            {client_hello_raw.data(), client_hello_raw.size()},
            {ap_raw.data(),           ap_raw.size()},
            {&ib, 1}
        }, key_data + (i-1)*20);
    }

    // From librespot compute_keys():
    //   challenge  = HMAC-SHA1(key=data[0..20],  msg=ch||ah)
    //   send_key   = data[20..52]  (32 bytes)
    //   recv_key   = data[52..84]  (32 bytes)
    send_cipher_ = std::make_unique<Shannon>(key_data + 20, 32);
    recv_cipher_ = std::make_unique<Shannon>(key_data + 52, 32);

    // ── Challenge response: HMAC-SHA1(key=data[0..20], ch + ah) ──────────────
    uint8_t challenge[20];
    hmac_sha1(key_data, 20, {
        {client_hello_raw.data(), client_hello_raw.size()},
        {ap_raw.data(),           ap_raw.size()}
    }, challenge);

    // ── Build and send ClientHelloResponse (= ClientResponsePlaintext) ───────
    // LoginCryptoDiffieHellmanResponse { hmac = challenge }
    std::vector<uint8_t> dh_resp;
    pb_bytes(dh_resp, 10, challenge, 20);

    // LoginCryptoResponseUnion { diffie_hellman = dh_resp }
    std::vector<uint8_t> crypto_resp;
    pb_msg(crypto_resp, 10, dh_resp);

    // ClientResponsePlaintext { login_crypto_response, pow_response, crypto_response }
    // pow_response and crypto_response are required in the proto — without them the
    // server's parser fails and returns BadCredentials (12) even if the HMAC is correct.
    std::vector<uint8_t> hello_resp;
    pb_msg(hello_resp, 10, crypto_resp);      // login_crypto_response
    std::vector<uint8_t> empty;
    pb_msg(hello_resp, 20, empty);             // pow_response (empty PoWResponseUnion)
    pb_msg(hello_resp, 30, empty);             // crypto_response (empty CryptoResponseUnion)

    if (!send_plain(hello_resp)) {
        log_line("ap: send ClientHelloResponse failed");
        return false;
    }

    log_line("ap: handshake complete");
    return true;
}

// ── do_login ──────────────────────────────────────────────────────────────────

bool AP::do_login(const Credentials &creds) {

    // LoginCredentials { username, typ, auth_data }
    std::vector<uint8_t> login_creds;
    // LoginCredentials — field numbers from authentication.proto (hex in proto):
    //   username=0xa=10  typ=0x14=20  auth_data=0x1e=30
    if (!creds.username.empty()) pb_str(login_creds, 10, creds.username);
    pb_u32(login_creds, 20, creds.auth_type);
    pb_bytes(login_creds, 30, creds.auth_data.data(), creds.auth_data.size());

    // SystemInfo — field numbers from authentication.proto (hex in proto):
    //   cpu_family=0xa=10  brand=0x28=40  os=0x3c=60
    //   system_information_string=0x5a=90  device_id=0x64=100
    std::vector<uint8_t> sys_info;
    pb_u32(sys_info, 10, 0);  // CpuFamily::CPU_FAMILY_UNKNOWN
    pb_u32(sys_info, 40, 0);  // Brand::BRAND_UNBRANDED
    pb_u32(sys_info, 60, 0);  // Os::OS_UNKNOWN
    pb_str(sys_info, 90, "Spwiitify;0.1;Wii");
    if (!creds.device_id.empty())
        pb_str(sys_info, 100, creds.device_id);  // device_id

    // ClientResponseEncrypted { login_credentials(10), system_info(50) }
    std::vector<uint8_t> cre;
    pb_msg(cre, 10, login_creds);
    pb_msg(cre, 50, sys_info);

    log_line("ap: login: sending Login cmd=0xAB payload_len=%zu", cre.size());
    if (!send_packet(Cmd::Login, cre)) {
        log_line("ap: login: send Login packet failed");
        return false;
    }
    log_line("ap: login: Login packet sent, waiting for response...");

    // Receive APWelcome (0xAC) or AuthFailure (0xAD)
    // Read the first encrypted packet directly (not through the loop yet)
    uint8_t hdr[3];
    if (!recv_exact(hdr, 3)) {
        log_line("ap: recv login response header failed");
        return false;
    }
    recv_cipher_->nonce(recv_seq_++);
    recv_cipher_->decrypt(hdr, 3);

    uint8_t cmd    = hdr[0];
    size_t  plen   = ((size_t)hdr[1] << 8) | hdr[2];
    log_line("ap: login response: cmd=0x%02X plen=%zu", cmd, plen);

    std::vector<uint8_t> payload(plen);
    if (!recv_exact(payload.data(), plen)) return false;
    recv_cipher_->decrypt(payload.data(), plen);

    uint8_t mac_buf[4], expected_mac[4];
    if (!recv_exact(mac_buf, 4)) return false;
    recv_cipher_->finish(expected_mac);
    if (memcmp(mac_buf, expected_mac, 4) != 0) {
        log_line("ap: login response MAC mismatch");
        return false;
    }

    if (cmd == Cmd::APWelcome) {
        // APWelcome field numbers from authentication.proto (hex prefix = decimal value):
        //   canonical_username=0xa=10  reusable_auth_credentials_type=0x1e=30
        //   reusable_auth_credentials=0x28=40
        uint32_t reusable_type = 1;  // default: STORED_SPOTIFY_CREDENTIALS
        std::vector<uint8_t> reusable_data;
        PRd rd = { payload.data(), payload.data() + payload.size() };
        uint32_t f; uint8_t w;
        while (rd.next(f, w)) {
            if      (f == 10 && w == 2) rd.read_str(username_);
            else if (f == 30 && w == 0) { uint64_t v; rd.vi(v); reusable_type = (uint32_t)v; }
            else if (f == 40 && w == 2) rd.read_bytes(reusable_data);
            else rd.skip(w);
        }

        reusable_creds_ = std::move(reusable_data);
        reusable_type_ = reusable_type;
        return true;
    }

    if (cmd == Cmd::AuthFailure) {
        // Parse error code (field 10)
        uint32_t err_code = 0;
        PRd rd = { payload.data(), payload.data() + payload.size() };
        uint32_t f; uint8_t w;
        while (rd.next(f, w)) {
            if (f == 10 && w == 0) { uint64_t v; rd.vi(v); err_code = (uint32_t)v; }
            else rd.skip(w);
        }
        log_line("ap: auth failure, error_code=%u", err_code);
        refusal_ = (int)err_code;
        return false;
    }

    log_line("ap: unexpected login response cmd=0x%02X", cmd);
    return false;
}

// ── connect ───────────────────────────────────────────────────────────────────

bool AP::connect(const Credentials &creds, Callbacks cb) {
    callbacks_ = std::move(cb);

    std::vector<std::pair<std::string,uint16_t>> aps;
    resolve_ap(aps);

    for (auto &[h, p] : aps) {
        if (stop_.load()) break;
        if (!tcp_connect(h, p)) continue;
        if (stop_.load()) {
            close_socket(); break;
        }
        if (!do_handshake()) {
            log_line("ap: handshake failed on %s:%u, trying next", h.c_str(), p);
            close_socket(); continue;
        }
        if (stop_.load()) {
            close_socket(); break;
        }
        if (!do_login(creds)) {
            close_socket();
            // 2 is TryAnotherAP. Any other refusal would be the same everywhere.
            if (refusal_ >= 0 && refusal_ != 2) return false;
            refusal_ = -1;
            continue;
        }
        connected_.store(true);
        stop_.store(false);
        recv_thread_ = Thread([this] { recv_loop(); });
        return true;
    }
    if (!stop_.load())
        log_line("ap: all AP candidates exhausted");
    return false;
}

// ── disconnect ────────────────────────────────────────────────────────────────

void AP::disconnect() {
    stop_.store(true);
    connected_.store(false);
    // shutdown() interrupts any blocked curl_easy_recv or raw recv.
    if (fd_ >= 0) shutdown(fd_, SHUT_RDWR);
    if (recv_thread_.joinable()) recv_thread_.join();
    close_socket();
}

// ── send_packet ───────────────────────────────────────────────────────────────

bool AP::send_packet(uint8_t cmd, const uint8_t *payload, size_t len) {
    if (!send_cipher_) {
        log_line("ap: send_packet 0x%02X: no cipher!", cmd);
        return false;
    }
    std::lock_guard<std::mutex> lock(send_mu_);

    send_cipher_->nonce(send_seq_++);

    // Build the entire wire packet in one buffer (hdr + payload + MAC) so it
    // goes out in a single send() call.  Sending the 4-byte MAC separately can
    // trigger Nagle buffering or curl internal hold-backs that stall delivery.
    std::vector<uint8_t> wire;
    wire.reserve(3 + len + 4);

    uint8_t hdr[3] = { cmd, (uint8_t)(len >> 8), (uint8_t)(len & 0xFF) };
    send_cipher_->encrypt(hdr, 3);
    wire.insert(wire.end(), hdr, hdr + 3);

    wire.insert(wire.end(), payload, payload + len);
    send_cipher_->encrypt(wire.data() + 3, len);

    uint8_t mac[4];
    send_cipher_->finish(mac);
    wire.insert(wire.end(), mac, mac + 4);

    if (!send_raw(wire.data(), wire.size())) {
        log_line("ap: send_packet 0x%02X: send failed", cmd);
        return false;
    }
    return true;
}

bool AP::send_packet(uint8_t cmd, const std::vector<uint8_t> &payload) {
    return send_packet(cmd, payload.data(), payload.size());
}

// ── recv_loop ─────────────────────────────────────────────────────────────────

void AP::recv_loop() {
    while (!stop_.load()) {
        uint8_t hdr[3];
        if (!recv_exact(hdr, 3)) break;

        recv_cipher_->nonce(recv_seq_++);
        recv_cipher_->decrypt(hdr, 3);

        uint8_t cmd  = hdr[0];
        size_t  plen = ((size_t)hdr[1] << 8) | hdr[2];

        std::vector<uint8_t> payload(plen);
        if (!recv_exact(payload.data(), plen)) break;
        recv_cipher_->decrypt(payload.data(), plen);

        uint8_t mac_buf[4], expected[4];
        if (!recv_exact(mac_buf, 4)) break;
        recv_cipher_->finish(expected);

        if (memcmp(mac_buf, expected, 4) != 0) {
            log_line("ap: MAC verification failed — closing");
            break;
        }

        // Handle internally
        if (cmd == Cmd::Ping) {
            if (!send_packet(Cmd::Pong, payload))
                log_line("ap: Pong send failed");
            continue;
        }
        if (cmd == Cmd::CountryCode && payload.size() == 2) {
            country_code_ = std::string(reinterpret_cast<char *>(payload.data()), 2);
            log_line("ap: country code = %s", country_code_.c_str());
            continue;
        }
        if (cmd == Cmd::SecretBlock || cmd == Cmd::LegacyWelcome
            || cmd == Cmd::LicenseVersion || cmd == Cmd::ProductInfo) {
            continue; // discard
        }

        if (callbacks_.on_packet)
            callbacks_.on_packet(cmd, std::move(payload));
    }

    connected_.store(false);
    if (callbacks_.on_disconnect) callbacks_.on_disconnect();
}

} // namespace Connect

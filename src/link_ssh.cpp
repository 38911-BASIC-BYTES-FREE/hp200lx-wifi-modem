// SSH client running on the ESP32 - the HP 200LX sees a plain terminal.
// libssh blocks, so the session runs in its own FreeRTOS task with a large stack
// and exchanges data with the modem through two stream buffers.
#include "link.h"
#include "settings.h"
#include "ssh_util.h"
#include <WiFi.h>
#include "libssh_esp32.h"
#include <libssh/libssh.h>
#include "freertos/stream_buffer.h"

static volatile bool sshInUse = false;

namespace {
class SshLink : public Link {
public:
    ~SshLink() override { close(); }

    bool open(const Target& t, String& msg) override {
        if (sshInUse) { msg = "SSH busy (another session active)"; return false; }
        tgt = t;
        rx = xStreamBufferCreate(4096, 1);
        tx = xStreamBufferCreate(1024, 1);
        if (!rx || !tx) { msg = "out of memory"; freeBuffers(); return false; }
        sshInUse = true;
        state = CONNECTING;
        if (xTaskCreatePinnedToCore(taskEntry, "ssh", 51200, this, 5, nullptr, 1) != pdPASS) {
            sshInUse = false; msg = "out of memory for SSH task"; freeBuffers(); return false;
        }
        return true;   // the rest (host key, password) is shown in the terminal
    }

    int read(uint8_t* buf, size_t max) override {
        if (!rx) return -1;
        size_t n = xStreamBufferReceive(rx, buf, max, 0);
        if (n) return (int)n;
        return finished ? -1 : 0;
    }

    void write(const uint8_t* buf, size_t len) override {
        if (!tx || finished) return;
        xStreamBufferSend(tx, buf, len, pdMS_TO_TICKS(200));
    }

    void close() override {
        if (!rx) return;
        stopReq = true;
        uint8_t dump[128];
        for (int i = 0; i < 800 && !finished; i++) {          // up to 8 s
            xStreamBufferReceive(rx, dump, sizeof dump, 0);   // unblock the sender
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        if (finished) freeBuffers();   // otherwise leak them (safer than freeing buffers still in use)
        else { rx = nullptr; tx = nullptr; }
    }

private:
    enum { CONNECTING, ONLINE } state = CONNECTING;
    Target tgt;
    StreamBufferHandle_t rx = nullptr, tx = nullptr;
    volatile bool stopReq = false, finished = false;

    void freeBuffers() {
        if (rx) vStreamBufferDelete(rx);
        if (tx) vStreamBufferDelete(tx);
        rx = tx = nullptr;
    }

    // ---- output to the terminal
    void sayRaw(const void* d, size_t n) {
        const uint8_t* p = (const uint8_t*)d;
        while (n && !stopReq) {
            size_t w = xStreamBufferSend(rx, p, n, pdMS_TO_TICKS(100));
            p += w; n -= w;
        }
    }
    void say(const char* s) { sayRaw(s, strlen(s)); }
    void say(const String& s) { sayRaw(s.c_str(), s.length()); }

    // ---- reading a line from the user (password, answers)
    bool readLine(String& out, bool echo, uint32_t timeoutMs = 120000) {
        out = "";
        uint32_t t0 = millis();
        while (!stopReq && millis() - t0 < timeoutMs) {
            uint8_t c;
            if (xStreamBufferReceive(tx, &c, 1, pdMS_TO_TICKS(50)) != 1) continue;
            if (c == '\r') { say("\r\n"); return true; }
            if (c == '\n' || c == 0) continue;
            if (c == 8 || c == 127) {
                if (out.length()) { out.remove(out.length() - 1); say("\b \b"); }
                continue;
            }
            if (c >= 32 && out.length() < 200) {
                out += (char)c;
                if (echo) sayRaw(&c, 1); else say("*");
            }
        }
        return false;
    }

    static void taskEntry(void* p) {
        SshLink* self = (SshLink*)p;
        self->run();
        sshInUse = false;
        self->finished = true;   // last operation on the object
        vTaskDelete(nullptr);
    }

    bool verifyHost(ssh_session s) {
        ssh_key srv = nullptr;
        if (ssh_get_server_publickey(s, &srv) != SSH_OK) { say("No server key\r\n"); return false; }
        unsigned char* hash = nullptr; size_t hlen = 0;
        bool ok = false;
        if (ssh_get_publickey_hash(srv, SSH_PUBLICKEY_HASH_SHA256, &hash, &hlen) == 0) {
            char* fpc = ssh_get_fingerprint_hash(SSH_PUBLICKEY_HASH_SHA256, hash, hlen);
            String fp = fpc ? fpc : "";
            if (fpc) ssh_string_free_char(fpc);
            ssh_clean_pubkey_hash(&hash);
            String known = KnownHosts::get(tgt.host, tgt.port);
            if (known.length() == 0) {
                say("Unknown host. Key fingerprint:\r\n  " + fp + "\r\nAccept and remember? (yes/no): ");
                String a;
                if (readLine(a, true)) {
                    a.toLowerCase();
                    if (a == "tak" || a == "t" || a == "yes" || a == "y") {
                        KnownHosts::put(tgt.host, tgt.port, fp);
                        ok = true;
                    }
                }
            } else if (known == fp) {
                ok = true;
            } else {
                say("\r\n*** WARNING: HOST KEY HAS CHANGED! ***\r\n"
                    "Possible MITM attack. Connection aborted.\r\n"
                    "Known:    " + known + "\r\nReceived: " + fp + "\r\n"
                    "If the change is expected: AT*SSHKHDEL=" + tgt.host + ":" + String(tgt.port) + "\r\n");
            }
        }
        ssh_key_free(srv);
        return ok;
    }

    bool authenticate(ssh_session s) {
        int rc = ssh_userauth_none(s, nullptr);
        if (rc == SSH_AUTH_SUCCESS) return true;
        if (rc == SSH_AUTH_ERROR) return false;
        int methods = ssh_userauth_list(s, nullptr);

        if ((methods & SSH_AUTH_METHOD_PUBLICKEY) && cfg.sshKey.length()) {
            ssh_key k = nullptr;
            if (ssh_pki_import_privkey_base64(cfg.sshKey.c_str(), nullptr, nullptr, nullptr, &k) == SSH_OK) {
                say("Authenticating with key...\r\n");
                rc = ssh_userauth_publickey(s, nullptr, k);
                ssh_key_free(k);
                if (rc == SSH_AUTH_SUCCESS) return true;
            }
        }
        if (methods & SSH_AUTH_METHOD_INTERACTIVE) {
            rc = ssh_userauth_kbdint(s, nullptr, nullptr);
            int rounds = 0;
            while (rc == SSH_AUTH_INFO && rounds++ < 10 && !stopReq) {
                const char* instr = ssh_userauth_kbdint_getinstruction(s);
                if (instr && *instr) { say(instr); say("\r\n"); }
                int n = ssh_userauth_kbdint_getnprompts(s);
                for (int i = 0; i < n; i++) {
                    char echo = 0;
                    const char* pr = ssh_userauth_kbdint_getprompt(s, i, &echo);
                    say(pr ? pr : "");
                    String a;
                    if (!readLine(a, echo != 0)) return false;
                    ssh_userauth_kbdint_setanswer(s, i, a.c_str());
                }
                rc = ssh_userauth_kbdint(s, nullptr, nullptr);
            }
            if (rc == SSH_AUTH_SUCCESS) return true;
        }
        if (methods & SSH_AUTH_METHOD_PASSWORD) {
            for (int i = 0; i < 3 && !stopReq; i++) {
                say("Password: ");
                String pw;
                if (!readLine(pw, false)) return false;
                rc = ssh_userauth_password(s, nullptr, pw.c_str());
                if (rc == SSH_AUTH_SUCCESS) return true;
                if (rc == SSH_AUTH_ERROR) return false;
                say("Wrong password.\r\n");
            }
        }
        say("Authentication failed.\r\n");
        return false;
    }

    void run() {
        if (!tgt.user.length()) {
            say("login: ");
            if (!readLine(tgt.user, true) || !tgt.user.length()) return;
        }
        say("Connecting to " + tgt.host + ":" + String(tgt.port) + " ...\r\n");
        ssh_session s = ssh_new();
        if (!s) { say("Out of memory\r\n"); return; }
        long timeout = 20;
        unsigned int port = tgt.port;
        ssh_options_set(s, SSH_OPTIONS_HOST, tgt.host.c_str());
        ssh_options_set(s, SSH_OPTIONS_PORT, &port);
        ssh_options_set(s, SSH_OPTIONS_USER, tgt.user.c_str());
        ssh_options_set(s, SSH_OPTIONS_TIMEOUT, &timeout);

        ssh_channel ch = nullptr;
        if (ssh_connect(s) != SSH_OK) {
            say(String("Connection error: ") + ssh_get_error(s) + "\r\n");
            goto out_free;
        }
        if (!verifyHost(s) || !authenticate(s)) goto out_disc;

        ch = ssh_channel_new(s);
        if (!ch || ssh_channel_open_session(ch) != SSH_OK) { say("Cannot open channel\r\n"); goto out_disc; }
        ssh_channel_request_pty_size(ch, cfg.term.c_str(), 80, 25);
        if (ssh_channel_request_shell(ch) != SSH_OK) { say("Server refused shell\r\n"); goto out_chan; }
        state = ONLINE;

        {
            uint8_t ibuf[512], obuf[256];
            while (!stopReq) {
                int n = ssh_channel_read_nonblocking(ch, ibuf, sizeof ibuf, 0);
                if (n == SSH_ERROR) break;
                if (n > 0) sayRaw(ibuf, n);
                int e = ssh_channel_read_nonblocking(ch, ibuf, sizeof ibuf, 1);   // stderr
                if (e > 0) sayRaw(ibuf, e);
                if (n == 0 && e <= 0 && (ssh_channel_is_eof(ch) || !ssh_channel_is_open(ch))) break;
                size_t m = xStreamBufferReceive(tx, obuf, sizeof obuf, pdMS_TO_TICKS((n > 0 || e > 0) ? 0 : 10));
                if (m > 0 && ssh_channel_write(ch, obuf, m) == SSH_ERROR) break;
            }
        }
        if (ssh_channel_is_open(ch)) { ssh_channel_send_eof(ch); ssh_channel_close(ch); }
    out_chan:
        ssh_channel_free(ch);
    out_disc:
        ssh_disconnect(s);
    out_free:
        ssh_free(s);
    }
};
}

Link* createSshLink() { return new SshLink(); }

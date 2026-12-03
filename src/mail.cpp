#include "mail.h"
#include "settings.h"
#include "storage.h"
#include "text.h"
#include "link.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <SD.h>
#include <string>
#include <vector>

using std::string;

namespace {
const size_t MAX_MSG = 512 * 1024;        // larger messages are truncated (attachments)
std::vector<uint32_t> listedUids;          // UIDs from the last AT*MAIL (1 = newest)
Print* dbg = nullptr;                      // AT*MAILDEBUG=1 - show the conversation with the server

void dbgLine(const char* dir, const std::string& l) {
    if (!dbg) return;
    std::string s = l.size() > 150 ? l.substr(0, 150) + "..." : l;
    dbg->print(dir); dbg->print(s.c_str()); dbg->print("\r\n");
}

struct Item { string line; string lit; };  // untagged response: text + first literal

class Imap {
public:
    String err;

    bool open() {
        if (cfg.tlsVerify) c.setCACertBundle(crt_bundle_start); else c.setInsecure();
        c.setHandshakeTimeout(30);
        if (!c.connect(cfg.mailHost.c_str(), cfg.mailPort)) { err = "cannot connect to " + cfg.mailHost; return false; }
        string l;
        if (!readLine(l) || l.rfind("* OK", 0) != 0) { err = "server not responding"; return false; }
        std::vector<Item> r;
        if (!cmd("LOGIN " + quote(cfg.mailUser) + " " + quote(cfg.mailPass), r)) {
            err = "login failed (Gmail: app password?)";
            return false;
        }
        return true;
    }

    void close() {
        std::vector<Item> r;
        cmd("LOGOUT", r, 5000);
        c.stop();
    }

    // Runs a command and collects untagged responses. true = "OK".
    bool cmd(const string& command, std::vector<Item>& out, uint32_t timeoutMs = 30000, size_t litMax = 65536) {
        char tag[16];
        snprintf(tag, sizeof tag, "A%03d", ++tagN);
        string line = string(tag) + " " + command + "\r\n";
        c.write((const uint8_t*)line.data(), line.size());
        dbgLine("> ", command.rfind("LOGIN ", 0) == 0 ? string(tag) + " LOGIN ********" : string(tag) + " " + command);
        out.clear();
        string l;
        while (readLine(l, timeoutMs)) {
            if (l.rfind(tag, 0) == 0) {
                lastStatus = l;
                return l.find(" OK") == strlen(tag);
            }
            Item it;
            it.line = l;
            // literal {N} at the end of the line - binary data, then the rest of the response
            while (!l.empty() && l.back() == '}') {
                size_t b = l.rfind('{');
                if (b == string::npos) break;
                size_t n = strtoul(l.c_str() + b + 1, nullptr, 10);
                string data;
                if (!readBytes(data, n, litMax, timeoutMs)) return false;
                if (it.lit.empty()) it.lit = data;
                if (!readLine(l, timeoutMs)) return false;
                it.line += l;
            }
            out.push_back(it);
        }
        err = "response timeout";
        return false;
    }

    string lastStatus;

private:
    WiFiClientSecure c;
    int tagN = 0;

    static string quote(const String& s) {
        string q = "\"";
        for (char ch : string(s.c_str())) { if (ch == '"' || ch == '\\') q += '\\'; q += ch; }
        return q + "\"";
    }

    bool readLine(string& l, uint32_t timeoutMs = 30000) {
        l.clear();
        uint32_t t0 = millis();
        while (millis() - t0 < timeoutMs) {
            int a = c.available();
            if (a <= 0) {
                if (!c.connected()) return false;
                delay(2);
                continue;
            }
            int ch = c.read();
            if (ch < 0) continue;
            if (ch == '\n') { if (!l.empty() && l.back() == '\r') l.pop_back(); dbgLine("< ", l); return true; }
            if (l.size() < 8192) l += (char)ch;
            t0 = millis();
        }
        return false;
    }

    bool readBytes(string& d, size_t n, size_t maxKeep, uint32_t timeoutMs) {
        d.clear();
        d.reserve(n < maxKeep ? n : maxKeep);
        uint8_t buf[1024];
        uint32_t t0 = millis();
        while (n > 0) {
            int a = c.available();
            if (a <= 0) {
                if (!c.connected() || millis() - t0 > timeoutMs) return false;
                delay(2);
                continue;
            }
            int r = c.read(buf, std::min((size_t)a, std::min(n, sizeof buf)));
            if (r <= 0) continue;
            size_t keep = d.size() < maxKeep ? std::min((size_t)r, maxKeep - d.size()) : 0;
            d.append((const char*)buf, keep);
            n -= r;
            t0 = millis();
        }
        return true;
    }
};

// --- headers
string headerValue(const string& headers, const char* name) {
    string lh = Text::lower(headers), key = string("\n") + name + ":";
    string h = "\n" + headers;
    lh = "\n" + lh;
    size_t p = lh.find(key);
    if (p == string::npos) return "";
    size_t s = p + key.size(), e = s;
    while (true) {                                    // continuation lines start with a space/tab
        e = h.find('\n', e);
        if (e == string::npos) { e = h.size(); break; }
        if (e + 1 < h.size() && (h[e + 1] == ' ' || h[e + 1] == '\t')) { e++; continue; }
        break;
    }
    string v = h.substr(s, e - s);
    string out;
    for (char ch : v) { if (ch == '\r' || ch == '\n') continue; if (ch == '\t') ch = ' '; out += ch; }
    return Text::trim(out);
}

string param(const string& value, const char* name) {
    string lv = Text::lower(value), key = string(name) + "=";
    size_t p = lv.find(key);
    if (p == string::npos) return "";
    p += key.size();
    if (p < value.size() && value[p] == '"') {
        size_t e = value.find('"', p + 1);
        return value.substr(p + 1, e == string::npos ? string::npos : e - p - 1);
    }
    size_t e = value.find_first_of("; \t", p);
    return value.substr(p, e == string::npos ? string::npos : e - p);
}

string shortDate(const string& date) {           // "Tue, 2 Dec 2026 14:03:11 +0100" -> "02.12"
    static const char* M[] = {"jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec"};
    string d = date;
    size_t comma = d.find(',');
    if (comma != string::npos) d = d.substr(comma + 1);
    int day = atoi(Text::trim(d).c_str());
    string ld = Text::lower(d);
    for (int m = 0; m < 12; m++)
        if (ld.find(M[m]) != string::npos) {
            char b[8]; snprintf(b, sizeof b, "%02d.%02d", day, m + 1); return b;
        }
    return "     ";
}

string shortFrom(const string& from) {           // display name or address
    string f = Text::decodeHeader(from);
    size_t lt = f.find('<');
    string name = Text::trim(lt == string::npos ? f : f.substr(0, lt));
    if (name.size() >= 2 && name.front() == '"' && name.back() == '"') name = name.substr(1, name.size() - 2);
    if (name.empty() && lt != string::npos) {
        size_t gt = f.find('>', lt);
        name = f.substr(lt + 1, gt == string::npos ? string::npos : gt - lt - 1);
    }
    return name;
}

// --- MIME: picking the text part
string decodeBody(const string& body, const string& cte) {
    string e = Text::lower(cte);
    if (e.find("base64") != string::npos) return Text::base64Decode(body);
    if (e.find("quoted") != string::npos) return Text::qpDecode(body);
    return body;
}

bool extractText(const string& part, string& out, bool& isHtml, int depth) {
    size_t sep = part.find("\r\n\r\n");
    size_t skip = 4;
    if (sep == string::npos) { sep = part.find("\n\n"); skip = 2; }
    if (sep == string::npos) return false;
    string headers = part.substr(0, sep), body = part.substr(sep + skip);
    string ct = headerValue(headers, "content-type");
    string type = Text::lower(ct.substr(0, ct.find(';')));
    type = Text::trim(type);
    if (type.empty()) type = "text/plain";

    if (type.rfind("multipart/", 0) == 0 && depth < 6) {
        string boundary = param(ct, "boundary");
        if (boundary.empty()) return false;
        string delim = "--" + boundary;
        string htmlCandidate;
        size_t p = body.find(delim);
        while (p != string::npos) {
            p += delim.size();
            if (body.compare(p, 2, "--") == 0) break;       // end
            size_t next = body.find(delim, p);
            string sub = body.substr(p, next == string::npos ? string::npos : next - p);
            if (sub.rfind("\r\n", 0) == 0) sub = sub.substr(2); else if (sub.rfind("\n", 0) == 0) sub = sub.substr(1);
            string t; bool h = false;
            if (extractText(sub, t, h, depth + 1)) {
                if (!h) { out = t; isHtml = false; return true; }   // plain text wins
                if (htmlCandidate.empty()) htmlCandidate = t;
            }
            p = next;
        }
        if (!htmlCandidate.empty()) { out = htmlCandidate; isHtml = true; return true; }
        return false;
    }
    string disp = Text::lower(headerValue(headers, "content-disposition"));
    if (disp.rfind("attachment", 0) == 0) return false;
    if (type != "text/plain" && type != "text/html") return false;
    string raw = decodeBody(body, headerValue(headers, "content-transfer-encoding"));
    string ascii = Text::toAscii(raw, param(ct, "charset"));
    isHtml = type == "text/html";
    out = isHtml ? Text::htmlToText(ascii) : ascii;
    return true;
}

bool wifiAndConfig(Print& out) {
    if (!WiFi.isConnected()) { out.print("No Wi-Fi\r\n"); return false; }
    if (!cfg.mailUser.length() || !cfg.mailPass.length()) {
        out.print("Set account: AT*MAILUSER=\"address\" and AT*MAILPASS=\"app password\"\r\n");
        return false;
    }
    return true;
}
}

namespace Mail {

void setDebug(Print* p) { dbg = p; }
bool debug() { return dbg != nullptr; }

void list(Print& out, int count) {
    if (!wifiAndConfig(out)) return;
    if (count < 1) count = 15;
    if (count > 50) count = 50;
    out.print("Connecting to " + cfg.mailHost + "...\r\n");
    Imap m;
    if (!m.open()) { out.print("Error: " + m.err + "\r\n"); return; }
    std::vector<Item> r;
    if (!m.cmd("SELECT INBOX", r)) { out.print("Error: cannot open mailbox\r\n"); m.close(); return; }
    int exists = 0;
    // "* 428 EXISTS" (note: sscanf("* %d EXISTS") would also match "* 0 RECENT")
    for (auto& it : r) {
        const string& l = it.line;
        if (l.size() > 9 && l.compare(l.size() - 7, 7, " EXISTS") == 0 && l.rfind("* ", 0) == 0) exists = atoi(l.c_str() + 2);
    }
    if (exists == 0) { out.print("Mailbox empty\r\n"); m.close(); return; }
    int from = exists - count + 1; if (from < 1) from = 1;
    char c[160];
    snprintf(c, sizeof c, "FETCH %d:%d (UID FLAGS BODY.PEEK[HEADER.FIELDS (FROM SUBJECT DATE)])", from, exists);
    if (!m.cmd(c, r, 60000)) { out.print("Error fetching list\r\n"); m.close(); return; }
    m.close();

    struct Row { uint32_t uid; bool seen; string date, from, subj; };
    std::vector<Row> rows;
    for (auto& it : r) {
        if (it.line.find(" FETCH ") == string::npos) continue;
        Row row;
        size_t u = it.line.find("UID ");
        row.uid = u == string::npos ? 0 : strtoul(it.line.c_str() + u + 4, nullptr, 10);
        row.seen = it.line.find("\\Seen") != string::npos;
        row.date = shortDate(headerValue(it.lit, "date"));
        row.from = shortFrom(headerValue(it.lit, "from"));
        row.subj = Text::decodeHeader(headerValue(it.lit, "subject"));
        if (row.uid) rows.push_back(row);
    }
    listedUids.clear();
    int unseen = 0;
    out.print("No   Date  From                 Subject\r\n");
    for (int i = (int)rows.size() - 1, n = 1; i >= 0; i--, n++) {     // newest first
        Row& w = rows[i];
        listedUids.push_back(w.uid);
        if (!w.seen) unseen++;
        snprintf(c, sizeof c, "%2d %c %-5s %-20.20s %-.46s\r\n", n, w.seen ? ' ' : '*', w.date.c_str(),
                 w.from.c_str(), w.subj.c_str());
        out.print(c);
    }
    out.printf("Messages in mailbox: %d, shown %d, unread (*): %d. Read: AT*READ=n\r\n",
               exists, (int)rows.size(), unseen);
}

void read(Print& out, int index) {
    if (!wifiAndConfig(out)) return;
    if (index < 1 || index > (int)listedUids.size()) { out.print("Use AT*MAIL first, then AT*READ=n from the list\r\n"); return; }
    uint32_t uid = listedUids[index - 1];
    Imap m;
    if (!m.open()) { out.print("Error: " + m.err + "\r\n"); return; }
    std::vector<Item> r;
    if (!m.cmd("SELECT INBOX", r)) { out.print("Mailbox error\r\n"); m.close(); return; }
    char c[64];
    snprintf(c, sizeof c, "UID FETCH %lu BODY.PEEK[]", (unsigned long)uid);
    if (!m.cmd(c, r, 60000, MAX_MSG) || r.empty()) { out.print("Error fetching message\r\n"); m.close(); return; }
    string raw;
    for (auto& it : r) if (!it.lit.empty()) { raw = it.lit; break; }
    snprintf(c, sizeof c, "UID STORE %lu +FLAGS (\\Seen)", (unsigned long)uid);
    m.cmd(c, r);
    m.close();
    if (raw.empty()) { out.print("Empty message\r\n"); return; }

    size_t sep = raw.find("\r\n\r\n");
    string headers = raw.substr(0, sep == string::npos ? raw.size() : sep);
    string text; bool html = false;
    if (!extractText(raw, text, html, 0)) text = "(no text part - attachments only?)";
    string doc = "From:    " + Text::decodeHeader(headerValue(headers, "from")) + "\n" +
                 "Date:    " + headerValue(headers, "date") + "\n" +
                 "Subject: " + Text::decodeHeader(headerValue(headers, "subject")) + "\n" +
                 string(78, '-') + "\n" + text;
    if (raw.size() >= MAX_MSG) doc += "\n[message truncated - too large]";
    doc = Text::wrap(doc, 79);

    out.print(doc.c_str());
    // copy on the card (8.3: /MAIL/<uid>.TXT) for transfer with AT*SEND
    if (Storage::ensure()) {
        if (!SD.exists("/MAIL")) SD.mkdir("/MAIL");
        char path[32];
        snprintf(path, sizeof path, "/MAIL/%08lu.TXT", (unsigned long)(uid % 100000000UL));
        File f = SD.open(path, FILE_WRITE);
        if (f) {
            f.write((const uint8_t*)doc.data(), doc.size());
            f.close();
            out.print(string("[saved ").append(path).append("]\r\n").c_str());
        }
    }
}
}

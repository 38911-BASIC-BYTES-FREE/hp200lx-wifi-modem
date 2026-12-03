#include "webfiles.h"
#include "settings.h"
#include "storage.h"
#include <WiFi.h>
#include <WebServer.h>
#include <SD.h>

namespace {
WebServer server(80);
File upFile;
String upError;

String urlEncode(const String& s) {
    String o;
    const char* hex = "0123456789ABCDEF";
    for (size_t i = 0; i < s.length(); i++) {
        uint8_t c = s[i];
        if (isalnum(c) || c == '/' || c == '.' || c == '-' || c == '_' || c == '~') o += (char)c;
        else { o += '%'; o += hex[c >> 4]; o += hex[c & 15]; }
    }
    return o;
}

String htmlEsc(const String& s) {
    String o;
    for (size_t i = 0; i < s.length(); i++) {
        char c = s[i];
        if (c == '<') o += "&lt;"; else if (c == '>') o += "&gt;"; else if (c == '&') o += "&amp;";
        else if (c == '"') o += "&quot;"; else o += c;
    }
    return o;
}

bool auth() {
    if (!cfg.webPass.length()) { server.send(403, "text/plain", "Server disabled (AT*WEBPASS)"); return false; }
    if (!server.authenticate("lx", cfg.webPass.c_str())) { server.requestAuthentication(BASIC_AUTH, "LXModem"); return false; }
    return true;
}

String argPath(const char* name) { return Storage::norm(server.hasArg(name) ? server.arg(name) : String("/")); }

void redirectTo(const String& dir) {
    server.sendHeader("Location", "/?dir=" + urlEncode(dir));
    server.send(303);
}

void handleList() {
    if (!auth()) return;
    if (!Storage::ensure()) { server.send(500, "text/plain", "No microSD card"); return; }
    String dir = argPath("dir");
    File d = SD.open(dir);
    if (!d || !d.isDirectory()) { server.send(404, "text/plain", "No such directory"); return; }
    String h;
    h.reserve(4096);
    h += F("<!DOCTYPE html><html><head><meta charset='utf-8'><meta name='viewport' content='width=device-width'>"
           "<title>LXModem - card</title><style>body{font-family:sans-serif;margin:1em;max-width:900px}"
           "table{border-collapse:collapse;width:100%}td,th{padding:4px 8px;border-bottom:1px solid #ddd;text-align:left}"
           "td.r{text-align:right}a{text-decoration:none}form{margin:.6em 0}</style></head><body>");
    h += "<h2>LXModem &ndash; microSD card</h2><p>Directory: <b>" + htmlEsc(dir) + "</b>";
    if (dir != "/") {
        int s = dir.lastIndexOf('/');
        String up = s <= 0 ? String("/") : dir.substring(0, s);
        h += " &nbsp; <a href='/?dir=" + urlEncode(up) + "'>&#8593; up</a>";
    }
    h += "</p><table><tr><th>Name</th><th>Size</th><th></th></tr>";
    File f = d.openNextFile();
    while (f) {
        String name = f.name();
        int sl = name.lastIndexOf('/');
        if (sl >= 0) name = name.substring(sl + 1);
        String full = (dir == "/" ? String("") : dir) + "/" + name;
        h += "<tr><td>";
        if (f.isDirectory()) h += "&#128193; <a href='/?dir=" + urlEncode(full) + "'>" + htmlEsc(name) + "</a></td><td></td>";
        else h += "<a href='/dl?f=" + urlEncode(full) + "'>" + htmlEsc(name) + "</a></td><td class='r'>" + String((unsigned long)f.size()) + "</td>";
        h += "<td><a href='/del?f=" + urlEncode(full) + "' onclick=\"return confirm('Delete " + htmlEsc(name) + "?')\">delete</a></td></tr>";
        f = d.openNextFile();
    }
    h += "</table>";
    h += "<form method='POST' action='/up?dir=" + urlEncode(dir) + "' enctype='multipart/form-data'>"
         "<input type='file' name='f' multiple> <input type='submit' value='Upload to card'></form>";
    h += "<form method='GET' action='/mkdir'><input type='hidden' name='dir' value='" + htmlEsc(dir) + "'>"
         "<input name='name' placeholder='new folder'> <input type='submit' value='Create'></form>";
    h += "<p style='color:#888'>Use 8.3 names for the HP 200LX (e.g. FILE.TXT). Transfer to HP: AT*SEND=path</p></body></html>";
    server.send(200, "text/html", h);
}

void handleDownload() {
    if (!auth()) return;
    String p = argPath("f");
    File f = SD.open(p);
    if (!f || f.isDirectory()) { server.send(404, "text/plain", "File not found"); return; }
    String name = p.substring(p.lastIndexOf('/') + 1);
    server.sendHeader("Content-Disposition", "attachment; filename=\"" + name + "\"");
    server.streamFile(f, "application/octet-stream");
    f.close();
}

void handleDelete() {
    if (!auth()) return;
    String p = argPath("f");
    if (p == "/") { server.send(400, "text/plain", "Not allowed"); return; }
    File f = SD.open(p);
    bool dir = f && f.isDirectory();
    f.close();
    bool ok = dir ? SD.rmdir(p) : SD.remove(p);
    if (!ok) { server.send(500, "text/plain", dir ? "Cannot delete (directory not empty?)" : "Cannot delete"); return; }
    int s = p.lastIndexOf('/');
    redirectTo(s <= 0 ? String("/") : p.substring(0, s));
}

void handleMkdir() {
    if (!auth()) return;
    String dir = argPath("dir");
    String name = server.arg("name");
    name.trim();
    if (!name.length() || name.indexOf('/') >= 0 || name.indexOf("..") >= 0) { server.send(400, "text/plain", "Invalid name"); return; }
    SD.mkdir((dir == "/" ? String("") : dir) + "/" + name);
    redirectTo(dir);
}

void handleUploadDone() {
    if (!auth()) return;
    if (upError.length()) { server.send(500, "text/plain", upError); upError = ""; return; }
    redirectTo(argPath("dir"));
}

void handleUploadData() {
    HTTPUpload& u = server.upload();
    if (u.status == UPLOAD_FILE_START) {
        upError = "";
        if (!cfg.webPass.length() || !server.authenticate("lx", cfg.webPass.c_str())) { upError = "Not authorized"; return; }
        if (!Storage::ensure()) { upError = "No card"; return; }
        String name = u.filename;
        int s = name.lastIndexOf('/'); if (s >= 0) name = name.substring(s + 1);
        s = name.lastIndexOf('\\'); if (s >= 0) name = name.substring(s + 1);
        String dir = argPath("dir");
        String p = Storage::norm((dir == "/" ? String("") : dir) + "/" + name);
        if (!p.length()) { upError = "Invalid name"; return; }
        if (SD.exists(p)) SD.remove(p);
        upFile = SD.open(p, FILE_WRITE);
        if (!upFile) upError = "Cannot create " + p;
    } else if (u.status == UPLOAD_FILE_WRITE) {
        if (upFile && upFile.write(u.buf, u.currentSize) != u.currentSize) upError = "Write error (card full?)";
    } else if (u.status == UPLOAD_FILE_END || u.status == UPLOAD_FILE_ABORTED) {
        if (upFile) upFile.close();
    }
}

void task(void*) {
    bool started = false;
    for (;;) {
        if (cfg.webPass.length() && WiFi.isConnected()) {
            if (!started) { server.begin(); started = true; }
            server.handleClient();
            vTaskDelay(pdMS_TO_TICKS(2));
        } else vTaskDelay(pdMS_TO_TICKS(500));
    }
}
}

namespace WebFiles {

void begin() {
    server.on("/", HTTP_GET, handleList);
    server.on("/dl", HTTP_GET, handleDownload);
    server.on("/del", HTTP_GET, handleDelete);
    server.on("/mkdir", HTTP_GET, handleMkdir);
    server.on("/up", HTTP_POST, handleUploadDone, handleUploadData);
    xTaskCreatePinnedToCore(task, "web", 8192, nullptr, 2, nullptr, 1);
}

void printStatus(Print& p) {
    if (!cfg.webPass.length()) { p.print("WWW: disabled (AT*WEBPASS=\"password\")\r\n"); return; }
    p.print("WWW: http://" + (WiFi.isConnected() ? WiFi.localIP().toString() : String("?")) + "/ (user lx)\r\n");
}
}

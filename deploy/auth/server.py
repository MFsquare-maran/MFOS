#!/usr/bin/env python3
"""MFOS Login-Dienst.

Eigene Anmeldeseite, Sitzung als Cookie und echtes Abmelden fuer das Dashboard. Nur Standardbibliothek, keine Fremdpakete.
Der Web-Server (Caddy) fragt fuer jede Seite per forward_auth bei /auth/verify nach. Ohne gueltige Sitzung leitet dieser
Dienst auf /login um. Siehe deploy/README.md, Abschnitt «Anmeldung».

Sicherheit:
- Passwort wird beim Start mit scrypt gehasht, das Klartext-Passwort verschwindet aus der Umgebung. Vergleich in konstanter Zeit,
  auch bei falschem Benutzernamen wird gleich lange gerechnet.
- Sitzung: 32 zufaellige Bytes im Cookie (HttpOnly, Secure, SameSite=Strict), im Dienst nur als SHA-256 gespeichert.
  Abmelden loescht die Sitzung im Dienst. Ein Neustart des Dienstes meldet alle ab (Sitzungen liegen im Speicher).
- Sperre nach Fehlversuchen: 5 je Adresse in 15 Minuten, 30 insgesamt in 15 Minuten, jeweils 15 Minuten Pause. Jeder Fehlversuch
  kostet 1 s. Die Meldung verraet nie, ob Benutzer oder Passwort falsch war.
- Weiterleitung nach der Anmeldung nur auf Pfade dieser Seite (kein offener Redirect).
- Das Passwort wird nie protokolliert.
"""
import hashlib
import hmac
import html
import json
import os
import secrets
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, quote, urlparse

HERE = os.path.dirname(os.path.abspath(__file__))
STATIC = os.path.join(HERE, "static")
COOKIE = "mfos_session"
MAX_BODY = 4096

LOCK_WINDOW_S = 900          # 15 Minuten
LOCK_PER_IP = 5
LOCK_GLOBAL = 30
FAIL_DELAY_S = 1.0


def fail(msg):
    print("FEHLER: " + msg, file=sys.stderr, flush=True)
    sys.exit(1)


# ---------- Einstellungen ----------
USER = os.environ.get("DASHBOARD_USER", "")
PASSWORD = os.environ.get("DASHBOARD_PASSWORD", "")
if not USER:
    fail("DASHBOARD_USER fehlt")
if not PASSWORD:
    fail("DASHBOARD_PASSWORD fehlt")
if not (3 <= len(USER) <= 32) or not all(c.isalnum() or c in "._-" for c in USER):
    fail("DASHBOARD_USER muss 3 bis 32 Zeichen haben (Buchstaben, Ziffern, . _ -)")
if len(PASSWORD) < 20:
    fail("DASHBOARD_PASSWORD ist zu kurz (mindestens 20 Zeichen). Erzeuge eines mit tools/gen-secrets.sh")
if any(x in PASSWORD.lower() for x in ("change_me", "changeme", "password", "passwort")):
    fail("DASHBOARD_PASSWORD ist noch ein Platzhalter")
try:
    SESSION_HOURS = float(os.environ.get("AUTH_SESSION_HOURS", "12"))
except ValueError:
    fail("AUTH_SESSION_HOURS muss eine Zahl sein")
if not (0.1 <= SESSION_HOURS <= 168):
    fail("AUTH_SESSION_HOURS muss zwischen 0,1 und 168 liegen")
COOKIE_SECURE = os.environ.get("AUTH_COOKIE_SECURE", "true").lower() != "false"
PORT = int(os.environ.get("AUTH_PORT", "9091"))
BIND = os.environ.get("AUTH_BIND", "0.0.0.0")

# Passwort: nur der scrypt-Hash bleibt im Speicher
_SALT = secrets.token_bytes(16)


def _kdf(pw):
    return hashlib.scrypt(pw.encode("utf-8"), salt=_SALT, n=2 ** 14, r=8, p=1, dklen=32)


_PW_HASH = _kdf(PASSWORD)
_USER_B = USER.encode("utf-8")
PASSWORD = None
os.environ.pop("DASHBOARD_PASSWORD", None)

# ---------- Zustand ----------
_lock = threading.Lock()
_sessions = {}      # sha256(token) -> {"user":..., "exp": epoch}
_fails = {}         # ip -> [zeitstempel]
_fails_all = []     # [zeitstempel]


def _hash_token(tok):
    return hashlib.sha256(tok.encode("ascii", "ignore")).hexdigest()


def new_session():
    tok = secrets.token_urlsafe(32)
    with _lock:
        now = time.time()
        for k in [k for k, v in _sessions.items() if v["exp"] < now]:
            del _sessions[k]
        _sessions[_hash_token(tok)] = {"user": USER, "exp": now + SESSION_HOURS * 3600}
    return tok


def session_of(tok):
    if not tok:
        return None
    with _lock:
        s = _sessions.get(_hash_token(tok))
        if not s:
            return None
        if s["exp"] < time.time():
            _sessions.pop(_hash_token(tok), None)
            return None
        return dict(s)


def end_session(tok):
    if tok:
        with _lock:
            _sessions.pop(_hash_token(tok), None)


def retry_after(ip):
    """Sekunden bis zur naechsten erlaubten Anmeldung, 0 = erlaubt."""
    now = time.time()
    with _lock:
        recent = [t for t in _fails.get(ip, []) if now - t < LOCK_WINDOW_S]
        _fails[ip] = recent
        glob = [t for t in _fails_all if now - t < LOCK_WINDOW_S]
        _fails_all[:] = glob
        wait = 0
        if len(recent) >= LOCK_PER_IP:
            wait = max(wait, recent[0] + LOCK_WINDOW_S - now)
        if len(glob) >= LOCK_GLOBAL:
            wait = max(wait, glob[0] + LOCK_WINDOW_S - now)
        return int(wait) + 1 if wait > 0 else 0


def note_fail(ip):
    now = time.time()
    with _lock:
        _fails.setdefault(ip, []).append(now)
        _fails_all.append(now)
        if len(_fails) > 2000:                         # Speicher begrenzen
            for k in list(_fails)[:500]:
                _fails.pop(k, None)


def note_ok(ip):
    with _lock:
        _fails.pop(ip, None)


def check_credentials(user, pw):
    # immer beide Teile rechnen, damit die Zeit nichts verraet
    h = _kdf(pw)
    ok_pw = hmac.compare_digest(h, _PW_HASH)
    ok_user = hmac.compare_digest(user.encode("utf-8"), _USER_B)
    return ok_pw and ok_user


def safe_next(n):
    """Nur Pfade dieser Seite, nie auf eine fremde Adresse."""
    if not n or len(n) > 300:
        return "/"
    if not n.startswith("/") or n.startswith("//") or "\\" in n or any(ord(c) < 32 for c in n):
        return "/"
    if n.startswith("/login") or n.startswith("/auth/"):
        return "/"
    return n


# ---------- Seiten ----------
def _read(name):
    with open(os.path.join(STATIC, name), "rb") as f:
        return f.read()


LOGIN_TPL = _read("login.html").decode("utf-8")
STATIC_FILES = {
    "login.css": "text/css; charset=utf-8",
    "login.js": "application/javascript; charset=utf-8",
    "logo.svg": "image/svg+xml",
    "background.jpg": "image/jpeg",
    "background.webp": "image/webp",
    "background.png": "image/png",
}


def render_login(next_path, error="", user=""):
    box = ""
    if error:
        box = '<div class="err" role="alert">' + html.escape(error) + "</div>"
    return (LOGIN_TPL.replace("{{ERROR}}", box)
            .replace("{{NEXT}}", html.escape(next_path, quote=True))
            .replace("{{USER}}", html.escape(user, quote=True))).encode("utf-8")


class Handler(BaseHTTPRequestHandler):
    server_version = "MFOS-Login"
    sys_version = ""
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):                 # eigene, knappe Protokollierung (nie mit Passwoertern)
        pass

    def log(self, text):
        print(time.strftime("%Y-%m-%d %H:%M:%S") + " " + text, flush=True)

    # ---- Hilfen ----
    def client_ip(self):
        xff = self.headers.get("X-Forwarded-For", "")
        ip = xff.split(",")[0].strip() if xff else self.client_address[0]
        return ip[:64] or "?"

    def cookie_token(self):
        raw = self.headers.get("Cookie", "")
        for part in raw.split(";"):
            k, _, v = part.strip().partition("=")
            if k == COOKIE:
                return v
        return ""

    def send(self, code, body=b"", ctype="text/html; charset=utf-8", headers=None, cache=False):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "public, max-age=300" if cache else "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header("Referrer-Policy", "no-referrer")
        for k, v in (headers or {}).items():
            self.send_header(k, v)
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)

    def redirect(self, location, code=303, headers=None):
        h = {"Location": location}
        h.update(headers or {})
        self.send(code, b"", headers=h)

    def set_cookie(self, tok, max_age):
        parts = ["%s=%s" % (COOKIE, tok), "Path=/", "HttpOnly", "SameSite=Strict", "Max-Age=%d" % max_age]
        if COOKIE_SECURE:
            parts.append("Secure")
        return "; ".join(parts)

    def same_origin(self):
        sfs = self.headers.get("Sec-Fetch-Site")
        return sfs is None or sfs in ("same-origin", "none")

    # ---- GET ----
    def do_HEAD(self):
        self.do_GET()

    def do_GET(self):
        u = urlparse(self.path)
        p = u.path
        if p == "/auth/healthz":
            return self.send(200, b"ok", "text/plain; charset=utf-8")
        if p == "/auth/verify":
            return self.verify()
        if p == "/auth/me":
            s = session_of(self.cookie_token())
            if not s:
                return self.send(401, b'{"error":"nicht angemeldet"}', "application/json")
            body = json.dumps({"user": s["user"], "expires": int(s["exp"])}).encode()
            return self.send(200, body, "application/json")
        if p == "/login":
            q = parse_qs(u.query)
            nxt = safe_next((q.get("next") or [""])[0])
            if session_of(self.cookie_token()):
                return self.redirect(nxt, 302)
            return self.send(200, render_login(nxt))
        if p.startswith("/auth/static/"):
            name = p[len("/auth/static/"):]
            if name in STATIC_FILES:
                try:
                    return self.send(200, _read(name), STATIC_FILES[name], cache=True)
                except OSError:
                    pass
            return self.send(404, b"nicht gefunden", "text/plain; charset=utf-8")
        return self.send(404, b"nicht gefunden", "text/plain; charset=utf-8")

    def verify(self):
        s = session_of(self.cookie_token())
        if s:
            return self.send(200, b"", headers={"X-Auth-User": s["user"]})
        # keine Sitzung: Seitenaufrufe im Browser gehen auf die Anmeldeseite, alles andere bekommt 401
        wants_html = "text/html" in self.headers.get("Accept", "")
        if wants_html and self.headers.get("X-Forwarded-Method", "GET") in ("GET", "HEAD"):
            nxt = safe_next(self.headers.get("X-Forwarded-Uri", "/"))
            loc = "/login" + ("?next=" + quote(nxt, safe="/") if nxt != "/" else "")
            return self.redirect(loc, 302)
        return self.send(401, b'{"error":"nicht angemeldet"}', "application/json")

    # ---- POST ----
    def read_form(self):
        try:
            n = int(self.headers.get("Content-Length", "0"))
        except ValueError:
            n = 0
        if n <= 0 or n > MAX_BODY:
            return None
        raw = self.rfile.read(n).decode("utf-8", "replace")
        return {k: v[0] for k, v in parse_qs(raw, keep_blank_values=True).items()}

    def do_POST(self):
        p = urlparse(self.path).path
        if p == "/login":
            return self.login()
        if p == "/auth/logout":
            return self.logout()
        return self.send(404, b"nicht gefunden", "text/plain; charset=utf-8")

    def login(self):
        ip = self.client_ip()
        form = self.read_form()
        if form is None or not self.same_origin():
            return self.send(400, render_login("/", "Ungueltige Anfrage."))
        nxt = safe_next(form.get("next", "/"))
        user = (form.get("user", "") or "")[:64]
        wait = retry_after(ip)
        if wait:
            self.log("Anmeldung gesperrt (%s), noch %d s" % (ip, wait))
            mins = max(1, (wait + 59) // 60)
            return self.send(429, render_login(nxt, "Zu viele Fehlversuche. Bitte in %d Minute%s erneut versuchen." % (mins, "" if mins == 1 else "n"), user),
                             headers={"Retry-After": str(wait)})
        pw = (form.get("password", "") or "")[:256]
        if check_credentials(user, pw):
            note_ok(ip)
            tok = new_session()
            self.log("Anmeldung erfolgreich (%s)" % ip)
            return self.redirect(nxt, 303, {"Set-Cookie": self.set_cookie(tok, int(SESSION_HOURS * 3600))})
        note_fail(ip)
        self.log("Anmeldung FEHLGESCHLAGEN (%s)" % ip)
        time.sleep(FAIL_DELAY_S)
        return self.send(401, render_login(nxt, "Anmeldung fehlgeschlagen.", user))

    def logout(self):
        # Schutz vor Seitenfaelschung: eigener Kopf (kann eine fremde Seite nicht setzen) und gleicher Ursprung
        if self.headers.get("X-Requested-With") != "mfos" or not self.same_origin():
            return self.send(403, b'{"error":"nicht erlaubt"}', "application/json")
        tok = self.cookie_token()
        s = session_of(tok)
        end_session(tok)
        self.log("Abgemeldet (%s)%s" % (self.client_ip(), "" if s else " ohne Sitzung"))
        return self.send(200, b'{"ok":true}', "application/json", {"Set-Cookie": self.set_cookie("", 0)})


def main():
    srv = ThreadingHTTPServer((BIND, PORT), Handler)
    srv.daemon_threads = True
    print("Login-Dienst startet auf %s:%d (Benutzer: %s, Sitzung %.1f h, Cookie Secure: %s)" % (BIND, PORT, USER, SESSION_HOURS, COOKIE_SECURE), flush=True)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()

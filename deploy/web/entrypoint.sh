#!/bin/sh
# Startet Caddy. Die Anmeldung macht der Login-Dienst (Dienst «auth»), hier gibt es keine Passwoerter mehr.
set -eu

echo "Web-Server startet (Klartext hinter dem Reverse Proxy, Anmeldung ueber den Dienst auth)"
exec caddy run --config /etc/caddy/Caddyfile --adapter caddyfile

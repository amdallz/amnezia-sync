import hashlib
import json
import os
from datetime import datetime
from http.server import BaseHTTPRequestHandler, HTTPServer

STORAGE_FILE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "sync_storage.json")


def load_storage():
    if os.path.exists(STORAGE_FILE):
        try:
            with open(STORAGE_FILE, "r", encoding="utf-8") as f:
                return json.load(f)
        except Exception:
            pass
    return {"accounts": {}, "configs": {}}


def save_storage(data):
    with open(STORAGE_FILE, "w", encoding="utf-8") as f:
        json.dump(data, f, ensure_ascii=False, indent=2)


def merge_configs(existing_json_str, incoming_json_str):
    if not existing_json_str:
        return incoming_json_str
    if not incoming_json_str:
        return existing_json_str

    try:
        existing = json.loads(existing_json_str)
        incoming = json.loads(incoming_json_str)
    except Exception:
        return incoming_json_str or existing_json_str

    merged = dict(existing)
    for key, val in incoming.items():
        if key not in ("Servers/serversList", "custom_servers"):
            merged[key] = val

    def _parse_server_list(cfg):
        raw = cfg.get("Servers/serversList")
        if isinstance(raw, list):
            return raw
        if isinstance(raw, str) and raw.strip():
            try:
                parsed = json.loads(raw)
                if isinstance(parsed, list):
                    return parsed
            except Exception:
                pass
        return []

    amnezia_servers = {}
    for srv in _parse_server_list(existing) + _parse_server_list(incoming):
        if not isinstance(srv, dict):
            continue
        srv_key = f"{srv.get('hostName', '')}:{srv.get('port', '')}:{srv.get('description', '')}"
        if srv_key:
            amnezia_servers[srv_key] = srv

    if amnezia_servers:
        merged["Servers/serversList"] = json.dumps(list(amnezia_servers.values()), ensure_ascii=False)

    servers_by_id = {}
    for srv in existing.get("custom_servers", []):
        srv_id = srv.get("id")
        if srv_id:
            servers_by_id[srv_id] = srv

    for srv in incoming.get("custom_servers", []):
        srv_id = srv.get("id")
        if not srv_id:
            continue
        prev = servers_by_id.get(srv_id)
        if not prev or srv.get("addedAt", 0) >= prev.get("addedAt", 0):
            servers_by_id[srv_id] = srv

    if servers_by_id:
        merged["custom_servers"] = list(servers_by_id.values())

    return json.dumps(merged, ensure_ascii=False)


class SyncHandler(BaseHTTPRequestHandler):
    def _send_json(self, status_code, payload):
        data = json.dumps(payload, ensure_ascii=False).encode("utf-8")
        self.send_response(status_code)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Access-Control-Allow-Origin", "*")
        self.send_header("Access-Control-Allow-Methods", "GET, POST, OPTIONS")
        self.send_header("Access-Control-Allow-Headers", "Content-Type, Authorization")
        self.end_headers()
        self.wfile.write(data)

    def do_OPTIONS(self):
        self._send_json(200, {"status": "ok"})

    def do_POST(self):
        content_length = int(self.headers.get("Content-Length", 0))
        body = self.rfile.read(content_length).decode("utf-8") if content_length > 0 else "{}"
        try:
            req_data = json.loads(body)
        except Exception:
            self._send_json(400, {"error": "Invalid JSON"})
            return

        storage = load_storage()

        if self.path == "/api/v1/auth/login":
            email = req_data.get("email", "").strip().lower()
            password = req_data.get("password", "")

            if not email or not password:
                self._send_json(400, {"error": "Email and password required"})
                return

            password_hash = hashlib.sha256(password.encode("utf-8")).hexdigest()
            existing_account = storage["accounts"].get(email)

            if existing_account and existing_account["password_hash"] != password_hash:
                self._send_json(401, {"error": "Неверный пароль для данного аккаунта"})
                return

            token = hashlib.sha256(f"{email}:{password_hash}".encode("utf-8")).hexdigest()
            if not existing_account:
                storage["accounts"][email] = {
                    "email": email,
                    "password_hash": password_hash,
                    "token": token,
                    "created_at": datetime.now().isoformat(),
                }
                save_storage(storage)

            print(f"[{datetime.now().strftime('%H:%M:%S')}] User logged in: {email}")
            self._send_json(200, {
                "token": token,
                "email": email,
                "status": "authenticated",
            })
            return

        if self.path == "/api/v1/sync/settings":
            auth_header = self.headers.get("Authorization", "")
            token = auth_header.replace("Bearer ", "").strip()

            account_email = None
            for email_key, acc in storage["accounts"].items():
                if acc.get("token") == token:
                    account_email = email_key
                    break

            if not account_email:
                self._send_json(401, {"error": "Недействительный или истекший токен авторизации"})
                return

            client_config = req_data.get("config", "")
            existing_config = storage["configs"].get(account_email, "")
            merged_config = merge_configs(existing_config, client_config)
            storage["configs"][account_email] = merged_config
            save_storage(storage)

            srv_count = 0
            try:
                srv_count = len(json.loads(merged_config).get("custom_servers", []))
            except Exception:
                pass

            print(f"[{datetime.now().strftime('%H:%M:%S')}] Synced {srv_count} servers for {account_email}")
            self._send_json(200, {
                "status": "synced",
                "email": account_email,
                "timestamp": datetime.now().isoformat(),
                "config": merged_config,
            })
            return

        self._send_json(404, {"error": "Not Found"})


def run_server(port=8080):
    server = HTTPServer(("0.0.0.0", port), SyncHandler)
    print(f"Amnezia Sync Server running at http://0.0.0.0:{port}/ (storage: {STORAGE_FILE})")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\nServer stopped.")


if __name__ == "__main__":
    run_server()

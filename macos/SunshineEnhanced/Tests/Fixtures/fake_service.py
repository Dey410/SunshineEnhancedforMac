#!/usr/bin/python3 -I
"""A stand-in for Sunshine Enhanced's service, for tests and for trying the app without streaming.

It speaks the native app's protocol (src/platform/macos/native_host.h) on the socket named by
--native-host-fd: it reads the app's token, serves a small HTTPS API on 127.0.0.1 with a fresh
self-signed certificate, and answers with the ready line. It answers only requests that carry the
token, and exits when the app closes the socket or sends SIGTERM.

Environment:
  FAKE_SERVICE_LOG     a file to append each request to, as "METHOD /path STATUS"
  FAKE_SERVICE_EVENTS  events to send after starting, as "type:name@seconds,...", such as
                       "stream_stopped:Desktop@2"
"""

import hashlib
import http.server
import io
import json
import os
import signal
import ssl
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse
import zipfile

RESTART_KEYS = {'port', 'address_family', 'upnp', 'pkey', 'cert', 'usb_wired_streaming_enabled'}

state_lock = threading.Lock()
config = {
    'sunshine_name': 'Fake Service',
    'locale': '',
    'stream_audio': 'enabled',
    'stream_mic': 'enabled',
    'usb_wired_streaming_enabled': 'disabled',
    'address_family': 'ipv4',
    'port': '47989',
    'min_log_level': 'info',
    'dd_virtual_display_scale': '0',
    'hevc_mode': '0',
    'av1_mode': '0',
    'max_bitrate': '0',
    'minimum_fps_target': '20',
    'virtual_display_keep_while_paused': 'enabled',
    'dd_paused_virtual_display_timeout_secs': '7200',
    'lid_close_ends_streams': 'enabled',
    'display_off_on_client_disconnect': 'disabled',
    'upnp': 'disabled',
    'enable_pairing': 'enabled',
    'enable_discovery': 'enabled',
    'native_pen_touch': 'enabled',
    'audio_sink': '',
    'audio_format': 'opus',
    'high_quality_audio': 'disabled',
    'keep_sink_default': 'enabled',
    'vt_realtime': 'enabled',
    'vt_coder': 'auto',
    'vt_software': 'auto',
    'fec_percentage': '20',
    'host_adaptive_pacing': 'disabled',
    'lan_encryption_mode': '0',
    'wan_encryption_mode': '1',
    'external_ip': '',
    'high_resolution_scrolling': 'enabled',
    'mouse': 'enabled',
    'keyboard': 'enabled',
    'controller': 'enabled',
}
active = [{
    'uuid': 's1', 'client_uuid': 'c1', 'client_name': 'iPad Pro', 'app_name': 'Desktop', 'width': 2752, 'height': 2064,
    'target_fps': 120, 'codec': 'HEVC', 'hdr': False, 'yuv444': False, 'uptime_seconds': 2520,
    'actual_fps': 119.6, 'actual_bitrate_kbps': 48211, 'encode_latency_ms': 4.1,
    'frame_interval_jitter_ms': 1.4, 'client_reported_losses': 0, 'idr_requests': 0,
    'connection_path': 'usb', 'layout': 'extended', 'display_scale': 200,
    'client_address': '169.254.1.2', 'mic_active': True,
}]
paused_state = {'paused': False, 'appName': ''}
clients = [
    {'name': 'iPad Pro', 'uuid': 'c1', 'connected': True, 'paired_at': 1764700000, 'perm': 119480064, 'enabled': True, 'allow_sleep': True, 'prefer_10bit_sdr': False, 'virtual_display_layout': ''},
    {'name': 'iPhone', 'uuid': 'c2', 'connected': False, 'paired_at': 1764750000, 'perm': 119480064, 'enabled': True, 'allow_sleep': False, 'prefer_10bit_sdr': False, 'virtual_display_layout': 'extended'},
]
display_layout = {
    'version': 1,
    'placements': {
        'c1': {'anchor_kind': 'physical', 'anchor_id': '1', 'edge': 'right', 'alignment': 'center', 'gap_px': 0},
    },
}
deleted_sessions = set()
BUILTIN_DESKTOP_APPS = [
    {'uuid': 'app-desktop-auto', 'name': 'Desktop', 'virtual-display-layout': 'automatic'},
    {'uuid': 'app-desktop-extend', 'name': 'Desktop · Extend', 'virtual-display-layout': 'extended'},
    {'uuid': 'app-desktop-replace', 'name': 'Desktop · Replace', 'virtual-display-layout': 'exclusive'},
]
apps = [dict(a) for a in BUILTIN_DESKTOP_APPS]
next_app_id = 1
permissions = {
    'screen_recording': 'granted',
    'accessibility': 'granted',
    'system_audio': 'system_managed',
    'local_network': 'granted',
}
fake_logs = [
    '[2026-12-05 20:00:00.123]: Info: Sunshine Enhanced fake service started',
    '[2026-12-05 20:00:01.456]: Info: Listening on 127.0.0.1:47989',
    '[2026-12-05 20:00:05.789]: Info: Client iPad Pro connected (2752x2064 @ 120 Hz HEVC)',
]


def history(client_uuid=''):
    now = int(time.time())
    ended = [{
        'uuid': f'h{index}', 'client_uuid': 'c1' if index % 2 else 'c2',
        'client_name': 'iPad Pro' if index % 2 else 'iPhone', 'app_name': 'Desktop',
        'width': 2752, 'height': 2064, 'target_fps': 120, 'codec': 'HEVC', 'hdr': False, 'yuv444': False,
        'verdict': 'degraded' if index == 2 else 'healthy',
        'connection_path': 'usb' if index % 2 else 'neighbor',
        'layout': 'extended', 'display_scale': 200,
        'client_address': '169.254.1.2' if index % 2 else '192.168.1.50',
        'start_time_unix': now - index * 86400 // 2, 'end_time_unix': now - index * 86400 // 2 + 3000,
        'duration_seconds': 3000,
    } for index in range(1, 7) if f'h{index}' not in deleted_sessions]
    running = [{'uuid': s['uuid'], 'client_uuid': s.get('client_uuid', ''), 'client_name': s['client_name'],
                'app_name': s['app_name'], 'connection_path': s.get('connection_path', ''),
                'layout': s.get('layout', ''), 'display_scale': s.get('display_scale', 0),
                'client_address': s.get('client_address', ''),
                'start_time_unix': now - s['uptime_seconds'], 'end_time_unix': None} for s in active]
    combined = running + ended
    if client_uuid:
        return [s for s in combined if s.get('client_uuid') == client_uuid]
    return combined


def session_samples():
    now = int(time.time())
    return [{
        'timestamp_unix': now - (29 - i) * 2,
        'actual_fps': 119.5 + (i % 3) * 0.2,
        'actual_bitrate_kbps': 46000 + (i % 5) * 800,
        'encode_latency_ms': 3.8 + (i % 4) * 0.3,
        'frame_interval_jitter_ms': 1.2 + (i % 3) * 0.3,
        'client_reported_losses': 0,
        'host_cpu_percent': 16.5 + (i % 4),
        'host_gpu_percent': 38.0 + (i % 5),
    } for i in range(30)]


class Handler(http.server.BaseHTTPRequestHandler):
    token = ''
    log_path = None

    def log_message(self, format, *args):
        pass

    def reply_bytes(self, status, data, content_type):
        self.send_response(status)
        self.send_header('Content-Type', content_type)
        self.send_header('Content-Length', str(len(data)))
        self.end_headers()
        self.wfile.write(data)
        if self.log_path:
            with open(self.log_path, 'a') as log:
                log.write(f'{self.command} {urllib.parse.urlsplit(self.path).path} {status}\n')

    def reply(self, status, body):
        self.reply_bytes(status, json.dumps(body).encode(), 'application/json')

    def body(self):
        length = int(self.headers.get('Content-Length') or 0)
        return json.loads(self.rfile.read(length) or b'{}')

    def route(self):
        if self.headers.get('Authorization') != f'Bearer {self.token}':
            return 401, {'status': False, 'error': 'Unauthorized'}, 'application/json'
        path = urllib.parse.urlsplit(self.path).path
        with state_lock:
            if self.command == 'GET' and path == '/api/session/status':
                return 200, {
                    'status': True,
                    'activeSessions': len(active),
                    'appRunning': bool(active) or paused_state['paused'],
                    'paused': paused_state['paused'],
                    'appName': active[0]['app_name'] if active else paused_state['appName'],
                }, 'application/json'
            if self.command == 'GET' and path == '/api/history/sessions/active':
                return 200, {'status': True, 'sessions': active}, 'application/json'
            if self.command == 'GET' and path == '/api/history/sessions':
                qs = urllib.parse.parse_qs(urllib.parse.urlsplit(self.path).query)
                client_uuid = qs.get('client_uuid', [''])[0]
                return 200, {'status': True, 'sessions': history(client_uuid)}, 'application/json'
            if self.command == 'GET' and path.startswith('/api/history/sessions/'):
                uuid = path.rsplit('/', 1)[-1]
                summary = next((s for s in history() if s['uuid'] == uuid), {'uuid': uuid})
                return 200, dict(summary, status=True, samples=session_samples()), 'application/json'
            if self.command == 'DELETE' and path.startswith('/api/history/sessions/'):
                uuid = path.rsplit('/', 1)[-1]
                deleted_sessions.add(uuid)
                return 200, {'status': 'ok', 'uuid': uuid}, 'application/json'
            if self.command == 'GET' and path == '/api/host/stats':
                return 200, {'cpu_percent': 18.4, 'gpu_percent': 41.2, 'ram_percent': 54.0}, 'application/json'
            if self.command == 'GET' and path == '/api/host/info':
                return 200, {
                    'status': True,
                    'cpu_model': 'Apple M4 Max',
                    'gpu_model': 'Apple M4 Max',
                    'cpu_logical_cores': 16,
                    'ram_total_bytes': 68719476736,
                    'net_interface': 'en0',
                    'net_link_speed_mbps': 1000,
                }, 'application/json'
            if self.command == 'GET' and path == '/api/updates/status':
                return 200, {
                    'status': True,
                    'current_version': '0.0.0-fake',
                    'checking': False,
                    'latest_release': None,
                    'latest_prerelease': None,
                    'last_check': 'ok',
                }, 'application/json'
            if self.command == 'GET' and path == '/api/clients/list':
                return 200, {'status': True, 'named_certs': clients}, 'application/json'
            if self.command == 'GET' and path == '/api/clients/display-layout':
                return 200, {
                    'status': True, 'version': 1, 'layout': display_layout,
                    'nodes': [{'id': '1', 'label': 'Built-in Display', 'kind': 'physical', 'active': True, 'primary': True}],
                }, 'application/json'
            if self.command == 'PUT' and path == '/api/clients/display-layout':
                payload = self.body()
                display_layout['placements'] = payload.get('placements', {})
                return 200, {
                    'status': True, 'version': 1, 'layout': display_layout,
                    'nodes': [{'id': '1', 'label': 'Built-in Display', 'kind': 'physical', 'active': True, 'primary': True}],
                }, 'application/json'
            if self.command == 'GET' and path == '/api/apps':
                return 200, {'status': True, 'apps': apps}, 'application/json'
            if self.command == 'POST' and path == '/api/apps':
                global next_app_id
                payload = self.body()
                index = payload.pop('index', -1)
                if not payload.get('uuid'):
                    payload['uuid'] = f'app-custom-{next_app_id}'
                    next_app_id += 1
                if isinstance(index, int) and 0 <= index < len(apps):
                    apps[index] = payload
                else:
                    apps.append(payload)
                return 200, {'status': True}, 'application/json'
            if self.command == 'POST' and path == '/api/apps/delete':
                payload = self.body()
                target_uuid = payload.get('uuid')
                target_index = payload.get('index')
                if target_uuid:
                    before = len(apps)
                    apps[:] = [a for a in apps if a.get('uuid') != target_uuid]
                    if len(apps) < before:
                        return 200, {'status': True}, 'application/json'
                if isinstance(target_index, int) and 0 <= target_index < len(apps):
                    apps.pop(target_index)
                    return 200, {'status': True}, 'application/json'
                return 200, {'status': False}, 'application/json'
            if self.command == 'POST' and path == '/api/apps/reorder':
                order = self.body().get('order', [])
                by_uuid = {a.get('uuid'): a for a in apps if a.get('uuid')}
                reordered = [by_uuid[u] for u in order if u in by_uuid]
                seen = set(order)
                reordered.extend(a for a in apps if a.get('uuid') not in seen)
                apps[:] = reordered
                return 200, {'status': True}, 'application/json'
            if self.command == 'POST' and path == '/api/apps/system/desktop/restore':
                existing_names = {a.get('name') for a in apps}
                existing_layouts = {a.get('virtual-display-layout') for a in apps if 'Desktop' in str(a.get('name', ''))}
                inserted = 0
                for builtin in BUILTIN_DESKTOP_APPS:
                    if builtin['name'] not in existing_names and builtin['virtual-display-layout'] not in existing_layouts:
                        apps.insert(inserted, dict(builtin))
                        inserted += 1
                return 200, {'status': True}, 'application/json'
            if self.command == 'POST' and path == '/api/otp':
                payload = self.body()
                if len(str(payload.get('passphrase', ''))) < 4:
                    return 400, {'status': False, 'error': 'Passphrase too short'}, 'application/json'
                return 200, {'status': True, 'otp': '7391', 'ip': '192.168.1.20', 'name': config['sunshine_name']}, 'application/json'
            if self.command == 'GET' and path == '/api/macos/permissions':
                return 200, dict(permissions, status=True), 'application/json'
            if self.command == 'GET' and path == '/api/config':
                return 200, dict(config, status=True, platform='macos', version='0.0.0-fake'), 'application/json'
            if self.command == 'GET' and path == '/api/logs':
                return 200, ('\n'.join(fake_logs) + '\n').encode(), 'text/plain; charset=utf-8'
            if self.command == 'GET' and path == '/api/logs/export':
                buf = io.BytesIO()
                with zipfile.ZipFile(buf, 'w', zipfile.ZIP_DEFLATED) as zf:
                    zf.writestr('sunshine.log', '\n'.join(fake_logs) + '\n')
                return 200, buf.getvalue(), 'application/zip'
            if self.command == 'PATCH' and path == '/api/config':
                changes = self.body()
                config.update({key: str(value) for key, value in changes.items()})
                restart = bool(RESTART_KEYS & changes.keys())
                return 200, {'status': True, 'appliedNow': not restart and not active,
                             'deferred': not restart and bool(active), 'restartRequired': restart}, 'application/json'
            if self.command == 'POST' and path == '/api/clients/disconnect':
                uuid = self.body().get('uuid')
                names = {c['name'] for c in clients if c['uuid'] == uuid}
                active[:] = [s for s in active if s['client_name'] not in names]
                for c in clients:
                    if c['uuid'] == uuid:
                        c['connected'] = False
                return 200, {'status': True}, 'application/json'
            if self.command == 'POST' and path == '/api/apps/close':
                active.clear()
                paused_state['paused'] = False
                paused_state['appName'] = ''
                return 200, {'status': True}, 'application/json'
            if self.command == 'POST' and path == '/api/pin':
                payload = self.body()
                if len(str(payload.get('pin', ''))) == 4:
                    clients.append({
                        'name': payload.get('name') or 'New Device',
                        'uuid': f'c{len(clients) + 1}',
                        'connected': False,
                        'perm': 119480064,
                        'virtual_display_layout': '',
                    })
                    return 200, {'status': True}, 'application/json'
                return 200, {'status': False}, 'application/json'
            if self.command == 'POST' and path == '/api/clients/update':
                payload = self.body()
                for c in clients:
                    if c['uuid'] == payload.get('uuid'):
                        c.update(payload)
                        overrides = payload.get('config_overrides')
                        if isinstance(overrides, dict) and 'dd_virtual_display_scale' in overrides:
                            try:
                                scale = int(str(overrides['dd_virtual_display_scale']))
                                for s in active:
                                    if s.get('client_uuid') == c['uuid']:
                                        s['display_scale'] = scale
                            except ValueError:
                                pass
                        return 200, {'status': True}, 'application/json'
                return 200, {'status': False}, 'application/json'
            if self.command == 'POST' and path == '/api/clients/unpair':
                uuid = self.body().get('uuid')
                clients[:] = [c for c in clients if c['uuid'] != uuid]
                return 200, {'status': True}, 'application/json'
            if self.command == 'POST' and path == '/api/clients/unpair-all':
                clients.clear()
                active.clear()
                return 200, {'status': True}, 'application/json'
            if self.command == 'POST' and path == '/api/session/bitrate':
                payload = self.body()
                kbps = int(payload.get('bitrate_kbps', 0))
                target_uuid = payload.get('client_uuid', '')
                updated = 0
                for s in active:
                    if not target_uuid or s.get('client_uuid') == target_uuid:
                        s['actual_bitrate_kbps'] = kbps
                        updated += 1
                return 200, {'status': True, 'sessions_updated': updated, 'applied_kbps': kbps}, 'application/json'
            if self.command == 'POST' and path == '/api/session/idr':
                for s in active:
                    s['idr_requests'] = int(s.get('idr_requests', 0)) + 1
                return 200, {'status': True}, 'application/json'
            if self.command == 'POST' and path == '/api/restart':
                return 200, {'status': True}, 'application/json'
        return 404, {'status': False, 'error': 'Not found'}, 'application/json'

    def handle_one(self):
        status, body, content_type = self.route()
        if isinstance(body, bytes):
            self.reply_bytes(status, body, content_type)
        else:
            self.reply(status, body)

    do_GET = do_POST = do_PATCH = do_PUT = do_DELETE = handle_one


def make_certificate(folder):
    key, cert = os.path.join(folder, 'key.pem'), os.path.join(folder, 'cert.pem')
    subprocess.run(['/usr/bin/openssl', 'req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-keyout', key, '-out', cert,
                    '-days', '1', '-subj', '/CN=localhost'], check=True, capture_output=True)
    with open(cert) as file:
        der = ssl.PEM_cert_to_DER_cert(file.read())
    return key, cert, hashlib.sha256(der).hexdigest()


def read_line(fd):
    data = b''
    while not data.endswith(b'\n'):
        chunk = os.read(fd, 1)
        if not chunk:
            return None
        data += chunk
    return data.decode()


def main():
    fd = 3
    for arg in sys.argv[1:]:
        if arg.startswith('--native-host-fd='):
            fd = int(arg.split('=', 1)[1])
    line = read_line(fd)
    token = json.loads(line).get('token', '') if line else ''
    if not token:
        print('fake service: no token', file=sys.stderr)
        return 1

    with tempfile.TemporaryDirectory() as folder:
        key, cert, fingerprint = make_certificate(folder)
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(cert, key)
        Handler.token = token
        Handler.log_path = os.environ.get('FAKE_SERVICE_LOG')
        server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler)
        server.socket = context.wrap_socket(server.socket, server_side=True)
        threading.Thread(target=server.serve_forever, daemon=True).start()

        send_lock = threading.Lock()

        def send(message):
            with send_lock:
                os.write(fd, (json.dumps(message) + '\n').encode())

        stop = threading.Event()
        signal.signal(signal.SIGTERM, lambda *_: stop.set())
        signal.signal(signal.SIGINT, lambda *_: stop.set())

        def watch_socket():
            while os.read(fd, 1024):
                pass
            stop.set()

        threading.Thread(target=watch_socket, daemon=True).start()

        send({'type': 'ready', 'https_port': server.server_address[1], 'cert_sha256': fingerprint})

        def send_events():
            start = time.monotonic()
            for item in filter(None, os.environ.get('FAKE_SERVICE_EVENTS', '').split(',')):
                event, _, delay = item.partition('@')
                kind, _, name = event.partition(':')
                time.sleep(max(0.0, start + float(delay or 0) - time.monotonic()))
                if kind == 'stream_stopped':
                    with state_lock:
                        active.clear()
                send({'type': kind, 'name': name})

        threading.Thread(target=send_events, daemon=True).start()

        while not stop.wait(0.2):
            pass
        server.shutdown()
    return 0


if __name__ == '__main__':
    sys.exit(main())

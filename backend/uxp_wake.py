"""Loopback doorbell. PluginData remains the only command and receipt channel."""
import asyncio
import logging
import secrets
import threading

from tornado import websocket


class UxpWake:
    def __init__(self):
        self._lock = threading.Lock()
        self._clients = {}

    def attach(self, client):
        key = secrets.token_hex(16)
        with self._lock:
            if len(self._clients) >= 4:
                return None
            self._clients[key] = (asyncio.get_running_loop(), client)
        return key

    def detach(self, key):
        with self._lock:
            self._clients.pop(key, None)

    def notify(self, key, signal):
        # Worker threads never write to Tornado streams. Only an ID echoed
        # through the selected plugin's local heartbeat can address a client.
        if not isinstance(key, str) or signal not in ('!', '?'):
            return
        with self._lock:
            entry = self._clients.get(key)
        if entry:
            loop, client = entry
            loop.call_soon_threadsafe(client.ring, signal)


class UxpWakeHandler(websocket.WebSocketHandler):
    key = None

    def check_origin(self, origin):
        return origin in ('null', 'file://', 'uxp://com.15100px.menu.offline-probe')

    def open(self):
        if self.request.remote_ip == '127.0.0.1' and self.request.host == 'localhost:15151':
            self.key = self.application.uxp_wake.attach(self)
        if not self.key:
            self.close(1008)
            return
        self.set_nodelay(True)
        self.ring(self.key)

    def ring(self, message):
        if not self.key:
            return
        try:
            self.write_message(message).add_done_callback(self._sent)
        except websocket.WebSocketClosedError:
            self.close()

    def _sent(self, future):
        if not future.cancelled() and future.exception() is not None:
            logging.debug('UXP wake disconnected')
            self.close()

    def on_message(self, message):
        self.close(1008)

    def on_close(self):
        if self.key:
            self.application.uxp_wake.detach(self.key)
            self.key = None

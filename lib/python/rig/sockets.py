# SPDX-License-Identifier: Apache-2.0
"""Reusable socket workers with explicit start and stop lifetimes."""

import socket
import threading


class StreamListener:
    """Accept stream connections and retain them until stop()."""

    def __init__(self, family, address, *, endpoint=None, socket_factory=None,
                 thread_factory=None):
        self.family = family
        self.address = address
        self.endpoint = endpoint if endpoint is not None else str(address)
        self.socket_factory = socket_factory or socket.socket
        self.thread_factory = thread_factory or threading.Thread
        self.listener = None
        self.connections = []
        self.thread = None
        self.running = False
        self.error = None

    def start(self):
        try:
            self.listener = self.socket_factory(self.family, socket.SOCK_STREAM)
            self.listener.bind(self.address)
            self.listener.listen(socket.SOMAXCONN)
            self.listener.settimeout(0.1)
            self.running = True
            self.thread = self.thread_factory(target=self._accept, daemon=True)
            self.thread.start()
        except Exception as error:
            self.running = False
            if self.listener is not None:
                self.listener.close()
            raise RuntimeError(f"Cannot listen on {self.endpoint}: {error}") from error

    def _accept(self):
        while self.running:
            try:
                connection, _ = self.listener.accept()
            except socket.timeout:
                continue
            except OSError as error:
                if self.running:
                    self.error = error
                return
            self.connections.append(connection)

    def stop(self):
        self.running = False
        if self.listener is not None:
            self.listener.close()
        if self.thread is not None:
            self.thread.join(timeout=1)
        for connection in self.connections:
            connection.close()
        if self.error is not None:
            raise RuntimeError(f"Cannot accept on {self.endpoint}: {self.error}") from self.error


class VsockListener(StreamListener):
    """Listen on a native host vsock port or a Unix socket endpoint."""

    def __init__(self, port, path=None, **kwargs):
        self.port = port
        self.path = path
        family = socket.AF_UNIX if path else socket.AF_VSOCK
        address = path or (socket.VMADDR_CID_ANY, port)
        endpoint = path or f"host vsock port {port}"
        super().__init__(family, address, endpoint=endpoint, **kwargs)


class DatagramSender:
    """Send caller supplied UDP payloads until stop()."""

    def __init__(self, source_port, destination_port, payload, *,
                 source_address="127.0.0.1", destination_address="127.0.0.1",
                 broadcast=False, socket_factory=None, thread_factory=None):
        self.source_port = source_port
        self.destination_port = destination_port
        self.payload = payload
        self.source_address = source_address
        self.destination_address = destination_address
        self.broadcast = broadcast
        self.socket_factory = socket_factory or socket.socket
        self.thread_factory = thread_factory or threading.Thread
        self.socket = None
        self.thread = None
        self.running = False
        self.error = None

    def start(self):
        try:
            self.socket = self.socket_factory(socket.AF_INET, socket.SOCK_DGRAM)
            if self.broadcast:
                self.socket.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
            self.socket.bind((self.source_address, self.source_port))
            self.running = True
            self.thread = self.thread_factory(target=self._send, daemon=True)
            self.thread.start()
        except Exception as error:
            self.running = False
            if self.socket is not None:
                self.socket.close()
            raise RuntimeError(f"Cannot start UDP sender: {error}") from error

    def _send(self):
        destination = (self.destination_address, self.destination_port)
        while self.running:
            try:
                self.socket.sendto(self.payload, destination)
            except OSError as error:
                if self.running:
                    self.error = error
                return

    def stop(self):
        self.running = False
        if self.socket is not None:
            self.socket.close()
        if self.thread is not None:
            self.thread.join(timeout=1)
        if self.error is not None:
            raise RuntimeError(f"Cannot send UDP payload: {self.error}") from self.error


def unused_udp_port():
    """Return a free loopback UDP port without reserving it."""
    udp_socket = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        udp_socket.bind(("127.0.0.1", 0))
        return udp_socket.getsockname()[1]
    finally:
        udp_socket.close()

import argparse
import fcntl
import http.server
import os
import pathlib
import pty
import queue
import signal
import struct
import tempfile
import termios
import threading
import time


class Browser:
    def __init__(self, executable, home, url, mode=None):
        self.pid, self.fd = pty.fork()
        if self.pid == 0:
            os.environ['HOME'] = str(home)
            fcntl.ioctl(0, termios.TIOCSWINSZ, struct.pack('HHHH', 40, 120, 1200, 800))
            args = [executable, '--force-kitty', '--persistent']
            if mode:
                args.append(mode)
            os.execv(executable, [*args, url])
        self.original_termios = termios.tcgetattr(self.fd)
        self.final_termios = None
        self.output = bytearray()
        self.thread = threading.Thread(target=self._drain, daemon=True)
        self.thread.start()
        self.status = None

    def _drain(self):
        while True:
            try:
                data = os.read(self.fd, 65536)
                if not data:
                    return
                self.output.extend(data)
                if len(self.output) > 2 * 1024 * 1024:
                    del self.output[:-1024 * 1024]
            except OSError:
                return

    def wait(self, seconds=20):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            pid, status = os.waitpid(self.pid, os.WNOHANG)
            if pid:
                self.status = os.waitstatus_to_exitcode(status)
                self.thread.join(2)
                self.final_termios = termios.tcgetattr(self.fd)
                os.close(self.fd)
                return self.status
            time.sleep(0.05)
        raise AssertionError(f'browser {self.pid} did not quit; tail={bytes(self.output[-1000:])!r}')

    def stop(self):
        if self.status is not None:
            return
        try:
            os.kill(self.pid, signal.SIGTERM)
            self.wait()
        except ProcessLookupError:
            pass


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('executable')
    parser.add_argument('--attach', action='store_true')
    args = parser.parse_args()
    events = queue.Queue()

    class Handler(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            events.put((self.path, self.headers.get('Cookie')))
            self.send_response(200)
            if self.path == '/set':
                self.send_header('Set-Cookie', 'login=test-session; Path=/; Max-Age=3600; HttpOnly')
            self.send_header('Content-Type', 'text/html')
            self.end_headers()
            self.wfile.write(b'<title>Browser smoke</title><h1>Browser smoke</h1>')
            if self.path == '/set':
                self.wfile.write(b'<script>localStorage.setItem("login", "shared-storage")</script>')
            if self.path == '/live':
                self.wfile.write(b'<script>fetch("/state?login=" + localStorage.getItem("login"))</script>')

        def log_message(self, *args):
            pass

    server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    root = pathlib.Path(tempfile.mkdtemp(prefix='brow6el-smoke-'))
    (root / '.brow6el' / 'profile' / 'cache').mkdir(parents=True)
    url = f'http://127.0.0.1:{server.server_port}'
    browsers = []

    def visit(path):
        browser = Browser(str(pathlib.Path(args.executable).resolve()), root,
                          url + path, '--attach' if args.attach else None)
        browsers.append(browser)
        end = time.monotonic() + 20
        while time.monotonic() < end:
            try:
                event = events.get(timeout=1)
                if event[0] == path:
                    return browser, event[1]
            except queue.Empty:
                pass
        raise AssertionError(f'no request for {path}; tail={bytes(browser.output[-2000:])!r}')

    try:
        first, cookie = visit('/set')
        assert cookie is None, cookie
        time.sleep(1)
        if args.attach:
            live, cookie = visit('/live')
            assert cookie == 'login=test-session', cookie
            while True:
                event = events.get(timeout=10)
                if event[0].startswith('/state?'):
                    assert event == ('/state?login=shared-storage', 'login=test-session'), event
                    break
            os.write(first.fd, b'x')
            assert first.wait() == 0
            os.write(live.fd, b'u' + (url + '/after-first-closes').encode() + b'\r')
            while True:
                event = events.get(timeout=10)
                if event[0] == '/after-first-closes':
                    assert event[1] == 'login=test-session', event
                    break
            live.stop()
            assert live.status == 0
            print('PASS: simultaneous pages share cookies AND localStorage; closing A leaves B usable')
        else:
            os.write(first.fd, b'x')
        if first.status is None:
            assert first.wait() == 0
        second, cookie = visit('/check')
        assert cookie == 'login=test-session', cookie
        second.stop()
        assert second.status == 0, second.status
        print('PASS: x closes the page; cookie survives restart; SIGTERM exits cleanly')
    finally:
        for browser in browsers:
            browser.stop()
        server.shutdown()
    print(f'Test profile kept at {root}')


if __name__ == '__main__':
    main()

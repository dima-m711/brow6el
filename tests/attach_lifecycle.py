import fcntl
import os
import pathlib
import signal
import struct
import sys
import tempfile
import termios
import time

from browser_smoke import Browser


def until(predicate, message, seconds=25):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if predicate():
            return
        time.sleep(0.05)
    raise AssertionError(message)


def main():
    executable = str(pathlib.Path(sys.argv[1]).resolve())
    root = pathlib.Path(tempfile.mkdtemp(prefix='brow6el-attach-lifecycle-'))
    page = root / 'page.html'
    page.write_text('<title>Attach lifecycle</title><h1>Attach lifecycle</h1>')
    os.environ['BROW6EL_IDLE_SECONDS'] = '2'
    browsers = []
    server_pid = None

    def start():
        browser = Browser(executable, root, page.as_uri(), '--attach')
        browsers.append(browser)
        return browser

    def ready(browser):
        until(lambda: b'Attach lifecycle' in browser.output,
              f'page failed to appear: {bytes(browser.output[-1000:])!r}')

    def server():
        lock = root / '.brow6el' / 'profile' / 'SingletonLock'
        return int(os.readlink(lock).rsplit('-', 1)[1])

    def running(pid):
        try:
            os.kill(pid, 0)
            return True
        except ProcessLookupError:
            return False

    try:
        first, second = start(), start()
        ready(first)
        ready(second)
        server_pid = server()
        assert running(server_pid)
        print('PASS: concurrent first clients start one server and both pages draw')

        fcntl.ioctl(second.fd, termios.TIOCSWINSZ, struct.pack('HHHH', 30, 80, 800, 600))
        os.kill(second.pid, signal.SIGWINCH)
        until(lambda: b'\x1b[30;1H' in second.output, 'resized status bar did not move')
        first.stop()
        assert first.status == 0
        assert running(server_pid)
        print('PASS: resize reaches the page; closing one client leaves the server alive')

        os.kill(server_pid, signal.SIGKILL)
        assert second.wait() == 1
        mask = termios.ECHO | termios.ICANON
        assert second.final_termios[3] & mask == second.original_termios[3] & mask
        print('PASS: server crash is reported and terminal canonical/echo settings restored')

        third = start()
        ready(third)
        new_pid = server()
        assert new_pid != server_pid
        server_pid = new_pid
        third.stop()
        assert third.status == 0
        until(lambda: not running(new_pid), 'server did not exit after its idle timeout')
        print('PASS: stale socket/profile lock recover; idle server exits')
    finally:
        for browser in browsers:
            browser.stop()
        if server_pid and running(server_pid):
            os.kill(server_pid, signal.SIGTERM)
    print(f'Test profile kept at {root}')


if __name__ == '__main__':
    main()

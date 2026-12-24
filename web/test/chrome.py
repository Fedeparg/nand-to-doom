"""chrome.py URL --until JS [--print JS] [--shot OUT.png] [--timeout S]

Also a module (class Chrome) for tests/e2e. Open URL in headless Chrome in real time, wait until the JS expression is truthy, then print the
value of another one and take a screenshot. Exit 1 on timeout (what was asked for is still done).

tools/chrome-dump and chrome-shot use Chrome's virtual clock, under which requestAnimationFrame
fires only a handful of times, so they cannot exercise a page that runs from it. This speaks the
DevTools protocol over --remote-debugging-pipe, which needs nothing but the standard library.
"""
import argparse
import base64
import json
import os
import select
import subprocess
import sys
import tempfile
import time

class Chrome:
    def __init__(self, profile, timeout=30):
        self.deadline = time.monotonic() + timeout
        to_chrome, self.out = os.pipe()
        self.inp, from_chrome = os.pipe()

        def wire():  # Chrome reads commands on fd 3 and writes replies on fd 4
            a, b = os.dup(to_chrome), os.dup(from_chrome)
            os.dup2(a, 3)
            os.dup2(b, 4)

        self.process = subprocess.Popen(
            ["google-chrome", "--headless=new", "--remote-debugging-pipe", "--disable-gpu", "--mute-audio",
             "--autoplay-policy=no-user-gesture-required",
             "--no-first-run", "--disable-extensions", "--disable-background-networking", "--disable-sync",
             "--disable-component-update", "--disable-dev-shm-usage", f"--user-data-dir={profile}",
             "--window-size=1280,800", "about:blank"],
            preexec_fn=wire, close_fds=False, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        os.close(to_chrome)
        os.close(from_chrome)
        self.buffer = b""
        self.serial = 0
        self.session = None

    def call(self, method, **params):
        self.serial += 1
        message = {"id": self.serial, "method": method, "params": params}
        if self.session:
            message["sessionId"] = self.session
        os.write(self.out, json.dumps(message).encode() + b"\0")
        while True:
            while b"\0" in self.buffer:
                reply, self.buffer = self.buffer.split(b"\0", 1)
                reply = json.loads(reply)
                if reply.get("id") == self.serial:
                    if "error" in reply:
                        raise RuntimeError(f"{method}: {reply['error']}")
                    return reply["result"]
            if not select.select([self.inp], [], [], max(5.0, self.deadline - time.monotonic()))[0]:
                raise TimeoutError(method)
            chunk = os.read(self.inp, 1 << 20)
            if not chunk:
                raise RuntimeError("Chrome closed the connection")
            self.buffer += chunk

    def evaluate(self, expression):
        try:
            result = self.call("Runtime.evaluate", expression=expression, returnByValue=True)
        except RuntimeError as error:
            if "navigated or closed" not in str(error):
                raise
            return None  # the page was leaving while this ran: a reload, seen under load
        if "exceptionDetails" in result:
            return None  # e.g. the document is still loading
        return result["result"].get("value")

    def open(self, url):
        target = self.call("Target.createTarget", url=url)["targetId"]
        self.session = self.call("Target.attachToTarget", targetId=target, flatten=True)["sessionId"]

    def wait(self, expression, timeout):
        """Poll until the expression is truthy; False if it was not within the timeout."""
        end = min(self.deadline, time.monotonic() + timeout)
        while time.monotonic() < end:
            if self.evaluate(expression):
                return True
            time.sleep(0.05)
        return False

    def screenshot(self, path):
        with open(path, "wb") as f:
            f.write(base64.b64decode(self.call("Page.captureScreenshot", format="png")["data"]))

    def close(self):
        self.process.terminate()
        try:
            self.process.wait(10)
        except subprocess.TimeoutExpired:
            self.process.kill()
            self.process.wait()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("url")
    parser.add_argument("--until", required=True)
    parser.add_argument("--print", dest="show")
    parser.add_argument("--shot")
    parser.add_argument("--timeout", type=float, default=30)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as profile:
        chrome = Chrome(profile, args.timeout)
        try:
            chrome.open(args.url)
            ok = chrome.wait(args.until, args.timeout)
            if args.show:
                print(chrome.evaluate(args.show))
            if args.shot:
                chrome.screenshot(args.shot)
        finally:
            chrome.close()
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())

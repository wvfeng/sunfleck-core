"""Exercise the SDK preview's automatic inspector session over loopback."""

from contextlib import ExitStack
import gzip
import json
from pathlib import Path
import socket
import subprocess
import sys
from urllib.error import HTTPError
from urllib.parse import parse_qs, urlsplit
from urllib.request import ProxyHandler, Request, build_opener
from uuid import uuid4


WEB = Path(__file__).resolve().parents[2] / "web"
HTTP = build_opener(ProxyHandler({}))


def launch(stack, *args):
    process = subprocess.Popen(
        [sys.executable, "-u", str(WEB / "preview.py"), "--directory", str(WEB), "--automatic", "--owned", *args],
        stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True
    )

    def stop():
        process.stdin.close()
        try:
            process.wait(3)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()
        process.stdout.close()

    stack.callback(stop)
    url = urlsplit(json.loads(process.stdout.readline())["url"])
    return process, f"{url.scheme}://{url.netloc}", url.port, parse_qs(url.query)["sunfleckInspectorSession"][0]


def request(origin, endpoint, method="GET", headers=None, data=None):
    try:
        with HTTP.open(Request(origin + endpoint, headers=headers or {}, data=data, method=method), timeout=3) as reply:
            return reply.status, reply.headers
    except HTTPError as error:
        return error.code, error.headers


with ExitStack() as stack:
    occupied = stack.enter_context(socket.socket())
    occupied.bind(("127.0.0.1", 8790))
    occupied.listen()
    process, origin, port, token = launch(stack)
    _, _, second_port, second_token = launch(stack)
    assert port != 8790 and second_port not in (port, 8790) and second_token != token
    page_endpoint = "/__sunfleck/page?session=" + token
    snapshot = "/__sunfleck/snapshot?session=" + token
    first, refreshed = str(uuid4()), str(uuid4())
    editor = {"X-Sunfleck-Inspector": "1"}
    payload = gzip.compress(b'{"version":1}')

    def publish(page):
        return request(origin, snapshot, "POST", {"Origin": origin, "X-Sunfleck-Page": page,
                       "Content-Type": "application/json", "Content-Encoding": "gzip"}, payload)[0]

    def register(page):
        return request(origin, page_endpoint, "POST", {"Origin": origin, "X-Sunfleck-Page": page})[0]

    assert request(origin, "/__sunfleck/snapshot", headers=editor)[0] == 404
    assert publish(first) == 428
    assert register(first) == 204 and publish(first) == 204
    assert request(origin, snapshot, headers=editor)[1]["X-Sunfleck-Page"] == first
    assert register(refreshed) == 204 and publish(first) == 409
    assert request(origin, snapshot, "POST", {**editor, "X-Sunfleck-Page": first, "Content-Type": "application/json"},
                   b'{"action":"highlight","value":"1"}')[0] == 409
    assert publish(refreshed) == 204
    assert request(origin, snapshot, headers=editor)[1]["X-Sunfleck-Page"] == refreshed
    process.kill()
    process.wait(3)
    _, resumed_origin, resumed_port, resumed_token = launch(stack, "--resume-port", str(port), "--resume-token", token)
    assert (resumed_origin, resumed_port, resumed_token) == (origin, port, token)
    assert publish(refreshed) == 428 and register(refreshed) == 204 and publish(refreshed) == 204

print("Automatic Web preview: dynamic ports, parallel sessions, page replacement and restart passed.")

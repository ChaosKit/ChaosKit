#!/usr/bin/env python3
"""CLI helper for talking to ChaosKit's Debug-only UI inspection server."""

from __future__ import annotations

import argparse
import json
import os
import socket
import sys
import tempfile
from pathlib import Path
from typing import Any

DISCOVERY_FILENAME = "chaoskit-inspect-latest.json"


def resolve_socket_path(explicit: str | None) -> str:
    """Resolve the active QLocalServer socket/pipe path."""
    if explicit:
        return explicit
    env_sock = os.environ.get("CHAOSKIT_INSPECT_SOCKET", "").strip()
    if env_sock:
        return env_sock

    candidates = [Path(tempfile.gettempdir()) / DISCOVERY_FILENAME]
    if os.name != "nt":
        tmp_fallback = Path("/tmp") / DISCOVERY_FILENAME
        if tmp_fallback not in candidates:
            candidates.append(tmp_fallback)

    for discovery in candidates:
        if discovery.is_file():
            data = json.loads(discovery.read_text(encoding="utf-8"))
            sock_path = str(data.get("socket", "")).strip()
            if sock_path:
                return sock_path

    raise RuntimeError(
        "No ChaosKit UI inspection server found. Launch a Debug build under "
        "`make preview` / `qmlpreview`, or with `--inspect` / `CHAOSKIT_INSPECT=1`, "
        "or pass `--socket <path>`."
    )


def send_request(
    socket_path: str, command: str, params: dict[str, Any], timeout: float
) -> dict[str, Any]:
    """Send a single JSON-lines request and return the decoded response."""
    payload = (
        json.dumps({"command": command, "params": params}, separators=(",", ":"))
        + "\n"
    ).encode("utf-8")

    if os.name == "nt":
        pipe_path = (
            socket_path
            if socket_path.startswith(r"\\.\pipe\\")
            else rf"\\.\pipe\{socket_path}"
        )
        with open(pipe_path, "r+b", buffering=0) as pipe:
            pipe.write(payload)
            raw_line = pipe.readline()
    else:
        unix_path = socket_path
        if not os.path.isabs(unix_path) and not os.path.exists(unix_path):
            candidate = os.path.join(tempfile.gettempdir(), unix_path)
            if os.path.exists(candidate):
                unix_path = candidate
        with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as sock:
            sock.settimeout(timeout)
            sock.connect(unix_path)
            sock.sendall(payload)
            chunks: list[bytes] = []
            while True:
                chunk = sock.recv(65536)
                if not chunk:
                    break
                chunks.append(chunk)
                if b"\n" in chunk:
                    break
            raw_line = b"".join(chunks).split(b"\n", 1)[0]

    if not raw_line:
        raise RuntimeError("Empty response from ChaosKit inspection server")
    return json.loads(raw_line.decode("utf-8"))


def parse_json_value(raw: str) -> Any:
    """Parse a JSON literal if valid, otherwise treat as a plain string."""
    try:
        return json.loads(raw)
    except json.JSONDecodeError:
        return raw


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="Inspect and drive a running Debug ChaosKit UI instance."
    )
    parser.add_argument(
        "--socket",
        help="Explicit socket/pipe path or QLocalServer name (default: auto-discover).",
    )
    parser.add_argument(
        "--timeout",
        type=float,
        default=10.0,
        help="Socket timeout in seconds (default: 10.0).",
    )

    sub = parser.add_subparsers(dest="command", required=True)

    sub.add_parser("ping", help="Check connection and window readiness.")
    sub.add_parser("state", help="Print window, project, and SystemView state.")

    p_tree = sub.add_parser("tree", help="Dump the live QML item tree as JSON.")
    p_tree.add_argument("--root", help="Optional objectName to start traversal from.")
    p_tree.add_argument("--max-depth", type=int, default=-1, help="Max traversal depth.")
    p_tree.add_argument(
        "--visible-only",
        action="store_true",
        help="Include only visible items.",
    )

    p_shot = sub.add_parser("screenshot", help="Capture the window to a PNG file.")
    p_shot.add_argument("path", help="Destination PNG file path.")
    p_shot.add_argument(
        "--wait-frames",
        type=int,
        default=1,
        help="Rendered frames to wait before grabbing (default: 1).",
    )

    p_resize = sub.add_parser("resize", help="Resize the main window.")
    p_resize.add_argument("width", type=int)
    p_resize.add_argument("height", type=int)

    p_click = sub.add_parser("click", help="Click a QML item by objectName or (x, y).")
    p_click.add_argument("--target", help="Target item objectName.")
    p_click.add_argument("--x", type=float, help="Scene X coordinate.")
    p_click.add_argument("--y", type=float, help="Scene Y coordinate.")
    p_click.add_argument(
        "--button", choices=("left", "right"), default="left", help="Mouse button."
    )

    p_set = sub.add_parser("set-property", help="Set a property on a named QML object.")
    p_set.add_argument("target", help="Target objectName.")
    p_set.add_argument("property", help="Property name.")
    p_set.add_argument("value", help="Value (parsed as JSON, falling back to string).")

    p_inv = sub.add_parser("invoke", help="Invoke a method on a named QML object.")
    p_inv.add_argument("target", help="Target objectName.")
    p_inv.add_argument("method", help="Method name.")
    p_inv.add_argument(
        "args",
        nargs="*",
        help="Optional arguments (each parsed as JSON, falling back to string).",
    )

    p_load = sub.add_parser("load-project", help="Load a .ck project file.")
    p_load.add_argument("path", help="Path to a .ck file.")

    return parser


def main() -> int:
    parser = build_parser()
    args = parser.parse_args()

    cmd = args.command
    params: dict[str, Any] = {}
    wire_cmd = cmd.replace("-", "_")

    if cmd == "tree":
        if args.root:
            params["root"] = args.root
        if args.max_depth >= 0:
            params["max_depth"] = args.max_depth
        if args.visible_only:
            params["visible_only"] = True
    elif cmd == "screenshot":
        params["path"] = os.path.abspath(args.path)
        params["wait_frames"] = args.wait_frames
    elif cmd == "resize":
        params["width"] = args.width
        params["height"] = args.height
    elif cmd == "click":
        if args.target:
            params["target"] = args.target
        elif args.x is not None and args.y is not None:
            params["x"] = args.x
            params["y"] = args.y
        else:
            parser.error("click requires either --target or both --x and --y")
        params["button"] = args.button
    elif cmd == "set-property":
        params["target"] = args.target
        params["property"] = args.property
        params["value"] = parse_json_value(args.value)
    elif cmd == "invoke":
        params["target"] = args.target
        params["method"] = args.method
        params["args"] = [parse_json_value(a) for a in args.args]
    elif cmd == "load-project":
        params["path"] = os.path.abspath(args.path)

    try:
        sock_path = resolve_socket_path(args.socket)
        response = send_request(sock_path, wire_cmd, params, args.timeout)
    except Exception as exc:  # noqa: BLE001
        print(json.dumps({"ok": False, "error": str(exc)}, indent=2), file=sys.stderr)
        return 1

    print(json.dumps(response, indent=2))
    return 0 if response.get("ok") else 1


if __name__ == "__main__":
    sys.exit(main())

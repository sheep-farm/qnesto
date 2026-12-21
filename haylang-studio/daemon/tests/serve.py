#!/usr/bin/env python3
# Copyright (C) 2026 Flavio de Vasconcellos Correa
# SPDX-License-Identifier: LGPL-3.0-or-later
#
# End-to-end check for `qnesto-daemon serve`: start the daemon on a temporary
# local socket, run a project, fetch an output envelope, render a graph and
# shut it down.
import json
import os
import socket
import subprocess
import sys
import tempfile
import time

def fail(message):
    print(f"[FAIL] {message}", file=sys.stderr)
    sys.exit(1)

def main():
    if len(sys.argv) < 3:
        fail("usage: serve.py /path/to/qnesto-daemon project.json [graph.json]")
    daemon, project = sys.argv[1], sys.argv[2]
    graph_project = sys.argv[3] if len(sys.argv) > 3 else None
    tmp = tempfile.mkdtemp(prefix="qnesto-serve-")
    socket_path = os.path.join(tmp, "daemon.sock")
    process = subprocess.Popen(
        [daemon, "serve", "--project", project, "--socket", socket_path],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)

    try:
        line = process.stdout.readline()
        try:
            hello = json.loads(line)
        except json.JSONDecodeError:
            fail(f"daemon did not announce the socket: {line!r}")
        if hello.get("event") != "listening":
            fail(f"unexpected greeting: {hello}")

        client = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        client.settimeout(20)
        client.connect(socket_path)
        stream = client.makefile("rwb", buffering=0)

        def send(message):
            stream.write((json.dumps(message) + "\n").encode())

        def read():
            data = stream.readline()
            if not data:
                fail("daemon closed the connection")
            return json.loads(data)

        # ready + initial runState
        events = [read(), read()]
        if events[0].get("event") != "ready":
            fail(f"expected ready, got {events[0]}")
        if events[1].get("event") != "runState":
            fail(f"expected runState, got {events[1]}")

        send({"id": 1, "op": "state"})
        state = None
        while True:
            message = read()
            if message.get("id") == 1:
                state = message
                break
        if not state.get("ok") or state.get("nodes") != 2:
            fail(f"state did not report the loaded project: {state}")

        send({"id": 2, "op": "run"})
        version = None
        published = None
        deadline = time.time() + 60
        while time.time() < deadline:
            message = read()
            if message.get("event") == "published":
                published = message
                version = message.get("version")
                break
        if version is None:
            fail("run did not publish")
        if not any(entry.get("node") == 2 for entry in published.get("outputs", [])):
            fail("published event did not carry the model output")

        # Selective materialization: observe only node 2 / port 1. Node 1's
        # DataFrame must be published as a descriptor without a full envelope.
        send({"id": 19, "op": "watch", "all": False,
              "outputs": [{"node": 2, "port": 1}]})
        while True:
            message = read()
            if message.get("id") == 19:
                if not message.get("ok"):
                    fail(f"watch failed: {message}")
                break

        # A second setGraph must reconnect the runner even when the allocator
        # reuses the old GraphRunner address.
        with open(project, "r", encoding="utf-8") as handle:
            graph = json.load(handle)
        send({"id": 20, "op": "setGraph", "graph": graph, "breakpoints": []})
        while True:
            message = read()
            if message.get("id") == 20:
                if not message.get("ok"):
                    fail(f"setGraph failed: {message}")
                break
        send({"id": 21, "op": "run"})
        second = None
        selected_published = None
        deadline = time.time() + 60
        while time.time() < deadline:
            message = read()
            if message.get("event") == "published":
                second = message.get("version")
                selected_published = message
                break
        if second is None or second <= version:
            fail("a second run after setGraph did not publish a new version")
        entries = {(e.get("node"), e.get("port")): e
                   for e in selected_published.get("outputs", [])}
        data_entry = entries.get((1, 1), {})
        model_entry = entries.get((2, 1), {})
        if data_entry.get("materialized") is not False or "value" in data_entry:
            fail(f"unobserved DataFrame was materialized: {data_entry}")
        if data_entry.get("kind") != "dataframe" or "DataFrame" not in data_entry.get("summary", ""):
            fail(f"unobserved DataFrame lost its descriptor: {data_entry}")
        if model_entry.get("materialized") is not True or "value" not in model_entry:
            fail(f"observed model was not materialized: {model_entry}")

        send({"id": 3, "op": "output", "node": 2, "port": 1})
        output = None
        while True:
            message = read()
            if message.get("id") == 3:
                output = message
                break
        if not output.get("ok") or not output.get("hasValue"):
            fail(f"output request failed: {output}")
        value = output.get("value", {})
        if value.get("kind") != "model":
            fail(f"expected a model envelope, got {value.get('kind')}")

        # The unobserved DataFrame is fetched on demand from the session.
        send({"id": 5, "op": "output", "node": 1, "port": 1})
        data_output = None
        while True:
            message = read()
            if message.get("id") == 5:
                data_output = message
                break
        if not data_output.get("ok") or not data_output.get("hasValue"):
            fail(f"on-demand output request failed: {data_output}")
        data_value = data_output.get("value", {})
        if data_value.get("kind") != "dataframe" or not data_value.get("columns"):
            fail(f"on-demand DataFrame fetch failed: {data_value}")

        if graph_project:
            send({"id": 30, "op": "open", "path": graph_project})
            while True:
                message = read()
                if message.get("id") == 30:
                    if not message.get("ok"):
                        fail(f"open failed: {message}")
                    break
            send({"id": 33, "op": "watch", "all": True, "outputs": []})
            while True:
                message = read()
                if message.get("id") == 33:
                    if not message.get("ok"):
                        fail(f"watch all failed: {message}")
                    break
            send({"id": 31, "op": "run"})
            rendered_version = None
            deadline = time.time() + 60
            while time.time() < deadline:
                message = read()
                if message.get("event") == "published":
                    rendered_version = message.get("version")
                    break
            if rendered_version is None:
                fail("graph project run did not publish")

            target = os.path.join(tmp, "graph.svg")
            send({"id": 32, "op": "render", "path": target,
                  "width": 480, "height": 320})
            while True:
                message = read()
                if message.get("id") == 32:
                    if not message.get("ok"):
                        fail(f"render failed: {message}")
                    if message.get("format") != "svg":
                        fail(f"unexpected render format: {message}")
                    break
            if not os.path.getsize(target):
                fail("render wrote an empty SVG")
            with open(target, "r", encoding="utf-8") as handle:
                body = handle.read()
            if "<image" in body:
                fail("render embedded a raster image in the SVG")

        send({"id": 4, "op": "shutdown"})
        while True:
            message = read()
            if message.get("id") == 4:
                if not message.get("ok"):
                    fail(f"shutdown failed: {message}")
                break
        client.close()
        try:
            process.wait(timeout=10)
        except subprocess.TimeoutExpired:
            fail("daemon did not exit after shutdown")
        print("[PASS] qnesto-daemon serve runs a project over JSON lines")
    finally:
        if process.poll() is None:
            process.kill()
            process.wait()
        try:
            os.unlink(socket_path)
        except OSError:
            pass
        try:
            os.rmdir(tmp)
        except OSError:
            pass

if __name__ == "__main__":
    main()

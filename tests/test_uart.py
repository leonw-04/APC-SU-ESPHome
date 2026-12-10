"""Compile ESPHome for the host and exercise the UPS-Link component over a PTY."""

from pathlib import Path
import os
import pty
import select
import subprocess
import tempfile
import time

import yaml


ROOT = Path(__file__).resolve().parents[1]


def exercise(port, binary):
    replies = {
        b"Y": b"SM\r\n",
        b"Q": b"10\r\n",
        b"L": b"230.1\r\n",
        b"j": b">>>>:\r\n",
        b"W": b"OK\r\n",
        b"X": b"OK\r\n",
        b"i": b"C0\r\n",
        b"J": b"81\r\n",
        b"\x01": b"APC Smart+UPS\r\n",
    }
    with subprocess.Popen([binary], stdout=subprocess.PIPE, stderr=subprocess.STDOUT) as proc:
        try:
            output = b""
            deadline = time.monotonic() + 28
            commands = []
            input_queries = 0
            self_test_result_polled = False
            handshakes = 0
            disconnected = False
            injected_bytes = 0
            while time.monotonic() < deadline:
                ready, _, _ = select.select([port, proc.stdout], [], [], 0.02)
                if proc.stdout in ready:
                    chunk = os.read(proc.stdout.fileno(), 8192)
                    if not chunk:
                        break
                    output += chunk
                if port in ready:
                    command = os.read(port, 64)
                    assert len(command) == 1, command
                    commands.append(command)
                    reply = replies.get(command)
                    if command == b"Y":
                        handshakes += 1
                        if handshakes == 2:
                            assert disconnected and injected_bytes >= 10, commands
                            replies[b"Q"] = b"08\r\n"
                            replies[b"j"] = b"0042:\r\n"
                    if command == b"Q":
                        if self_test_result_polled and handshakes == 1:
                            disconnected = True
                            reply = None
                        elif b"test=blocked_by_ups_status" in output:
                            reply = b"08\r\n"
                    if command == b"X":
                        if b"W" in commands:
                            self_test_result_polled = True
                        else:
                            reply = b"NO\r\n"
                    if command == b"L":
                        input_queries += 1
                        if input_queries == 1:
                            os.write(port, b"23")
                            time.sleep(0.03)
                            reply = b"!0.1\r\n"
                        elif input_queries == 2:
                            reply = b"234" + b"0" * 130 + b"\r\n"
                    if reply is not None:
                        os.write(port, reply)
                if disconnected and handshakes == 1:
                    # Keep RX busy until the firmware retries the handshake.
                    os.write(port, b"\x00")
                    injected_bytes += 1
                if (
                    handshakes >= 2
                    and b"runtime=42" in output
                    and output.count(b"connected=1") >= 2
                    and output.count(b"connected=0") >= 2
                ):
                    break

            for expected in (
                b"alert=line_failure",
                b"voltage=230.1",
                b"voltage=nan",
                b"runtime=nan",
                b"runtime=42",
                b"test=blocked_by_ups_status",
                b"test=accepted",
                b"result=OK",
                b"contact3=1",
                b"temperature_high=1",
                b"model=APC Smart+UPS",
            ):
                assert expected in output, (expected, commands, output.decode(errors="replace"))
            assert output.count(b"connected=1") >= 2, output
            assert output.count(b"connected=0") >= 2, output
            assert b"C" in commands, commands  # An unanswered optional command must not break polling.
            assert self_test_result_polled, commands
            assert commands.count(b"W") == 1, commands
        finally:
            proc.terminate()
            proc.wait(timeout=5)


def main():
    master, slave = pty.openpty()
    try:
        # Reuse the UART ID from the hardware example.
        example = yaml.safe_load((ROOT / "example.yaml").read_text())
        component = example["apc_ups_link"]
        cases = {
            "connected": ("binary", "connected"),
            "input_voltage": ("numeric", "voltage"),
            "runtime_remaining": ("numeric", "runtime"),
            "last_alert": ("text", "alert"),
            "last_test_command": ("text", "test"),
            "self_test_result": ("text", "result"),
            "model": ("text", "model"),
            "contact_3": ("binary", "contact3"),
            "temperature_high_alarm": ("binary", "temperature_high"),
        }
        extras = {"internal_temperature": {"name": "Unsupported Temperature"}}
        for key, (kind, label) in cases.items():
            value = "x.c_str()" if kind == "text" else ("static_cast<int>(x)" if kind == "binary" else "x")
            fmt = {"text": "%s", "binary": "%d", "numeric": "%.4g"}[kind]
            extras[key] = {
                "name": label,
                "on_state" if kind == "binary" else "on_value": [
                    {"lambda": f'ESP_LOGI("test", "{label}={fmt}", {value});'}
                ],
            }
            if kind == "binary":
                extras[key]["trigger_on_initial_state"] = True
        config = {
            "esphome": {
                "name": "apc-ups-test",
                "on_boot": {
                    "priority": -100,
                    "then": [
                        {"delay": "800ms"},
                        {"button.press": "battery_test"},
                        {"delay": "5s"},
                        {"button.press": "battery_test"},
                    ],
                },
            },
            "host": {},
            "logger": {"level": "INFO"},
            "external_components": [
                {"source": {"type": "local", "path": str(ROOT / "components")}, "components": ["apc_ups_link"]}
            ],
            "uart": {"id": component["uart_id"], "port": os.ttyname(slave), "baud_rate": 2400},
            "apc_ups_link": {
                "uart_id": component["uart_id"],
                "update_interval": "2s",
                "status_interval": "1s",
                "command_interval": "250ms",
                "response_timeout": "500ms",
                "reconnect_interval": "1s",
                "unsupported_retry_interval": "5s",
                "start_self_test": {"name": "Self test", "id": "battery_test"},
                "test_panel": {"name": "Panel test"},
                **extras,
            },
        }
        with tempfile.TemporaryDirectory(prefix="apc-ups-link-") as directory:
            port_alias = Path(f"{directory}-uart")
            port_alias.symlink_to(os.ttyname(slave))
            try:
                run_host_test(directory, config, port_alias, master)
            finally:
                port_alias.unlink()
        print("UPS-Link UART integration test passed")
    finally:
        os.close(slave)
        os.close(master)


def run_host_test(directory, config, port_alias, master):
    config["uart"]["port"] = str(port_alias)
    config_path = Path(directory) / "host.yaml"
    config_path.write_text(yaml.safe_dump(config, sort_keys=False))
    subprocess.run(["esphome", "compile", str(config_path)], check=True)
    binary = Path(directory) / ".esphome/build/apc-ups-test/.pioenvs/apc-ups-test/program"
    exercise(master, binary)


if __name__ == "__main__":
    main()

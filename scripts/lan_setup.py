"""USB LAN setup and authenticated, read-only status check."""

import getpass
import json
import re
import secrets
import socket
import ssl
import time


def exchange(port, value: str = '') -> str:
    if value and value != 'off' and not re.fullmatch('[0-9a-f]{64}', value):
        raise ValueError('Invalid LAN setting')
    port.reset_input_buffer()
    port.write(('$lan' + (' ' + value if value else '') + '\r\n').encode())
    deadline = time.monotonic() + 8
    while time.monotonic() < deadline:
        line = port.read_until(b'\n', 256).strip()
        if line.startswith(b'$SYS$|Error|'):
            raise RuntimeError('Hub refused LAN configuration')
        if value:
            if line == b'$SYS$|Success|Saved config, restarting...':
                return 'Restarting'
        elif line in (b'$SYS$|Response|Lan|enabled', b'$SYS$|Response|Lan|disabled'):
            return line.split(b'|')[-1].decode()
    raise TimeoutError('No confirmation. Check the hub state before retrying.')


def status(host: str, key: str) -> dict[str, bool]:
    if not re.fullmatch('[0-9a-fA-F]{64}', key):
        raise ValueError('Expected 64 hex digits')
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    ctx.check_hostname = False
    ctx.verify_mode = ssl.CERT_NONE  # Only PSK suites are allowed below.
    ctx.minimum_version = ctx.maximum_version = ssl.TLSVersion.TLSv1_2
    ctx.set_ciphers('PSK-AES128-GCM-SHA256:PSK-AES256-GCM-SHA384')
    ctx.set_psk_client_callback(  # type: ignore[attr-defined]
        lambda hint: ('openshock', bytes.fromhex(key))
    )
    with socket.create_connection((host, 8843), timeout=5) as raw, ctx.wrap_socket(raw) as conn:
        conn.sendall(b'{"op":"status"}\n')
        with conn.makefile('rb') as reader:
            response = reader.readline(256)
    if not response.endswith(b'\n'):
        raise ValueError('Incomplete response')
    data = json.loads(response)
    if (
        not isinstance(data, dict)
        or set(data) != {'gateway', 'rfReady', 'estop'}
        or not all(type(v) is bool for v in data.values())
    ):
        raise ValueError('Invalid hub status')
    return data


def main() -> None:
    if input('[U]SB settings or [S]tatus over TLS? ').strip().lower() == 's':
        if not getattr(ssl, 'HAS_PSK', False):
            raise SystemExit('TLS checks require Python 3.13+ with PSK support')
        print(status(input('Hub address: ').strip(), getpass.getpass('LAN key: ')))
        return
    import serial  # type: ignore[import-untyped]

    with serial.Serial(input('Hub USB port: ').strip(), 115200, timeout=0.25, write_timeout=2) as port:
        time.sleep(2)
        print('LAN API is', exchange(port))
        action = input('[E]nable with a new key, [D]isable or Enter to leave unchanged: ').strip().lower()
        if action not in ('e', 'd'):
            return
        value = 'off'
        if action == 'e':
            value = secrets.token_hex(32)
            print('Save this private key now. It will replace any existing key.\n', value)
        if input('Type APPLY to save and restart the hub: ') == 'APPLY':
            print(exchange(port, value))


if __name__ == '__main__':
    main()

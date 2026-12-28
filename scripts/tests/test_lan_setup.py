from unittest.mock import Mock

import pytest
from lan_setup import exchange, status


def test_read_then_rotate():
    port = Mock()
    port.read_until.side_effect = [
        b'boot',
        b'$SYS$|Response|Lan|disabled\r\n',
        b'$SYS$|Success|Saved config, restarting...\r\n',
    ]
    assert exchange(port) == 'disabled'
    port.write.assert_called_with(b'$lan\r\n')
    assert exchange(port, 'a' * 64) == 'Restarting'
    port.write.assert_called_with(b'$lan ' + b'a' * 64 + b'\r\n')


def test_disable_rejected():
    port = Mock()
    port.read_until.return_value = b'$SYS$|Error|Failed'
    with pytest.raises(RuntimeError):
        exchange(port, 'off')
    port.write.assert_called_once_with(b'$lan off\r\n')


def test_invalid_key():
    port = Mock()
    with pytest.raises(ValueError):
        exchange(port, 'a' * 63 + '\n')
    port.write.assert_not_called()
    with pytest.raises(ValueError):
        status('localhost', 'not a key')


@pytest.mark.parametrize('wrong_key', [False, True])
def test_tls_status(monkeypatch, wrong_key):
    import socket
    import ssl
    from concurrent.futures import ThreadPoolExecutor

    if not getattr(ssl, 'HAS_PSK', False):
        pytest.skip('OpenSSL PSK support required')
    key = bytes(range(32))
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.maximum_version = ssl.TLSVersion.TLSv1_2
    ctx.set_ciphers('PSK-AES128-GCM-SHA256')
    ctx.set_psk_server_callback(lambda identity: key if identity == 'openshock' else b'')
    client, server = socket.socketpair()
    with client, server:
        server.settimeout(4)
        client.settimeout(4)
        monkeypatch.setattr(socket, 'create_connection', lambda *a, **kw: client)

        def serve():
            with ctx.wrap_socket(server, server_side=True) as conn:
                assert conn.recv(128) == b'{"op":"status"}\n'
                conn.sendall(b'{"estop":false,"gateway":true,"rfReady":true}\n')

        with ThreadPoolExecutor(1) as pool:
            task = pool.submit(serve)
            if wrong_key:
                with pytest.raises(ssl.SSLError):
                    status('localhost', 'ff' * 32)
                with pytest.raises(ssl.SSLError):
                    task.result()
                return
            assert status('localhost', key.hex()) == dict(estop=False, gateway=True, rfReady=True)
            task.result()

import { AccountLinkStatusEvent } from '#lib/_fbs/open-shock/serialization/local/account-link-status-event.js';
import { HubToLocalMessagePayload } from '#lib/_fbs/open-shock/serialization/local/hub-to-local-message-payload.js';
import { HubToLocalMessage } from '#lib/_fbs/open-shock/serialization/local/hub-to-local-message.js';
import { OtaChannel } from '#lib/_fbs/open-shock/serialization/local/ota-channel.js';
import { OtaSettings } from '#lib/_fbs/open-shock/serialization/local/ota-settings.js';
import { ReadyMessage } from '#lib/_fbs/open-shock/serialization/local/ready-message.js';
import { WifiGotIpEvent } from '#lib/_fbs/open-shock/serialization/local/wifi-got-ip-event.js';
import { Builder } from 'flatbuffers';
import { toast } from 'svelte-sonner';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { hubState } from './stores/index.js';
import { ConnectionState, WebSocketClient } from './WebSocketClient.js';

vi.mock('svelte-sonner', () => ({
  toast: { error: vi.fn(), success: vi.fn(), info: vi.fn() },
}));

class FakeWebSocket {
  static readonly OPEN = 1;
  static all: FakeWebSocket[] = [];
  static get last() {
    return FakeWebSocket.all.at(-1)!;
  }

  readyState = 0;
  protocol = '';
  bufferedAmount = 0;
  onopen: (() => void) | null = null;
  onclose: ((ev: { wasClean: boolean; reason: string }) => void) | null = null;
  onerror: (() => void) | null = null;
  onmessage: ((ev: { data: ArrayBuffer }) => void) | null = null;
  close = vi.fn();
  send = vi.fn();
  requestedProtocol: string;

  constructor(_url: string, protocol: string) {
    this.requestedProtocol = protocol;
    FakeWebSocket.all.push(this);
  }

  open(protocol = this.requestedProtocol) {
    this.readyState = FakeWebSocket.OPEN;
    this.protocol = protocol;
    this.onopen?.();
  }
  /** What a browser does with a failed handshake or a broken connection: an error, then an unclean close. */
  fail() {
    this.onerror?.();
    this.onclose?.({ wasClean: false, reason: '' });
  }
  receive(message: Uint8Array) {
    this.onmessage?.({ data: new Uint8Array(message).buffer });
  }
}

function finish(b: Builder, type: HubToLocalMessagePayload, payload: number): Uint8Array {
  b.finish(HubToLocalMessage.createHubToLocalMessage(b, type, payload));
  return b.asUint8Array();
}

function readyMessage(): Uint8Array {
  const b = new Builder(256);
  const domain = b.createString('fw.example.org');
  const ota = OtaSettings.createOtaSettings(b, true, domain, OtaChannel.Stable, 30, true, false);
  const outputs = ReadyMessage.createGpioValidOutputsVector(b, [4, 15]);
  ReadyMessage.startReadyMessage(b);
  ReadyMessage.addAccountLinked(b, true);
  ReadyMessage.addGpioValidOutputs(b, outputs);
  ReadyMessage.addRfTxPin(b, 15);
  ReadyMessage.addOta(b, ota);
  return finish(b, HubToLocalMessagePayload.ReadyMessage, ReadyMessage.endReadyMessage(b));
}

/** The migration firmware's layout: slot 3 is the config table, and the pins come one slot later. */
function migrationReadyMessage(): Uint8Array {
  const b = new Builder(256);
  b.startObject(1);
  const config = b.endObject();
  const inputs = ReadyMessage.createGpioValidInputsVector(b, [34, 35]);
  const outputs = ReadyMessage.createGpioValidOutputsVector(b, [4, 15]);
  b.startObject(7);
  b.addFieldInt8(2, 1, 0);
  b.addFieldOffset(3, config, 0);
  b.addFieldOffset(4, inputs, 0);
  b.addFieldOffset(5, outputs, 0);
  return finish(b, HubToLocalMessagePayload.ReadyMessage, b.endObject());
}

const client = WebSocketClient.Instance;
const fetchMock = vi.fn<typeof fetch>();

/** Runs until the next connection attempt and returns how long that took. */
async function nextAttempt(): Promise<number> {
  const count = FakeWebSocket.all.length;
  let waited = 0;
  while (FakeWebSocket.all.length === count) {
    await vi.advanceTimersByTimeAsync(100);
    waited += 100;
    if (waited > 20_000) throw new Error('No connection attempt');
  }
  return waited;
}

function connectReady() {
  client.Connect();
  FakeWebSocket.last.open();
  FakeWebSocket.last.receive(readyMessage());
}

beforeEach(() => {
  vi.useFakeTimers();
  vi.stubGlobal('WebSocket', FakeWebSocket);
  vi.stubGlobal('fetch', fetchMock);
  vi.spyOn(console, 'error').mockImplementation(() => {});
  fetchMock.mockReset().mockRejectedValue(new TypeError('Failed to fetch'));
  vi.mocked(toast.error).mockClear();
  FakeWebSocket.all = [];
});

afterEach(async () => {
  // The client is a singleton: leave it disconnected with its counters reset
  client.Disconnect();
  await vi.advanceTimersByTimeAsync(1000);
  connectReady();
  client.Disconnect();
  await vi.advanceTimersByTimeAsync(1000);
  hubState.config = null;
  vi.useRealTimers();
  vi.unstubAllGlobals();
  vi.restoreAllMocks();
});

describe('readiness', () => {
  it('asks for the v2 subprotocol and is only connected once Ready arrives', () => {
    client.Connect();
    const socket = FakeWebSocket.last;
    expect(socket.requestedProtocol).toBe('flatbuffers.v2');

    socket.open();
    expect(client.ConnectionState).toBe(ConnectionState.CONNECTING);
    expect(hubState.connected).toBe(false);
    expect(client.Send('x')).toBe(false);
    expect(socket.send).not.toHaveBeenCalled();

    socket.receive(readyMessage());
    expect(client.ConnectionState).toBe(ConnectionState.CONNECTED);
    expect(hubState.connected).toBe(true);
    expect(hubState.config?.rf.txPin).toBe(15);
    expect(client.Send('x')).toBe(true);
  });

  it('ignores late Ready during an intentional disconnect', async () => {
    client.Connect();
    FakeWebSocket.last.open();
    const epoch = hubState.connectionEpoch;
    client.Disconnect();
    client.Disconnect();
    FakeWebSocket.last.receive(readyMessage());
    expect(hubState.connectionEpoch).toBe(epoch);
    expect(hubState.connected).toBe(false);
    await vi.advanceTimersByTimeAsync(1000);
    expect(client.ConnectionState).toBe(ConnectionState.DISCONNECTED);
    expect(FakeWebSocket.all).toHaveLength(1);
  });

  it('does not report an outage when an intentional close fails', () => {
    connectReady();
    client.Disconnect();
    FakeWebSocket.last.fail();
    expect(toast.error).not.toHaveBeenCalled();
    expect(client.ConnectionState).toBe(ConnectionState.DISCONNECTED);
  });

  it('clears old pin choices when the next Ready omits them', () => {
    hubState.gpioValidInputs = new Int8Array([34]);
    connectReady();
    expect(hubState.gpioValidInputs).toHaveLength(0);
  });

  it('gives up on a hub that never gets ready', async () => {
    client.Connect();
    FakeWebSocket.last.open();
    expect(await nextAttempt()).toBeGreaterThanOrEqual(10_000);
  });

  it('is not connected after a clean close either, until the next Ready', async () => {
    connectReady();
    FakeWebSocket.last.onclose?.({ wasClean: true, reason: '' });
    expect(hubState.connected).toBe(false);

    await nextAttempt();
    FakeWebSocket.last.open();
    FakeWebSocket.last.receive(readyMessage());
    expect(hubState.connected).toBe(true);
  });
});

describe('backoff', () => {
  it('backs off with one toast when the hub accepts and drops every connection', async () => {
    client.Connect();
    const delays: number[] = [];
    for (let i = 0; i < 6; i++) {
      FakeWebSocket.last.open();
      FakeWebSocket.last.onclose?.({ wasClean: false, reason: '' });
      delays.push(await nextAttempt());
    }
    expect(delays).toEqual([200, 400, 800, 1600, 3200, 5000]);
    expect(toast.error).toHaveBeenCalledTimes(1);
    // The handshake worked, so the versions match
    expect(hubState.incompatible).toBe(false);
  });

  it('starts over after a Ready', async () => {
    client.Connect();
    for (let i = 0; i < 4; i++) {
      FakeWebSocket.last.fail();
      await nextAttempt();
    }
    FakeWebSocket.last.open();
    FakeWebSocket.last.receive(readyMessage());
    FakeWebSocket.last.fail();
    expect(await nextAttempt()).toBe(200);
    expect(toast.error).toHaveBeenCalledTimes(2);
  });
});

describe('protocol mismatch', () => {
  it('distinguishes repeated refusals from a confirmed version mismatch', async () => {
    fetchMock.mockImplementation(async () => new Response('{}'));
    client.Connect();
    FakeWebSocket.last.fail();
    await nextAttempt();
    expect(hubState.incompatible).toBe(false); // Once can be a restarting hub

    FakeWebSocket.last.fail();
    await nextAttempt();
    expect(hubState.handshakeRefused).toBe(true);
    expect(hubState.incompatible).toBe(false);

    FakeWebSocket.last.open();
    expect(hubState.handshakeRefused).toBe(false);
    FakeWebSocket.last.receive(readyMessage());
    expect(hubState.incompatible).toBe(false);
  });

  it('is not reported when the hub is unreachable', async () => {
    client.Connect();
    for (let i = 0; i < 4; i++) {
      FakeWebSocket.last.fail();
      await nextAttempt();
    }
    expect(fetchMock).toHaveBeenCalled();
    expect(hubState.incompatible).toBe(false);
  });

  it('is reported when the socket opens without the subprotocol', async () => {
    client.Connect();
    FakeWebSocket.last.open('');
    expect(hubState.incompatible).toBe(true);
    expect(hubState.connected).toBe(false);
    expect(await nextAttempt()).toBe(5000);
  });

  it("is reported for another version's Ready message, which is not applied", () => {
    hubState.accountLinked = false;
    const epoch = hubState.connectionEpoch;
    client.Connect();
    FakeWebSocket.last.open();
    FakeWebSocket.last.receive(migrationReadyMessage());

    expect(hubState.incompatible).toBe(true);
    expect(hubState.connected).toBe(false);
    expect(hubState.config).toBeNull();
    expect(hubState.accountLinked).toBe(false);
    expect(hubState.connectionEpoch).toBe(epoch);
  });

  it('keeps the connection when handling any other message fails', () => {
    connectReady();
    vi.mocked(toast.info).mockImplementationOnce(() => {
      throw new Error('Unreadable');
    });
    const ip = new Builder(64);
    const gotIp = WifiGotIpEvent.createWifiGotIpEvent(ip, ip.createString('10.0.0.2'));
    FakeWebSocket.last.receive(finish(ip, HubToLocalMessagePayload.WifiGotIpEvent, gotIp));
    expect(toast.error).toHaveBeenCalledWith('Received an invalid message from the hub');
    expect(hubState.connected).toBe(true);

    const b = new Builder(64);
    const event = AccountLinkStatusEvent.createAccountLinkStatusEvent(b, false);
    FakeWebSocket.last.receive(finish(b, HubToLocalMessagePayload.AccountLinkStatusEvent, event));
    expect(hubState.accountLinked).toBe(false);
  });
});

describe('browser network events', () => {
  it('drops the connection when the device goes offline and retries at once when back', async () => {
    connectReady();
    window.dispatchEvent(new Event('offline'));
    expect(hubState.connected).toBe(false);

    for (let i = 0; i < 4; i++) {
      await nextAttempt();
      FakeWebSocket.last.fail();
    }
    const count = FakeWebSocket.all.length;
    window.dispatchEvent(new Event('online'));
    expect(FakeWebSocket.all).toHaveLength(count + 1);
  });

  it('checks a connection that may have died while the page was hidden', async () => {
    connectReady();
    fetchMock.mockImplementation(async () => new Response('{}'));
    document.dispatchEvent(new Event('visibilitychange'));
    await vi.advanceTimersByTimeAsync(0);
    expect(hubState.connected).toBe(true);

    fetchMock.mockRejectedValue(new TypeError('Failed to fetch'));
    document.dispatchEvent(new Event('visibilitychange'));
    await vi.advanceTimersByTimeAsync(0);
    expect(hubState.connected).toBe(false);
  });
});

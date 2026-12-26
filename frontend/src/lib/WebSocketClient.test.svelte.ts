import { hubState } from '#lib/stores/index.js';
import {
  buildErrorMessage,
  buildReadyMessage,
  buildReadyMessageV2,
} from '#lib/testing/hubMessages.js';
import { ConnectionState, WebSocketClient } from '#lib/WebSocketClient.js';
import { toast } from 'svelte-sonner';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';

class FakeSocket {
  static OPEN = 1;
  static all: FakeSocket[] = [];
  static get last() {
    return FakeSocket.all[FakeSocket.all.length - 1];
  }

  readyState = 0;
  protocol = '';
  onopen: (() => void) | null = null;
  onclose: ((ev: { wasClean: boolean; reason: string }) => void) | null = null;
  onerror: (() => void) | null = null;
  onmessage: ((ev: { data: ArrayBuffer }) => void) | null = null;
  close = vi.fn();

  constructor(
    readonly url: string,
    readonly offered: string
  ) {
    FakeSocket.all.push(this);
  }

  open(protocol = this.offered) {
    this.readyState = FakeSocket.OPEN;
    this.protocol = protocol;
    this.onopen?.();
  }
  drop(wasClean = false) {
    this.onclose?.({ wasClean, reason: '' });
  }
  receive(data: ArrayBuffer) {
    this.onmessage?.({ data });
  }
}

let client: WebSocketClient;

beforeEach(() => {
  vi.useFakeTimers();
  vi.stubGlobal('WebSocket', FakeSocket);
  for (const method of ['error', 'warn', 'log'] as const) {
    vi.spyOn(console, method).mockImplementation(() => {});
  }
  vi.spyOn(toast, 'error');
  FakeSocket.all = [];
  hubState.connection = 'connecting';
  hubState.config = null;
  client = new WebSocketClient();
  client.Connect();
});

afterEach(() => {
  client.Disconnect();
  vi.useRealTimers();
  vi.unstubAllGlobals();
  vi.restoreAllMocks();
});

/** Time until the client opens its next socket. */
function measureReconnect(): number {
  const sockets = FakeSocket.all.length;
  let ms = 0;
  while (FakeSocket.all.length === sockets && ms < 20_000) {
    vi.advanceTimersByTime(100);
    ms += 100;
  }
  return ms;
}

describe('WebSocketClient', () => {
  it('offers the migration subprotocol and is ready only after the Ready message', () => {
    expect(FakeSocket.last.offered).toBe('flatbuffers');
    FakeSocket.last.open();
    expect(client.ConnectionState).toBe(ConnectionState.CONNECTED);
    expect(hubState.isReady).toBe(false);

    FakeSocket.last.receive(buildReadyMessage());
    expect(hubState.isReady).toBe(true);
    expect(hubState.config?.rf.txPin).toBe(15);
    expect(Array.from(hubState.gpioValidOutputs)).toEqual([4, 15]);
  });

  it('backs off and reports once when a full hub accepts and then drops each socket', () => {
    const delays: number[] = [];
    for (let i = 0; i < 7; i++) {
      expect(FakeSocket.last.offered).toBe('flatbuffers');
      FakeSocket.last.open();
      FakeSocket.last.drop();
      delays.push(measureReconnect());
    }

    expect(delays).toEqual([200, 400, 800, 1600, 3200, 5000, 5000]);
    expect(toast.error).toHaveBeenCalledTimes(1);
    expect(hubState.connection).toBe('lost');
  });

  it('starts over with the shortest delay after a Ready', () => {
    for (let i = 0; i < 3; i++) {
      FakeSocket.last.open();
      FakeSocket.last.drop();
      measureReconnect();
    }
    FakeSocket.last.open();
    FakeSocket.last.receive(buildReadyMessage());
    expect(hubState.connection).toBe('ready');

    FakeSocket.last.drop();
    expect(measureReconnect()).toBe(200);
  });

  it('marks the connection lost on a clean close too', () => {
    FakeSocket.last.open();
    FakeSocket.last.receive(buildReadyMessage());
    FakeSocket.last.drop(true);
    expect(hubState.connection).toBe('lost');
    expect(hubState.isReady).toBe(false);
  });

  it('reconnects when the hub never sends Ready', () => {
    FakeSocket.last.open();
    vi.advanceTimersByTime(10_200);
    expect(FakeSocket.all).toHaveLength(2);
    expect(hubState.connection).toBe('lost');
  });

  it('detects a 2.0 hub after it refused the migration subprotocol, and stops retrying', () => {
    FakeSocket.last.onerror?.();
    measureReconnect();
    expect(FakeSocket.last.offered).toBe('flatbuffers.v2');

    FakeSocket.last.open();
    expect(hubState.connection).toBe('incompatible');
    expect(FakeSocket.last.close).toHaveBeenCalled();

    vi.advanceTimersByTime(60_000);
    expect(FakeSocket.all).toHaveLength(2);
  });

  it('goes back to the migration subprotocol when the probe is refused as well', () => {
    FakeSocket.last.onerror?.();
    measureReconnect();
    FakeSocket.last.onerror?.();
    measureReconnect();
    expect(FakeSocket.last.offered).toBe('flatbuffers');

    FakeSocket.last.open();
    FakeSocket.last.receive(buildReadyMessage());
    expect(hubState.connection).toBe('ready');
  });

  it('does not take a probe accepted without a subprotocol for a 2.0 hub', () => {
    FakeSocket.last.onerror?.();
    measureReconnect();
    FakeSocket.last.open('');
    expect(hubState.connection).toBe('lost');
    measureReconnect();
    expect(FakeSocket.last.offered).toBe('flatbuffers');
  });

  it("asks for a reload on 2.0's Ready layout and applies none of it", () => {
    FakeSocket.last.open();
    FakeSocket.last.receive(buildReadyMessage());
    const outputs = hubState.gpioValidOutputs;
    FakeSocket.last.drop();
    measureReconnect();

    FakeSocket.last.open();
    FakeSocket.last.receive(buildReadyMessageV2());
    expect(hubState.connection).toBe('incompatible');
    expect(hubState.gpioValidOutputs).toBe(outputs);
    expect(hubState.config?.rf.txPin).toBe(15);

    vi.advanceTimersByTime(60_000);
    expect(FakeSocket.all).toHaveLength(2);
  });

  it('shows readable text for hub error codes', () => {
    FakeSocket.last.open();
    FakeSocket.last.receive(buildErrorMessage('too_many_credentials'));
    expect(toast.error).toHaveBeenLastCalledWith(expect.stringContaining('Forget one'));
    FakeSocket.last.receive(buildErrorMessage('something_else'));
    expect(toast.error).toHaveBeenLastCalledWith('something_else');
  });

  it('survives a truncated message', () => {
    FakeSocket.last.open();
    FakeSocket.last.receive(new ArrayBuffer(2));
    expect(client.ConnectionState).toBe(ConnectionState.CONNECTED);
  });
});

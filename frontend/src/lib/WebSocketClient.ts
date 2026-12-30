import { hubState } from '#lib/stores/index.js';
import { getApiBaseUrl, getDeviceHostname } from '#lib/utils/localRedirect.js';
import { isArrayBuffer, isString } from '@openshock/svelte-core/typeguards';
import { toast } from 'svelte-sonner';
import { WebSocketMessageBinaryHandler } from './MessageHandlers';

export enum ConnectionState {
  DISCONNECTED = 0,
  DISCONNECTING,
  /** Includes an open socket whose Ready message has not arrived yet. */
  CONNECTING,
  /** The hub's Ready message was received and understood. */
  CONNECTED,
}

export type ConnectionStateChangeHandler = (state: ConnectionState) => void;

/**
 * Names the message layout. It changes whenever that breaks, so that a page left open across a firmware update (or a
 * rollback) is refused instead of misreading the other version's messages. Must match WebSocketEndpoint.cpp.
 */
export const WS_SUBPROTOCOL = 'flatbuffers.v2';

const RECONNECT_DELAY_MIN_MS = 200;
const RECONNECT_DELAY_MAX_MS = 5000;
// From starting to connect to the Ready message
const READY_TIMEOUT_MS = 10000;
const REACHABLE_TIMEOUT_MS = 5000;
// Handshakes refused in a row before asking whether the hub is there at all; one can just be a restarting hub
const REFUSALS_BEFORE_CHECK = 2;

/** Whether the hub answers plain HTTP. */
async function isHubReachable(): Promise<boolean> {
  const abort = new AbortController();
  const timer = setTimeout(() => abort.abort(), REACHABLE_TIMEOUT_MS);
  try {
    const res = await fetch(getApiBaseUrl() + '/api/board', {
      cache: 'no-store',
      signal: abort.signal,
    });
    return res.ok;
  } catch {
    return false;
  } finally {
    clearTimeout(timer);
  }
}

export class WebSocketClient {
  public static readonly Instance = new WebSocketClient();

  #socket: WebSocket | null = null;

  #connectionState: ConnectionState = ConnectionState.DISCONNECTED;
  #connectionStateChangeHandlers: ConnectionStateChangeHandler[] = [];
  private set ConnectionState(value: ConnectionState) {
    if (this.#connectionState !== value) {
      this.#connectionState = value;
      hubState.connected = value === ConnectionState.CONNECTED;
      this.#connectionStateChangeHandlers.forEach((handler) => handler(value));
    }
  }
  public get ConnectionState(): ConnectionState {
    return this.#connectionState;
  }
  public addConnectionStateChangeHandler(handler: ConnectionStateChangeHandler) {
    this.#connectionStateChangeHandlers.push(handler);
  }
  public removeConnectionStateChangeHandler(handler: ConnectionStateChangeHandler) {
    const index = this.#connectionStateChangeHandlers.indexOf(handler);
    if (index !== -1) {
      this.#connectionStateChangeHandlers.splice(index, 1);
    }
  }

  #autoReconnect = false;
  #reconnectDelayMs = RECONNECT_DELAY_MIN_MS;
  #reconnectTimer: ReturnType<typeof setTimeout> | null = null;
  #abortTimer: ReturnType<typeof setTimeout> | null = null;
  #readyTimer: ReturnType<typeof setTimeout> | null = null;
  #outageReported = false;
  #opened = false;
  #refusals = 0;
  #checkingReachable = false;
  #observingBrowser = false;

  public Connect() {
    const connectionState = this.ConnectionState;
    if (
      connectionState === ConnectionState.CONNECTED ||
      connectionState === ConnectionState.CONNECTING
    ) {
      return;
    }

    this.clearTimers();
    this.AbortWebSocket();

    this.#autoReconnect = true;
    this.observeBrowser();
    this.#opened = false;
    this.ConnectionState = ConnectionState.CONNECTING;

    const hostname = getDeviceHostname();
    if (!hostname) {
      console.error('[WS] ERROR: Failed to get WebSocket hostname');
      this.ReconnectIfWanted();
      return;
    }

    // The firmware serves /ws from the same HTTP server as the page (port 80).
    try {
      this.#socket = new WebSocket(`ws://${hostname}/ws`, WS_SUBPROTOCOL);
    } catch (e) {
      console.error('[WS] ERROR: Failed to create the WebSocket: ', e);
      this.ReconnectIfWanted();
      return;
    }
    this.#socket.binaryType = 'arraybuffer';
    this.#socket.onopen = this.handleOpen.bind(this);
    this.#socket.onclose = this.handleClose.bind(this);
    this.#socket.onerror = this.handleError.bind(this);
    this.#socket.onmessage = this.handleMessage.bind(this);
    this.#readyTimer = setTimeout(() => {
      this.#readyTimer = null;
      console.error('[WS] ERROR: The hub did not get ready in time');
      this.handleLost();
    }, READY_TIMEOUT_MS);
  }
  public Disconnect() {
    if (this.ConnectionState === ConnectionState.DISCONNECTING) return;
    this.#autoReconnect = false;
    this.#refusals = 0;
    this.clearTimers();

    if (this.ConnectionState === ConnectionState.DISCONNECTED) return;
    this.ConnectionState = ConnectionState.DISCONNECTING;

    if (this.#socket) {
      try {
        // Only the close event may finish shutdown. Ignore queued Ready frames and errors.
        this.#socket.onopen = null;
        this.#socket.onmessage = null;
        this.#socket.onerror = null;
        this.#socket.close();
        this.#abortTimer = setTimeout(() => {
          this.#abortTimer = null;
          this.AbortWebSocket();
        }, 1000);
      } catch {
        console.warn('[WS] Failed to gracefully close WebSocket connection, forcing close');
        this.AbortWebSocket();
      }
    }
  }
  private clearTimers() {
    if (this.#reconnectTimer !== null) {
      clearTimeout(this.#reconnectTimer);
      this.#reconnectTimer = null;
    }
    if (this.#abortTimer !== null) {
      clearTimeout(this.#abortTimer);
      this.#abortTimer = null;
    }
    this.clearReadyTimer();
  }
  private clearReadyTimer() {
    if (this.#readyTimer !== null) {
      clearTimeout(this.#readyTimer);
      this.#readyTimer = null;
    }
  }
  private ReconnectIfWanted() {
    this.AbortWebSocket();
    if (!this.#autoReconnect || this.#reconnectTimer !== null) {
      return;
    }

    const delay = this.#reconnectDelayMs;
    this.#reconnectDelayMs = Math.min(this.#reconnectDelayMs * 2, RECONNECT_DELAY_MAX_MS);
    this.#reconnectTimer = setTimeout(() => {
      this.#reconnectTimer = null;
      this.Connect();
    }, delay);
  }

  /** Bytes queued but not yet sent; 0 when there is no socket. */
  public get BufferedAmount(): number {
    return this.#socket?.bufferedAmount ?? 0;
  }

  public Send(data: string | Blob | BufferSource): boolean {
    if (
      this.ConnectionState !== ConnectionState.CONNECTED ||
      !this.#socket ||
      this.#socket.readyState !== WebSocket.OPEN
    ) {
      return false;
    }

    this.#socket.send(data);
    return true;
  }

  private handleOpen() {
    if (!this.#socket) {
      console.error('[WS] ERROR: Socket not initialized');
      this.ReconnectIfWanted();
      return;
    }

    this.#opened = true;
    hubState.handshakeRefused = false;
    this.#refusals = 0;

    // Browsers fail the handshake themselves when the hub doesn't pick the subprotocol; this is for any that don't
    if (this.#socket.protocol !== WS_SUBPROTOCOL) this.MarkIncompatible();

    // Only Ready ends an outage, so a dropped connection cannot restart the backoff.
  }

  /** For the message handler: the hub's Ready message was applied. */
  public MarkReady() {
    if (!this.#socket) return;
    this.clearReadyTimer();
    this.#reconnectDelayMs = RECONNECT_DELAY_MIN_MS;
    this.#outageReported = false;
    this.#refusals = 0;
    hubState.incompatible = false;
    this.ConnectionState = ConnectionState.CONNECTED;
  }

  /**
   * The hub's firmware speaks another version of the protocol than this page, which only a reload can fix. Keeps
   * retrying, slowly, in case the hub is still in the middle of an update.
   */
  public MarkIncompatible() {
    console.error('[WS] ERROR: The hub speaks another version of the protocol');
    hubState.incompatible = true;
    this.#reconnectDelayMs = RECONNECT_DELAY_MAX_MS;
    this.ReconnectIfWanted();
  }

  private handleClose(ev: CloseEvent) {
    if (!this.#autoReconnect) {
      this.clearTimers();
      this.AbortWebSocket();
      return;
    }
    if (ev.wasClean) {
      console.log('[WS] Received disconnect: ', ev.reason);
      this.ReconnectIfWanted();
      return;
    }
    console.error('[WS] ERROR: Connection closed unexpectedly');
    if (!this.#opened) this.handleRefused();
    this.handleLost();
  }
  private handleError() {
    console.error('[WS] ERROR: Connection error');
    if (!this.#opened) this.handleRefused();
    this.handleLost();
  }
  private handleLost() {
    // Report each outage once, not every failed reconnect attempt.
    if (!this.#outageReported) {
      this.#outageReported = true;
      toast.error('Lost the connection to the hub');
    }
    this.ReconnectIfWanted();
  }

  // The browser doesn't say why a handshake failed. If the hub answers HTTP all the same, it refused this page.
  private async handleRefused() {
    this.#refusals++;
    if (this.#refusals < REFUSALS_BEFORE_CHECK || this.#checkingReachable) return;
    this.#checkingReachable = true;
    const reachable = await isHubReachable();
    this.#checkingReachable = false;
    // A handshake went through, or Disconnect() was called, in the meantime
    if (this.#refusals === 0 || !this.#autoReconnect) return;
    // HTTP reachability cannot distinguish a full client table from a protocol mismatch.
    hubState.handshakeRefused = reachable;
  }

  private observeBrowser() {
    if (this.#observingBrowser) return;
    this.#observingBrowser = true;
    // A phone leaving the hub's network can leave the socket looking open for minutes. navigator.onLine is no reason
    // not to try, though: some systems call a network without internet offline.
    window.addEventListener('offline', () => {
      if (this.ConnectionState === ConnectionState.CONNECTED) this.handleLost();
    });
    window.addEventListener('online', () => this.retryNow());
    document.addEventListener('visibilitychange', () => {
      if (document.visibilityState !== 'visible') return;
      if (this.ConnectionState === ConnectionState.CONNECTED) this.verifyConnection();
      else this.retryNow();
    });
  }
  private retryNow() {
    if (this.#reconnectTimer === null) return;
    this.#reconnectDelayMs = RECONNECT_DELAY_MIN_MS;
    this.Connect();
  }
  // A socket that died while the phone slept doesn't say so until something is sent
  private async verifyConnection() {
    const socket = this.#socket;
    if (await isHubReachable()) return;
    if (this.#socket === socket && this.ConnectionState === ConnectionState.CONNECTED) {
      this.handleLost();
    }
  }
  private handleMessage(msg: MessageEvent<string | ArrayBuffer | Blob>) {
    if (!msg.data) {
      console.warn('[WS] Received empty message');
      return;
    }

    if (isArrayBuffer(msg.data)) {
      WebSocketMessageBinaryHandler(this, msg.data);
      return;
    }

    if (isString(msg.data)) {
      console.warn('[WS] Text messages are not supported, received: ', msg.data);
      return;
    }

    console.warn('[WS] Received unknown message type: ', msg.data);
  }
  private AbortWebSocket() {
    this.clearReadyTimer();
    if (this.#socket) {
      try {
        this.#socket.onclose = null;
        this.#socket.onerror = null;
        this.#socket.onmessage = null;
        this.#socket.onopen = null;
        this.#socket.close();
      } catch (e) {
        console.error(e);
      }
    }
    this.#socket = null;
    this.ConnectionState = ConnectionState.DISCONNECTED;
  }
}

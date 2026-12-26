import { hubState } from '#lib/stores/index.js';
import { getDeviceHostname } from '#lib/utils/localRedirect.js';
import { isArrayBuffer, isString } from '@openshock/svelte-core/typeguards';
import { toast } from 'svelte-sonner';
import { WebSocketMessageBinaryHandler } from './MessageHandlers';

export enum ConnectionState {
  DISCONNECTED = 0,
  DISCONNECTING,
  CONNECTING,
  CONNECTED,
}

export type ConnectionStateChangeHandler = (state: ConnectionState) => void;

const RECONNECT_DELAY_MIN_MS = 200;
const RECONNECT_DELAY_MAX_MS = 5000;
const READY_TIMEOUT_MS = 10_000;

// The message layout this page speaks.
const SUBPROTOCOL = 'flatbuffers';
// Firmware 2.0's layout, which this page cannot read. Only ever offered to find out that the hub was updated under us.
const NEWER_SUBPROTOCOL = 'flatbuffers.v2';

export class WebSocketClient {
  public static readonly Instance = new WebSocketClient();

  #socket: WebSocket | null = null;

  #connectionState: ConnectionState = ConnectionState.DISCONNECTED;
  #connectionStateChangeHandlers: ConnectionStateChangeHandler[] = [];
  private set ConnectionState(value: ConnectionState) {
    if (this.#connectionState !== value) {
      this.#connectionState = value;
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
  // Whether the current socket completed its handshake
  #opened = false;
  // A refused subprotocol looks like any other failed handshake, so after one of those the next attempt offers the
  // newer subprotocol instead. If the hub accepts that, reconnecting is pointless and the page has to be reloaded.
  #probeNewer = false;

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
    this.ConnectionState = ConnectionState.CONNECTING;

    const hostname = getDeviceHostname();
    if (!hostname) {
      console.error('[WS] ERROR: Failed to get WebSocket hostname');
      this.ReconnectIfWanted();
      return;
    }

    this.#opened = false;
    // The firmware serves /ws from the same HTTP server as the page (port 80).
    this.#socket = new WebSocket(
      `ws://${hostname}/ws`,
      this.#probeNewer ? NEWER_SUBPROTOCOL : SUBPROTOCOL
    );
    this.#socket.binaryType = 'arraybuffer';
    this.#socket.onopen = this.handleOpen.bind(this);
    this.#socket.onclose = this.handleClose.bind(this);
    this.#socket.onerror = this.handleError.bind(this);
    this.#socket.onmessage = this.handleMessage.bind(this);
  }
  public Disconnect() {
    this.#autoReconnect = false;
    this.clearTimers();

    const connectionState = this.ConnectionState;
    if (
      connectionState === ConnectionState.DISCONNECTED ||
      connectionState === ConnectionState.DISCONNECTING
    ) {
      return;
    }
    this.ConnectionState = ConnectionState.DISCONNECTING;

    if (this.#socket) {
      try {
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
  /** The hub's Ready message was handled: only now is the connection usable, as a full hub opens and then drops us. */
  public MarkReady() {
    this.clearReadyTimer();
    this.#reconnectDelayMs = RECONNECT_DELAY_MIN_MS;
    this.#outageReported = false;
    hubState.connection = 'ready';
  }
  /** The hub speaks a message layout this page doesn't. Retrying can't help, only loading the hub's own page can. */
  public MarkIncompatible() {
    console.error('[WS] ERROR: The hub runs a different firmware version than this page');
    this.#autoReconnect = false;
    this.clearTimers();
    this.AbortWebSocket();
    hubState.connection = 'incompatible';
  }
  private clearReadyTimer() {
    if (this.#readyTimer !== null) {
      clearTimeout(this.#readyTimer);
      this.#readyTimer = null;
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
  }
  private ReconnectIfWanted() {
    this.AbortWebSocket();
    hubState.connection = 'lost';
    if (!this.#autoReconnect || this.#reconnectTimer !== null) {
      return;
    }

    this.#probeNewer = !this.#opened && !this.#probeNewer;

    const delay = this.#reconnectDelayMs;
    this.#reconnectDelayMs = Math.min(this.#reconnectDelayMs * 2, RECONNECT_DELAY_MAX_MS);
    this.#reconnectTimer = setTimeout(() => {
      this.#reconnectTimer = null;
      this.Connect();
    }, delay);
  }

  public Send(data: string | Blob | BufferSource): boolean {
    if (!this.#socket || this.#socket.readyState !== WebSocket.OPEN) {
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

    if (this.#socket.protocol === NEWER_SUBPROTOCOL) {
      this.MarkIncompatible();
      return;
    }
    if (this.#probeNewer) {
      // Accepted without agreeing on a subprotocol, which says nothing. Go back to the regular one.
      this.ReconnectIfWanted();
      return;
    }

    this.#opened = true;
    this.ConnectionState = ConnectionState.CONNECTED;
    this.#readyTimer = setTimeout(() => {
      this.#readyTimer = null;
      console.error('[WS] ERROR: The hub never sent its Ready message');
      this.ReconnectIfWanted();
    }, READY_TIMEOUT_MS);
  }
  private handleClose(ev: CloseEvent) {
    if (!ev.wasClean) {
      console.error('[WS] ERROR: Connection closed unexpectedly');
      // Report each outage once, not every failed reconnect attempt.
      if (!this.#outageReported) {
        this.#outageReported = true;
        toast.error('Websocket connection closed unexpectedly');
      }
    } else {
      console.log('[WS] Received disconnect: ', ev.reason);
    }
    this.ReconnectIfWanted();
  }
  private handleError() {
    console.error('[WS] ERROR: Connection error');
    this.ReconnectIfWanted();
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

import { AccountLinkStatusEvent } from '#lib/_fbs/open-shock/serialization/local/account-link-status-event.js';
import { ErrorMessage } from '#lib/_fbs/open-shock/serialization/local/error-message.js';
import { HubToLocalMessagePayload } from '#lib/_fbs/open-shock/serialization/local/hub-to-local-message-payload.js';
import { HubToLocalMessage } from '#lib/_fbs/open-shock/serialization/local/hub-to-local-message.js';
import { ReadyMessage } from '#lib/_fbs/open-shock/serialization/local/ready-message.js';
import { WifiGotIpEvent } from '#lib/_fbs/open-shock/serialization/local/wifi-got-ip-event.js';
import { WifiScanStatusMessage } from '#lib/_fbs/open-shock/serialization/local/wifi-scan-status-message.js';
import { mapConfig } from '#lib/mappers/ConfigMapper.js';
import { hubState } from '#lib/stores/index.js';
import type { WebSocketClient } from '#lib/WebSocketClient.js';
import { ByteBuffer } from 'flatbuffers';
import { toast } from 'svelte-sonner';
import { mapWifiNetwork, WifiNetworkEventHandler } from './WifiNetworkEventHandler';

export type MessageHandler = (wsClient: WebSocketClient, message: HubToLocalMessage) => void;

function handleInvalidMessage() {
  console.warn('[WS] Received invalid message');
}

const PayloadTypes = Object.keys(HubToLocalMessagePayload).length / 2;
const PayloadHandlers: MessageHandler[] = new Array<MessageHandler>(PayloadTypes).fill(
  handleInvalidMessage
);

PayloadHandlers[HubToLocalMessagePayload.ReadyMessage] = (cli, msg) => {
  const payload = new ReadyMessage();
  msg.payload(payload);

  // Read everything before applying any of it, so an unreadable message changes nothing
  const config = mapConfig(payload.config());
  if (!config) throw new Error('readyMessage.config is null');
  const gpioValidInputs = payload.gpioValidInputsArray();
  const gpioValidOutputs = payload.gpioValidOutputsArray();

  // A (re)connect starts from a clean slate: the hub re-sends its full network list after Ready, and anything
  // that changed while the socket was down would otherwise linger.
  hubState.clearWifiNetworks();
  hubState.wifiScanStatus = null;

  const connectedWifi = payload.connectedWifi();
  const connectedSSID = connectedWifi?.ssid();
  const connectedBSSID = connectedWifi?.bssid();
  hubState.setConnectedWifiNetwork(
    connectedWifi && connectedSSID && connectedBSSID
      ? mapWifiNetwork(connectedWifi, connectedSSID, connectedBSSID)
      : null
  );
  hubState.accountLinked = payload.accountLinked();
  hubState.config = config;

  if (gpioValidInputs) {
    hubState.gpioValidInputs = gpioValidInputs;
  }

  if (gpioValidOutputs) {
    hubState.gpioValidOutputs = gpioValidOutputs;
  }

  cli.MarkReady();

  console.log('[WS] Updated hub state: ', hubState);

  toast.success('Websocket connection established');
};

// Error codes the hub broadcasts, mapped to user-facing text. Unknown codes are shown as-is.
const _errorMessages: Record<string, string> = {
  too_many_credentials: 'The hub cannot save any more WiFi networks. Forget one and try again.',
};

PayloadHandlers[HubToLocalMessagePayload.ErrorMessage] = (cli, msg) => {
  const payload = new ErrorMessage();
  msg.payload(payload);

  const message = payload.message();
  console.error('[WS] Received error message: ', message);

  toast.error(message ? (_errorMessages[message] ?? message) : 'Unknown error');
};

PayloadHandlers[HubToLocalMessagePayload.WifiScanStatusMessage] = (cli, msg) => {
  const payload = new WifiScanStatusMessage();
  msg.payload(payload);

  hubState.wifiScanStatus = payload.status();
};

PayloadHandlers[HubToLocalMessagePayload.WifiNetworkEvent] = WifiNetworkEventHandler;

PayloadHandlers[HubToLocalMessagePayload.WifiGotIpEvent] = (cli, msg) => {
  const payload = new WifiGotIpEvent();
  msg.payload(payload);

  const ip = payload.ip();
  if (ip) {
    toast.info('Got IP address: ' + ip);
  }
};

PayloadHandlers[HubToLocalMessagePayload.AccountLinkStatusEvent] = (cli, msg) => {
  const payload = new AccountLinkStatusEvent();
  msg.payload(payload);

  hubState.accountLinked = payload.linked();
};

export function WebSocketMessageBinaryHandler(cli: WebSocketClient, data: ArrayBuffer) {
  let payloadType = HubToLocalMessagePayload.NONE;

  try {
    const msg = HubToLocalMessage.getRootAsHubToLocalMessage(new ByteBuffer(new Uint8Array(data)));

    payloadType = msg.payloadType();
    if (payloadType < 0 || payloadType >= PayloadHandlers.length) {
      console.error('[WS] ERROR: Received unknown payload type (out of bounds)');
      return;
    }

    PayloadHandlers[payloadType](cli, msg);
  } catch (e) {
    // A malformed message must not take the whole UI down (e.g. leave the config unset forever)
    console.error('[WS] ERROR: Failed to handle message: ', e);

    // An unreadable Ready means the hub's firmware changed its layout (2.0 development builds did so without a new
    // subprotocol), and nothing on this page works without it.
    if (payloadType === HubToLocalMessagePayload.ReadyMessage) {
      cli.MarkIncompatible();
      return;
    }

    toast.error('Received an invalid message from the hub');
  }
}

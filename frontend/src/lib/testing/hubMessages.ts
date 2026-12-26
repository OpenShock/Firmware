import { BackendConfig } from '#lib/_fbs/open-shock/serialization/configuration/backend-config.js';
import { CaptivePortalConfig } from '#lib/_fbs/open-shock/serialization/configuration/captive-portal-config.js';
import { EStopConfig } from '#lib/_fbs/open-shock/serialization/configuration/estop-config.js';
import { HubConfig } from '#lib/_fbs/open-shock/serialization/configuration/hub-config.js';
import { OtaUpdateChannel } from '#lib/_fbs/open-shock/serialization/configuration/ota-update-channel.js';
import { OtaUpdateConfig } from '#lib/_fbs/open-shock/serialization/configuration/ota-update-config.js';
import { OtaUpdateStep } from '#lib/_fbs/open-shock/serialization/configuration/ota-update-step.js';
import { RFConfig } from '#lib/_fbs/open-shock/serialization/configuration/rfconfig.js';
import { SerialInputConfig } from '#lib/_fbs/open-shock/serialization/configuration/serial-input-config.js';
import { WiFiConfig } from '#lib/_fbs/open-shock/serialization/configuration/wi-fi-config.js';
import { WiFiCredentials } from '#lib/_fbs/open-shock/serialization/configuration/wi-fi-credentials.js';
import { ErrorMessage } from '#lib/_fbs/open-shock/serialization/local/error-message.js';
import { HubToLocalMessagePayload } from '#lib/_fbs/open-shock/serialization/local/hub-to-local-message-payload.js';
import { HubToLocalMessage } from '#lib/_fbs/open-shock/serialization/local/hub-to-local-message.js';
import { ReadyMessage } from '#lib/_fbs/open-shock/serialization/local/ready-message.js';
import { Builder } from 'flatbuffers';

// Test-only: builds messages the way the hub serializes them.

export interface Strings {
  apSsid: string;
  hostname: string;
  domain: string;
  cdnDomain: string;
}

const defaultStrings: Strings = {
  apSsid: 'OpenShock-',
  hostname: 'hub',
  domain: 'api.example.org',
  cdnDomain: 'fw.example.org',
};

/** Adds a HubConfig with every section present. */
export function createHubConfig(b: Builder, strings: Strings = defaultStrings): number {
  const ssid = b.createString('HomeNet');
  WiFiCredentials.startWiFiCredentials(b);
  WiFiCredentials.addId(b, 1);
  WiFiCredentials.addSsid(b, ssid);
  const cred = WiFiCredentials.endWiFiCredentials(b);

  const wifi = WiFiConfig.createWiFiConfig(
    b,
    b.createString(strings.apSsid),
    b.createString(strings.hostname),
    WiFiConfig.createCredentialsVector(b, [cred]),
    0,
    false,
    false,
    false
  );
  const rf = RFConfig.createRFConfig(b, 15, true);
  const portal = CaptivePortalConfig.createCaptivePortalConfig(b, false);
  const backend = BackendConfig.createBackendConfig(b, b.createString(strings.domain), 0);
  const serial = SerialInputConfig.createSerialInputConfig(b, true);
  const ota = OtaUpdateConfig.createOtaUpdateConfig(
    b,
    true,
    b.createString(strings.cdnDomain),
    OtaUpdateChannel.Beta,
    true,
    false,
    30,
    true,
    false,
    0,
    OtaUpdateStep.None
  );
  const estop = EStopConfig.createEStopConfig(b, true, 13, false, false);

  HubConfig.startHubConfig(b);
  HubConfig.addRf(b, rf);
  HubConfig.addWifi(b, wifi);
  HubConfig.addCaptivePortal(b, portal);
  HubConfig.addBackend(b, backend);
  HubConfig.addSerialInput(b, serial);
  HubConfig.addOtaUpdate(b, ota);
  HubConfig.addEstop(b, estop);
  return HubConfig.endHubConfig(b);
}

function finishMessage(b: Builder, type: HubToLocalMessagePayload, payload: number): ArrayBuffer {
  b.finish(HubToLocalMessage.createHubToLocalMessage(b, type, payload));
  return new Uint8Array(b.asUint8Array()).buffer;
}

export function buildReadyMessage(): ArrayBuffer {
  const b = new Builder(512);
  const config = createHubConfig(b);
  const inputs = ReadyMessage.createGpioValidInputsVector(b, [4, 13]);
  const outputs = ReadyMessage.createGpioValidOutputsVector(b, [4, 15]);
  ReadyMessage.startReadyMessage(b);
  ReadyMessage.addPoggies(b, true);
  ReadyMessage.addAccountLinked(b, true);
  ReadyMessage.addConfig(b, config);
  ReadyMessage.addGpioValidInputs(b, inputs);
  ReadyMessage.addGpioValidOutputs(b, outputs);
  return finishMessage(b, HubToLocalMessagePayload.ReadyMessage, ReadyMessage.endReadyMessage(b));
}

/** Firmware 2.0's ReadyMessage: `config` is gone and the pin vectors moved into its slot and the next. */
export function buildReadyMessageV2(): ArrayBuffer {
  const b = new Builder(256);
  const pins = Array.from({ length: 24 }, (_, i) => i);
  const inputs = ReadyMessage.createGpioValidInputsVector(b, pins);
  const outputs = ReadyMessage.createGpioValidOutputsVector(b, pins);
  b.startObject(7);
  b.addFieldInt8(0, 1, 0);
  b.addFieldInt8(2, 1, 0);
  b.addFieldOffset(3, inputs, 0);
  b.addFieldOffset(4, outputs, 0);
  b.addFieldInt8(6, 15, 0);
  return finishMessage(b, HubToLocalMessagePayload.ReadyMessage, b.endObject());
}

export function buildErrorMessage(message: string): ArrayBuffer {
  const b = new Builder(64);
  const payload = ErrorMessage.createErrorMessage(b, b.createString(message));
  return finishMessage(b, HubToLocalMessagePayload.ErrorMessage, payload);
}

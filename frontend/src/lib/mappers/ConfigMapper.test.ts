import { HubConfig } from '#lib/_fbs/open-shock/serialization/configuration/hub-config.js';
import { OtaUpdateChannel } from '#lib/_fbs/open-shock/serialization/configuration/ota-update-channel.js';
import { createHubConfig, type Strings } from '#lib/testing/hubMessages.js';
import { Builder, ByteBuffer } from 'flatbuffers';
import { describe, expect, it } from 'vitest';
import { mapConfig } from './ConfigMapper';

function buildHubConfig(strings: Strings): HubConfig {
  const b = new Builder(512);
  HubConfig.finishHubConfigBuffer(b, createHubConfig(b, strings));
  return HubConfig.getRootAsHubConfig(new ByteBuffer(b.asUint8Array()));
}

describe('mapConfig', () => {
  it('returns null for a missing config', () => {
    expect(mapConfig(null)).toBeNull();
  });

  it('maps every section', () => {
    const config = mapConfig(
      buildHubConfig({
        apSsid: 'OpenShock-',
        hostname: 'hub',
        domain: 'api.example.org',
        cdnDomain: 'fw.example.org',
      })
    );

    expect(config?.rf).toEqual({ txPin: 15, keepaliveEnabled: true });
    expect(config?.wifi.hostname).toBe('hub');
    expect(config?.wifi.credentials).toEqual([{ id: 1, ssid: 'HomeNet', password: null }]);
    expect(config?.backend.domain).toBe('api.example.org');
    expect(config?.otaUpdate.cdnDomain).toBe('fw.example.org');
    expect(config?.otaUpdate.updateChannel).toBe(OtaUpdateChannel.Beta);
    expect(config?.estop).toEqual({ enabled: true, gpioPin: 13 });
  });

  it('accepts empty strings the hub can legitimately store', () => {
    const config = mapConfig(
      buildHubConfig({ apSsid: '', hostname: '', domain: '', cdnDomain: '' })
    );

    expect(config?.wifi.apSsid).toBe('');
    expect(config?.backend.domain).toBe('');
    expect(config?.otaUpdate.cdnDomain).toBe('');
  });
});

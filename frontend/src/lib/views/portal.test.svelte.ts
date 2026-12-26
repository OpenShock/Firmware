import { OtaChannel } from '#lib/_fbs/open-shock/serialization/local/ota-channel.js';
import { WifiAuthMode } from '#lib/_fbs/open-shock/serialization/types/wifi-auth-mode.js';
import * as api from '#lib/api.js';
import ConnectionBanner from '#lib/components/ConnectionBanner.svelte';
import AccessPointSection from '#lib/components/sections/AccessPointSection.svelte';
import HardwareStep from '#lib/components/steps/HardwareStep.svelte';
import type { Config } from '#lib/mappers/ConfigMapper.js';
import * as portalClose from '#lib/portalClose.js';
import { hubState, usedPins } from '#lib/stores/index.js';
import { WebSocketClient } from '#lib/WebSocketClient.js';
import { cleanup, render, screen } from '@testing-library/svelte';
import { userEvent } from '@testing-library/user-event';
import { tick } from 'svelte';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import Guided from './Guided.svelte';
import Landing from './Landing.svelte';
import Success from './Success.svelte';

vi.mock('#lib/api.js', { spy: true });
vi.mock('#lib/portalClose.js', { spy: true });

function makeConfig(overrides: Partial<Config> = {}): Config {
  return {
    rf: { txPin: 15 },
    estop: { enabled: false, gpioPin: -1 },
    otaUpdate: {
      isEnabled: true,
      cdnDomain: 'fw.example.org',
      updateChannel: OtaChannel.Stable,
      checkInterval: 30,
      allowBackendManagement: true,
      requireManualApproval: false,
    },
    accessPoint: { ssid: null, defaultSsid: 'OpenShock-AA', protection: 'default' },
    led: null,
    savedSSIDs: [],
    ...overrides,
  };
}

// jsdom does not reflect the property to the attribute
function isInert(element: HTMLElement | null): boolean {
  return element !== null && (element.inert === true || isInert(element.parentElement));
}

beforeEach(() => {
  hubState.connected = true;
  hubState.incompatible = false;
  hubState.connectionEpoch = 1;
  hubState.config = makeConfig();
  hubState.gpioValidOutputs = new Int8Array([4, 13, 15]);
});
afterEach(() => {
  cleanup();
  vi.useRealTimers();
});

describe('ConnectionBanner', () => {
  it('shows an outage until the next Ready', async () => {
    render(ConnectionBanner);
    expect(screen.getByRole('status')).toHaveTextContent(/^$/);

    hubState.connected = false;
    await tick();
    expect(screen.getByRole('status')).toHaveTextContent('Reconnecting to the hub');

    hubState.connected = true;
    await tick();
    expect(screen.getByRole('status')).toHaveTextContent(/^$/);
  });

  it('offers a reload on a protocol mismatch', async () => {
    hubState.connected = false;
    hubState.incompatible = true;
    const onReload = vi.fn();
    render(ConnectionBanner, { onReload });
    expect(screen.getByRole('status')).toHaveTextContent("firmware don't match");
    await userEvent.click(screen.getByRole('button', { name: 'Reload' }));
    expect(onReload).toHaveBeenCalledOnce();
  });
});

describe('Guided', () => {
  it('cannot finish or change anything while disconnected', async () => {
    hubState.hasPredefinedPins = true;
    hubState.accountLinked = true;
    hubState.setConnectedWifiNetwork({
      ssid: 'Home',
      bssid: '01:00:00:00:00:00',
      rssi: -50,
      channel: 1,
      security: WifiAuthMode.WPA2_PSK,
      saved: true,
    });
    render(Guided, { onComplete: vi.fn() });
    await userEvent.click(screen.getByRole('button', { name: 'Next' }));
    await userEvent.click(screen.getByRole('button', { name: 'Next' }));
    expect(screen.getByRole('button', { name: 'Done' })).toBeEnabled();
    expect(isInert(screen.getByText('Account Linking'))).toBe(false);

    hubState.connected = false;
    await tick();
    expect(screen.getByRole('button', { name: 'Waiting for the hub' })).toBeDisabled();
    expect(isInert(screen.getByText('Account Linking'))).toBe(true);

    hubState.connected = true;
    await tick();
    expect(screen.getByRole('button', { name: 'Done' })).toBeEnabled();
  });
});

describe('HardwareStep', () => {
  it.each([-1, 13])('settles with E-Stop pin %i and follows the RF pin', async (gpioPin) => {
    hubState.config = makeConfig({ estop: { enabled: gpioPin >= 0, gpioPin } });
    const mark = vi.spyOn(usedPins, 'markPinUsed');
    render(HardwareStep);
    await tick();
    expect(mark.mock.calls.length).toBeLessThanOrEqual(4);
    mark.mockRestore();
    expect(usedPins.has(15)).toBe(true);
    if (gpioPin >= 0) expect(usedPins.has(gpioPin)).toBe(true);

    hubState.config.rf.txPin = 4;
    await tick();
    expect(usedPins.has(4)).toBe(true);
    expect(usedPins.has(15)).toBe(false);
  });

  it('does not call the current pin taken', async () => {
    render(HardwareStep);
    await userEvent.type(screen.getByPlaceholderText('GPIO Pin'), '15');
    expect(screen.getByText('Currently 15')).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Set' })).toBeDisabled();
  });
});

describe('AccessPointSection', () => {
  async function save() {
    await userEvent.click(screen.getByRole('button', { name: 'Save' }));
  }
  beforeEach(() => {
    vi.mocked(api.setAccessPoint).mockImplementation(async (change) => {
      const ap = hubState.config!.accessPoint!;
      if (change.ssid !== undefined) ap.ssid = change.ssid || null;
      if (change.protection) ap.protection = change.protection;
      return true;
    });
    render(AccessPointSection);
  });

  it('says the password stays after a name-only change', async () => {
    await userEvent.type(screen.getByLabelText('Network Name'), 'Mine');
    await save();
    expect(await screen.findByText(/join "Mine" with the same password as now/)).toBeVisible();
  });
  it('says there is no password after opening it', async () => {
    await userEvent.click(screen.getByRole('button', { name: 'Open' }));
    await save();
    expect(await screen.findByText(/with no password/)).toBeVisible();
  });
  it('asks for the new password after setting one', async () => {
    await userEvent.click(screen.getByRole('button', { name: 'Own Password' }));
    await userEvent.type(screen.getByLabelText('Access point password'), 'longenough');
    await save();
    expect(await screen.findByText(/with the new password/)).toBeVisible();
  });
});

describe('Success', () => {
  it('explains an always-enabled portal without disconnecting or offering retries', async () => {
    vi.useFakeTimers();
    vi.mocked(portalClose.closePortal).mockResolvedValue('always-enabled');
    const disconnect = vi.spyOn(WebSocketClient.Instance, 'Disconnect');
    render(Success, { onFixHardware: vi.fn() });
    await vi.advanceTimersByTimeAsync(3000);
    expect(screen.getByRole('status')).toHaveTextContent('set to stay open');
    expect(screen.queryByRole('button', { name: 'Try again' })).not.toBeInTheDocument();
    expect(disconnect).not.toHaveBeenCalled();
    disconnect.mockRestore();
  });

  it('shows a failed close and retries it', async () => {
    vi.useFakeTimers();
    const close = vi.mocked(portalClose.closePortal).mockResolvedValue('refused');
    render(Success, { onFixHardware: vi.fn() });
    expect(screen.getByRole('status')).toHaveTextContent('will close shortly');
    await vi.advanceTimersByTimeAsync(3000);
    expect(screen.getByRole('status')).toHaveTextContent('could not close');

    close.mockResolvedValue('closing');
    screen.getByRole('button', { name: 'Try again' }).click();
    await vi.advanceTimersByTimeAsync(0);
    expect(close).toHaveBeenCalledTimes(2);
    expect(screen.getByRole('status')).toHaveTextContent('will close shortly');
  });

  it('leads to the hardware settings and stays connected without a working transmitter', async () => {
    vi.useFakeTimers();
    vi.mocked(portalClose.closePortal).mockResolvedValue('rf-unavailable');
    const disconnect = vi.spyOn(WebSocketClient.Instance, 'Disconnect');
    const onFixHardware = vi.fn();
    render(Success, { onFixHardware });
    await vi.advanceTimersByTimeAsync(3000);
    expect(screen.getByRole('status')).toHaveTextContent('radio transmitter is not working');
    expect(screen.getByRole('button', { name: 'Try again' })).toBeInTheDocument();
    expect(disconnect).not.toHaveBeenCalled();
    screen.getByRole('button', { name: 'Hardware settings' }).click();
    expect(onFixHardware).toHaveBeenCalledOnce();
    disconnect.mockRestore();
  });
});

it('promises a vibration, not a shock', () => {
  render(Landing);
  expect(screen.getByText(/test vibration/)).toBeInTheDocument();
  expect(screen.queryByText(/test shock/)).toBeNull();
});

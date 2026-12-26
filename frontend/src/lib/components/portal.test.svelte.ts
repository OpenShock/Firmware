import { HubConfig } from '#lib/_fbs/open-shock/serialization/configuration/hub-config.js';
import { WifiAuthMode } from '#lib/_fbs/open-shock/serialization/types/wifi-auth-mode.js';
import ConnectionBanner from '#lib/components/ConnectionBanner.svelte';
import OtaSection from '#lib/components/sections/OtaSection.svelte';
import HardwareStep from '#lib/components/steps/HardwareStep.svelte';
import WiFiEntry from '#lib/components/WiFiEntry.svelte';
import { mapConfig, type Config } from '#lib/mappers/ConfigMapper.js';
import { hubState, usedPins } from '#lib/stores/index.js';
import { createHubConfig } from '#lib/testing/hubMessages.js';
import Advanced from '#lib/views/Advanced.svelte';
import Guided from '#lib/views/Guided.svelte';
import Landing from '#lib/views/Landing.svelte';
import Success from '#lib/views/Success.svelte';
import { cleanup, render, screen, waitFor, within } from '@testing-library/svelte';
import { userEvent } from '@testing-library/user-event';
import { Builder, ByteBuffer } from 'flatbuffers';
import { tick } from 'svelte';
import { toast } from 'svelte-sonner';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';

function makeConfig(): Config {
  const b = new Builder(512);
  b.finish(createHubConfig(b));
  return mapConfig(HubConfig.getRootAsHubConfig(new ByteBuffer(b.asUint8Array())))!;
}

const network = {
  ssid: 'HomeNet',
  bssid: 'AA:BB:CC:DD:EE:FF',
  rssi: -50,
  channel: 1,
  security: WifiAuthMode.WPA2_PSK,
  saved: true,
};

beforeEach(() => {
  hubState.connection = 'ready';
  hubState.config = makeConfig();
  hubState.hasPredefinedPins = false;
  hubState.accountLinked = false;
  hubState.gpioValidOutputs = new Int8Array([4, 5, 13, 15]);
  hubState.clearWifiNetworks();
  hubState.setConnectedWifiNetwork(null);
});

afterEach(() => {
  cleanup();
  vi.useRealTimers();
  vi.unstubAllGlobals();
  vi.restoreAllMocks();
});

describe('HardwareStep', () => {
  it.each([13, -1])('settles with E-Stop pin %i and follows the TX pin', async (estopPin) => {
    hubState.config!.estop.gpioPin = estopPin;
    const mark = vi.spyOn(usedPins, 'markPinUsed');
    render(HardwareStep);
    await tick();
    expect(mark.mock.calls.length).toBeLessThanOrEqual(2);
    expect(usedPins.has(15)).toBe(true);

    hubState.config!.rf.txPin = 5;
    await tick();
    expect(usedPins.has(15)).toBe(false);
    expect(usedPins.has(5)).toBe(true);
    expect(mark.mock.calls.length).toBeLessThanOrEqual(3);
  });

  it('does not call the current pin taken', async () => {
    const user = userEvent.setup();
    render(HardwareStep);
    const input = screen.getByPlaceholderText('GPIO Pin');
    await user.type(input, '15');
    expect(screen.getByText('Currently 15')).toBeInTheDocument();
    await user.clear(input);
    await user.type(input, '13');
    expect(screen.getByText('Pin already in use')).toBeInTheDocument();
  });
});

describe('OtaSection', () => {
  const checkButton = () => screen.getByRole('button', { name: 'Check for Updates' });

  it('only offers a check while updates are enabled and not paused', async () => {
    render(OtaSection);
    expect(checkButton()).toBeEnabled();
    expect(screen.getByRole('switch', { name: /Pause Updates/ })).toBeInTheDocument();

    hubState.config!.otaUpdate.requireManualApproval = true;
    await tick();
    expect(checkButton()).toBeDisabled();

    hubState.config!.otaUpdate.requireManualApproval = false;
    hubState.config!.otaUpdate.isEnabled = false;
    await tick();
    expect(checkButton()).toBeDisabled();
  });

  it('confirms that a check started, and only then', async () => {
    const user = userEvent.setup();
    const success = vi.spyOn(toast, 'success');
    const fetchMock = vi.fn(async () => new Response('{"error":"InternalError"}', { status: 503 }));
    vi.stubGlobal('fetch', fetchMock);
    render(OtaSection);

    await user.click(checkButton());
    await waitFor(() => expect(checkButton()).toBeEnabled());
    expect(success).not.toHaveBeenCalled();

    fetchMock.mockImplementation(async () => new Response(null, { status: 200 }));
    await user.click(checkButton());
    await waitFor(() => expect(success).toHaveBeenCalledWith('Update check started'));
  });

  it('does not offer an interval of 0, which the hub rejects', () => {
    render(OtaSection);
    expect(screen.getByLabelText('Check Interval (minutes)')).toHaveAttribute('min', '1');
  });
});

describe('ConnectionBanner', () => {
  it('shows an outage until the hub is ready again', async () => {
    render(ConnectionBanner);
    expect(screen.queryByRole('status')).not.toBeInTheDocument();
    hubState.connection = 'lost';
    await tick();
    expect(screen.getByRole('status')).toHaveTextContent('Reconnecting');
    hubState.connection = 'ready';
    await tick();
    expect(screen.queryByRole('status')).not.toBeInTheDocument();
  });

  it('offers a reload when the firmware does not match', async () => {
    const onReload = vi.fn();
    hubState.connection = 'incompatible';
    render(ConnectionBanner, { onReload });
    expect(screen.getByRole('alert')).toHaveTextContent('different firmware version');
    await userEvent.setup().click(screen.getByRole('button', { name: 'Reload' }));
    expect(onReload).toHaveBeenCalledOnce();
  });
});

describe('Guided', () => {
  const steps = () =>
    Array.from(document.querySelectorAll('[data-step]')).map((e) => [
      e.getAttribute('data-step'),
      e.getAttribute('data-state'),
      within(e as HTMLElement)
        .getByRole('tab')
        .textContent?.trim()
        .charAt(0),
    ]);

  it('renumbers the steps when board info drops the Pins step', async () => {
    render(Guided, { onComplete: vi.fn() });
    expect(steps()).toHaveLength(4);

    hubState.hasPredefinedPins = true;
    await tick();
    expect(steps()).toEqual([
      ['1', 'active', '1'],
      ['2', 'inactive', '2'],
      ['3', 'inactive', '3'],
    ]);
  });

  it('cannot finish while the hub is unreachable', async () => {
    const user = userEvent.setup();
    hubState.hasPredefinedPins = true;
    hubState.setConnectedWifiNetwork(network);
    hubState.accountLinked = true;
    render(Guided, { onComplete: vi.fn() });
    await user.click(screen.getByRole('button', { name: 'Next' }));
    await user.click(screen.getByRole('button', { name: 'Next' }));
    expect(screen.getByRole('button', { name: 'Done' })).toBeEnabled();
    expect(screen.getByRole('button', { name: 'Unlink' })).toBeEnabled();

    hubState.connection = 'lost';
    await tick();
    expect(screen.getByRole('button', { name: 'Waiting for the hub' })).toBeDisabled();
    expect(screen.getByRole('button', { name: 'Unlink' })).toBeDisabled();

    hubState.connection = 'ready';
    await tick();
    expect(screen.getByRole('button', { name: 'Done' })).toBeEnabled();
  });
});

describe('Advanced', () => {
  it('disables hub controls but not navigation while disconnected', () => {
    hubState.connection = 'lost';
    render(Advanced, { activeSection: 'ota' });
    expect(screen.getByRole('button', { name: 'Check for Updates' })).toBeDisabled();
    expect(screen.getByRole('button', { name: /Hardware/ })).toBeEnabled();
  });
});

describe('WiFiEntry', () => {
  it.each([
    ['Connect', false],
    ['Edit password', true],
  ])('%s needs a password the hub accepts', async (title, saved) => {
    // An open dialog blocks pointer events on the body until its closing animation, which jsdom never runs
    const user = userEvent.setup({ pointerEventsCheck: 0 });
    const netgroup = {
      ssid: network.ssid,
      saved,
      security: network.security,
      networks: [network],
    };
    render(WiFiEntry, { ssid: network.ssid, netgroup });
    await user.click(screen.getByTitle(title));

    const form = within(await screen.findByRole('dialog'));
    const submit = form.getByRole('button', { name: saved ? 'Save' : 'Connect' });
    const input = form.getByLabelText('Password');
    await user.type(input, '1234567');
    expect(submit).toBeDisabled();
    await user.type(input, '8');
    expect(submit).toBeEnabled();
  });
});

describe('Success', () => {
  it('admits when the portal did not confirm closing, and retries', async () => {
    vi.useFakeTimers();
    const onClose = vi.fn(async () => false);
    render(Success, { onClose });
    expect(screen.getByText('This portal will close shortly.')).toBeInTheDocument();
    await vi.advanceTimersByTimeAsync(3000);
    expect(screen.getByRole('alert')).toBeInTheDocument();

    onClose.mockResolvedValue(true);
    screen.getByRole('button', { name: 'Try again' }).click();
    await vi.advanceTimersByTimeAsync(0);
    expect(onClose).toHaveBeenCalledTimes(2);
    expect(screen.queryByRole('alert')).not.toBeInTheDocument();
  });
});

describe('Landing', () => {
  it('announces a vibration, not a shock', () => {
    render(Landing);
    expect(screen.getByText(/a test vibration/)).toBeInTheDocument();
    expect(screen.queryByText(/test shock/)).not.toBeInTheDocument();
  });
});

import { OtaChannel } from '#lib/_fbs/open-shock/serialization/local/ota-channel.js';
import { checkOtaUpdates } from '#lib/api.js';
import { hubState } from '#lib/stores/index.js';
import { cleanup, render, screen } from '@testing-library/svelte';
import { userEvent } from '@testing-library/user-event';
import { toast } from 'svelte-sonner';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import OtaSection from './OtaSection.svelte';

vi.mock('#lib/api.js', () => ({
  checkOtaUpdates: vi.fn(),
  setOtaAllowBackendManagement: vi.fn(),
  setOtaChannel: vi.fn(),
  setOtaCheckInterval: vi.fn(),
  setOtaEnabled: vi.fn(),
  setOtaRequireManualApproval: vi.fn(),
}));
vi.mock('svelte-sonner', () => ({ toast: { success: vi.fn(), error: vi.fn() } }));

function setConfig(ota: { isEnabled?: boolean; requireManualApproval?: boolean } = {}) {
  hubState.config = {
    otaUpdate: {
      isEnabled: true,
      cdnDomain: 'repo.example.org',
      updateChannel: OtaChannel.Beta,
      checkOnStartup: false,
      checkPeriodically: false,
      checkInterval: 30,
      allowBackendManagement: true,
      requireManualApproval: false,
      ...ota,
    },
  } as unknown as typeof hubState.config;
}

const checkButton = () => screen.getByRole('button', { name: 'Check for Updates' });

beforeEach(() => setConfig());
afterEach(() => {
  cleanup();
  vi.clearAllMocks();
  hubState.config = null;
});

describe('OtaSection', () => {
  it('says that an update check was started', async () => {
    vi.mocked(checkOtaUpdates).mockResolvedValue(true);
    render(OtaSection);
    await userEvent.setup().click(checkButton());

    expect(checkOtaUpdates).toHaveBeenCalledExactlyOnceWith(OtaChannel.Beta);
    expect(toast.success).toHaveBeenCalledExactlyOnceWith(
      'Update check started',
      expect.anything()
    );
  });

  it('claims nothing when the hub refused the check', async () => {
    vi.mocked(checkOtaUpdates).mockResolvedValue(false);
    render(OtaSection);
    await userEvent.setup().click(checkButton());

    expect(toast.success).not.toHaveBeenCalled();
    expect(checkButton()).toBeEnabled();
  });

  it('cannot check while updates are off or paused', () => {
    setConfig({ isEnabled: false });
    render(OtaSection);
    expect(checkButton()).toBeDisabled();
    cleanup();

    setConfig({ requireManualApproval: true });
    render(OtaSection);
    expect(checkButton()).toBeDisabled();
  });

  it('does not offer the zero interval the hub rejects', () => {
    render(OtaSection);
    expect(screen.getByLabelText('Check Interval (minutes)')).toHaveAttribute('min', '1');
  });
});

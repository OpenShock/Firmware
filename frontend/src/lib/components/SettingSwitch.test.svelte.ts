import { cleanup, render, screen } from '@testing-library/svelte';
import { userEvent } from '@testing-library/user-event';
import { afterEach, describe, expect, it, vi } from 'vitest';
import SettingSwitch from './SettingSwitch.svelte';

afterEach(cleanup);

describe('SettingSwitch', () => {
  it('renders the label and description', () => {
    render(SettingSwitch, {
      id: 'led',
      label: 'Status LED',
      description: 'Blink on activity',
      checked: false,
    });

    expect(screen.getByText('Status LED')).toBeInTheDocument();
    expect(screen.getByText('Blink on activity')).toBeInTheDocument();
  });

  it('is read-only without an onchange handler', () => {
    render(SettingSwitch, { id: 'led', label: 'Status LED', checked: true });

    const toggle = screen.getByRole('switch', { name: 'Status LED' });
    expect(toggle).toBeDisabled();
    expect(toggle).toHaveAttribute('aria-checked', 'true');
  });

  it('reports the requested value and stays disabled until the change settles', async () => {
    const user = userEvent.setup();
    const { promise, resolve } = Promise.withResolvers<void>();
    const onchange = vi.fn(() => promise);
    render(SettingSwitch, { id: 'led', label: 'Status LED', checked: false, onchange });

    const toggle = screen.getByRole('switch', { name: 'Status LED' });
    await user.click(toggle);

    expect(onchange).toHaveBeenCalledExactlyOnceWith(true);
    expect(toggle).toBeDisabled();
    // The switch follows the hub's value, not the click.
    expect(toggle).toHaveAttribute('aria-checked', 'false');

    resolve();
    await vi.waitFor(() => expect(toggle).toBeEnabled());
  });
});
